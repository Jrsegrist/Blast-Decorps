/* The live level map for a second screen (live_map.h). */
#include "live_map.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>

#include "load/level_geo.h"
#include "load/port_mods.h"
#include "load/tex_codec.h"
#include "orbit_math.h"
#include "viewer_records.h"

extern "C" {
#include "plat_host.h"
}

namespace live {
namespace {

/* ---- the game's memory (fixed N64 addresses, host order; tools_port/names.txt) ---- */
template <typename T> T rd(uint32_t a) {
    return *reinterpret_cast<volatile T *>(uintptr_t(a));
}
bool inRam(uint32_t a, uint32_t n) {
    return a >= 0x80000000u && a < 0x80800000u && n <= 0x80800000u - a;
}

/* the modes with a level in memory and on screen (include/game/game.h) */
const uint64_t kLevelModes = 0x1 | 0x2 | 0x4 | 0x8 | 0x40 | 0x100 | 0x200 | 0x400 | 0x800 | 0x1000 | 0x4000000;
const uint64_t kModeAttract = 0x2;

const uint32_t kObjects = 0x803F4030u, kObjectsEnd = 0x803F7654u, kObjSize = 0xFC, kMaxObjects = 250;

/* ---- the picture ------------------------------------------------------------------ */
struct Tex {
    struct Level {
        int w = 0, h = 0;
        std::vector<uint8_t> px;   /* RGBA8 */
    };
    std::vector<Level> mips;       /* each half the size of the one before */
};

void addMips(Tex &t) {
    while (t.mips.back().w > 1 || t.mips.back().h > 1) {
        const Tex::Level &a = t.mips.back();
        Tex::Level b;
        b.w = std::max(1, a.w / 2), b.h = std::max(1, a.h / 2);
        b.px.resize(size_t(b.w) * b.h * 4);
        for (int y = 0; y < b.h; y++)
            for (int x = 0; x < b.w; x++)
                for (int c = 0; c < 4; c++) {
                    const int x1 = std::min(a.w - 1, 2 * x + 1), y1 = std::min(a.h - 1, 2 * y + 1);
                    const int s = a.px[(size_t(2 * y) * a.w + 2 * x) * 4 + c] + a.px[(size_t(2 * y) * a.w + x1) * 4 + c] +
                                  a.px[(size_t(y1) * a.w + 2 * x) * 4 + c] + a.px[(size_t(y1) * a.w + x1) * 4 + c];
                    b.px[(size_t(y) * b.w + x) * 4 + c] = uint8_t((s + 2) / 4);
                }
        t.mips.push_back(std::move(b));
    }
}

std::unique_ptr<Tex> loadTex(const LgTri &t) {
    std::unique_ptr<Tex> out;
    if (t.tex < 0 || t.w <= 0 || t.h <= 0 || t.w > 512 || t.h > 512) return out;
    uint8_t *raw = nullptr;
    size_t n = 0;
    if (port_tex_texels(t.tex, &raw, &n) != 0) return out;
    const size_t line = (size_t(t.w) * t.siz / 8 + 7) & ~size_t(7);
    const size_t tight = size_t(t.w) * t.siz / 8;
    std::vector<uint8_t> tx(line * t.h + 8, 0);
    memcpy(tx.data(), raw, std::min(n, line * t.h));
    free(raw);
    if (t.mips > 1)   /* odd rows' words are swapped (tex_codec.h, levels of detail) */
        for (int y = 1; y < t.h; y += 2)
            for (size_t x = 0; x + 8 <= line; x += 8)
                for (int k = 0; k < 4; k++) std::swap(tx[y * line + x + k], tx[y * line + x + 4 + k]);
    if (tight != line && tight * 8 == size_t(t.w) * t.siz)
        for (int y = 1; y < t.h; y++) memmove(&tx[y * tight], &tx[y * line], tight);
    uint8_t *pal = nullptr;
    size_t paln = 0;
    if (t.fmt == 2 && (t.tlut < 0 || port_tex_texels(t.tlut, &pal, &paln) != 0)) return out;
    out.reset(new Tex);
    Tex::Level l;
    l.w = t.w, l.h = t.h;
    l.px.resize(size_t(t.w) * t.h * 4);
    const size_t skip = pal != nullptr && t.siz == 4 ? std::min(paln, size_t(std::max(0, t.pal)) * 32) : 0;
    tc_to_rgba8(tx.data(), tx.size(), t.fmt, t.siz, uint32_t(t.w), uint32_t(t.h), pal ? pal + skip : nullptr,
                pal ? paln - skip : 0, l.px.data());
    free(pal);
    out->mips.push_back(std::move(l));
    addMips(*out);
    return out;
}

struct Image {
    int w = 0, h = 0;
    int left = 0, top = 0;         /* map units: x of the left edge, z of the top edge */
    double scale = 1;              /* pixels per map unit */
    std::vector<uint32_t> px;      /* 0xAARRGGBB */
};

/* a texture that only holds a place (plain magenta: the game draws something else there) */
bool placeholder(const Tex &t) {
    const uint8_t *q = t.mips.back().px.data();
    return q[0] > 220 && q[1] < 40 && q[2] > 220;
}

/* the level file's drawn triangles from above: the highest surface wins; the texture through its mip levels.  Faces
 * seen from behind (ceilings, the star dome of the space levels) only fill what no other face covers */
bool drawLevel(const uint8_t *file, size_t size, Image &im, std::string &err) {
    viewer::LevelHeader h;
    if (!viewer::parseHeader(file, size, h, &err, true)) return false;
    char e[200] = "";
    LgMesh *mesh = lg_mesh_open(file, size, e, sizeof e);
    if (mesh == nullptr) {
        err = e;
        return false;
    }
    /* the level's box and a border around it: what lies outside is scenery the player can't reach */
    const int bw = h.maxX - h.minX, bh = h.maxZ - h.minZ;
    if (bw <= 0 || bh <= 0) {
        err = "an empty level box";
        lg_mesh_free(mesh);
        return false;
    }
    const int edge = std::max(bw, bh) / 20 + 50;
    const int x0 = h.minX - edge, x1 = h.maxX + edge, z0 = h.minZ - edge, z1 = h.maxZ + edge;
    im.scale = std::min({1.0, 3400.0 / std::max(x1 - x0, z1 - z0), std::sqrt(7e6 / (double(x1 - x0) * (z1 - z0)))});
    im.w = std::max(1, int((x1 - x0) * im.scale)), im.h = std::max(1, int((z1 - z0) * im.scale));
    im.left = x1, im.top = z1;     /* (+x is on the left) */
    im.px.assign(size_t(im.w) * im.h, 0);
    std::vector<float> top(im.px.size(), -1e9f);
    std::map<std::tuple<int, int, int, int, int, int, int>, std::unique_ptr<Tex>> texs;
    const int n = lg_mesh_count(mesh, LG_RENDER);
    std::vector<char> front(im.px.size(), 0);
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < n; i++) {
        const LgTri *t = lg_mesh_tri(mesh, LG_RENDER, i);
        double X[3], Y[3];
        for (int k = 0; k < 3; k++) X[k] = (x1 - t->p[k][0]) * im.scale, Y[k] = (z1 - t->p[k][2]) * im.scale;
        const double area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
        if (std::fabs(area) < 1e-6 || (area > 0) != (pass == 1)) continue;   /* (counter-clockwise: the front) */
        const int ax = std::max(0, int(std::floor(std::min({X[0], X[1], X[2]})))),
                  bx = std::min(im.w - 1, int(std::ceil(std::max({X[0], X[1], X[2]})))),
                  ay = std::max(0, int(std::floor(std::min({Y[0], Y[1], Y[2]})))),
                  by = std::min(im.h - 1, int(std::ceil(std::max({Y[0], Y[1], Y[2]}))));
        if (ax > bx || ay > by) continue;
        const Tex *tex = nullptr;
        const Tex::Level *mip = nullptr;
        int level = 0;
        if (t->tex >= 0) {
            auto key = std::make_tuple(t->tex, t->fmt, t->siz, t->w, t->h, t->tlut, t->pal);
            auto it = texs.find(key);
            if (it == texs.end()) it = texs.emplace(key, loadTex(*t)).first;
            tex = it->second.get();
            if (tex != nullptr && placeholder(*tex)) continue;
            if (tex != nullptr) {
                /* texels per pixel, from the two areas */
                const double ta = std::fabs((t->st[1][0] - t->st[0][0]) / 32.0 * ((t->st[2][1] - t->st[0][1]) / 32.0) -
                                            (t->st[2][0] - t->st[0][0]) / 32.0 * ((t->st[1][1] - t->st[0][1]) / 32.0));
                const double per = std::sqrt(ta / std::fabs(area));
                while (level + 1 < int(tex->mips.size()) && per > 1.4 * (1 << level)) level++;
                mip = &tex->mips[level];
            }
        }
        for (int y = ay; y <= by; y++)
            for (int x = ax; x <= bx; x++) {
                const double px = x + 0.5, py = y + 0.5;
                const double w1 = ((px - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (py - Y[0])) / area;
                const double w2 = ((X[1] - X[0]) * (py - Y[0]) - (px - X[0]) * (Y[1] - Y[0])) / area;
                const double w0 = 1 - w1 - w2;
                if (w0 < -1e-3 || w1 < -1e-3 || w2 < -1e-3) continue;
                const float hgt = float(w0 * t->p[0][1] + w1 * t->p[1][1] + w2 * t->p[2][1]);
                const size_t at = size_t(y) * im.w + x;
                if (hgt < top[at] || (pass == 1 && front[at])) continue;
                double c[4];
                for (int k = 0; k < 4; k++)
                    c[k] = std::max(0.0, std::min(255.0, w0 * t->rgba[0][k] + w1 * t->rgba[1][k] + w2 * t->rgba[2][k]));
                if (mip != nullptr) {
                    const double s = (w0 * t->st[0][0] + w1 * t->st[1][0] + w2 * t->st[2][0]) / 32.0 / (1 << level);
                    const double v = (w0 * t->st[0][1] + w1 * t->st[1][1] + w2 * t->st[2][1]) / 32.0 / (1 << level);
                    int sx = int(std::floor(s)) % mip->w, sy = int(std::floor(v)) % mip->h;
                    if (sx < 0) sx += mip->w;
                    if (sy < 0) sy += mip->h;
                    const uint8_t *q = &mip->px[(size_t(sy) * mip->w + sx) * 4];
                    for (int k = 0; k < 4; k++) c[k] = c[k] * q[k] / 255.0;
                }
                if (c[3] < 60) continue;   /* (see-through: fences, the edges of cut-out textures) */
                top[at] = hgt;
                if (pass == 0) front[at] = 1;
                for (int k = 0; k < 3; k++) c[k] = std::min(255.0, c[k] * 1.2);   /* (a small screen: a little brighter) */
                im.px[at] = 0xFF000000u | uint32_t(c[0] + 0.5) << 16 | uint32_t(c[1] + 0.5) << 8 | uint32_t(c[2] + 0.5);
            }
    }
    lg_mesh_free(mesh);
    return true;
}

/* ---- shared with the view ---------------------------------------------------------- */
std::atomic<bool> g_on{true}, g_watched{false};
std::mutex g_mutex;                /* the rest */
std::vector<int32_t> g_state;
std::vector<int32_t> g_shapes;
std::shared_ptr<const Image> g_image;
int g_imageSerial, g_imageWant;    /* the image shown; the last one asked for */
std::string g_names[60];

/* ---- the game's thread ------------------------------------------------------------- */
int g_serial, g_shapesSerial;
int g_imageLevel = -1;
size_t g_imageFileSize;
uint64_t g_shapeKey;
std::vector<int32_t> g_basePos;    /* the objects' x, z when their shapes were taken */
std::vector<int32_t> g_shapeFlags;
std::vector<std::vector<std::pair<int, int>>> g_hulls;   /* each object's outline (1/8 units; the game's thread) */
bool g_namesRead;

void readNames() {
    if (g_namesRead || rd<uint8_t>(0x80370C50u) == 0) return;   /* (the globe's table is the front end's: gone in a level) */
    g_namesRead = true;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i = 0; i < 60; i++) {
        const uint32_t p = rd<uint32_t>(0x8020D810u + uint32_t(i) * 0x30u + 4);
        std::string s;
        if (inRam(p, 32))
            for (int k = 0; k < 31; k++) {
                const char c = rd<char>(p + uint32_t(k));
                if (c == 0) break;
                if (c < 0x20 || c > 0x7E) {
                    s.clear();
                    break;
                }
                s += c;
            }
        g_names[i] = s;
    }
}

/* the picture of the level now loaded, on a thread of its own (a copy of the file: the level editor can replace it) */
void wantImage(int level) {
    const uint8_t *file = nullptr;
    size_t size = 0;
    if (!port_level_edited(level, &file, &size) && port_level_original(level, &file, &size) != 0) return;
    if (level == g_imageLevel && size == g_imageFileSize) return;
    g_imageLevel = level;
    g_imageFileSize = size;
    int want;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        want = ++g_imageWant;
        g_image.reset();
        g_imageSerial = 0;
    }
    auto copy = std::make_shared<std::vector<uint8_t>>(file, file + size);
    std::thread([copy, level, want] {
        const auto t0 = std::chrono::steady_clock::now();
        auto im = std::make_shared<Image>();
        std::string err;
        const bool ok = drawLevel(copy->data(), copy->size(), *im, err);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) host_log("live: map: level %d: no picture (%s)\n", level, err.c_str());
        else
            host_log("live: map: level %d: %dx%d picture, %.2f pixels a map unit, %.0f ms\n", level, im->w, im->h,
                     im->scale, ms);
        std::lock_guard<std::mutex> lock(g_mutex);
        if (ok && want == g_imageWant) {   /* (else another level was loaded meanwhile) */
            g_image = im;
            g_imageSerial = want;
        }
    }).detach();
}

/* the convex hull of the points (x, z pairs), counter-clockwise */
std::vector<std::pair<int, int>> hull(std::vector<std::pair<int, int>> p) {
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) return p;
    auto cross = [](const std::pair<int, int> &o, const std::pair<int, int> &a, const std::pair<int, int> &b) {
        return int64_t(a.first - o.first) * (b.second - o.second) - int64_t(a.second - o.second) * (b.first - o.first);
    };
    std::vector<std::pair<int, int>> r(2 * p.size());
    size_t k = 0;
    for (size_t i = 0; i < p.size(); i++) {
        while (k >= 2 && cross(r[k - 2], r[k - 1], p[i]) <= 0) k--;
        r[k++] = p[i];
    }
    for (size_t i = p.size() - 1, lo = k + 1; i-- > 0;) {
        while (k >= lo && cross(r[k - 2], r[k - 1], p[i]) <= 0) k--;
        r[k++] = p[i];
    }
    r.resize(k - 1);
    return r;
}

unsigned objectCount() {
    const uint32_t end = rd<uint32_t>(kObjectsEnd);
    if (end < kObjects || (end - kObjects) % kObjSize != 0 || (end - kObjects) / kObjSize > kMaxObjects) return 0;
    return (end - kObjects) / kObjSize;
}

void takeShapes(int level) {
    const unsigned n = objectCount();
    uint64_t key = 1469598103934665603ull;
    auto mix = [&key](uint32_t v) { key = (key ^ v) * 1099511628211ull; };
    mix(uint32_t(level)), mix(n);
    for (unsigned i = 0; i < n; i++)
        for (uint32_t f : {0x04u, 0x08u, 0x1Cu, 0x24u, 0x30u}) mix(rd<uint32_t>(kObjects + i * kObjSize + f));
    if (key == g_shapeKey) return;
    g_shapeKey = key;
    std::vector<int32_t> s = {int32_t(n)};
    g_basePos.clear();
    g_shapeFlags.clear();
    g_hulls.clear();
    for (unsigned i = 0; i < n; i++) {
        const uint32_t o = kObjects + i * kObjSize, info = rd<uint32_t>(o);
        const uint32_t tri = rd<uint32_t>(o + 4), end = rd<uint32_t>(o + 8);
        const int px = rd<int32_t>(o + 0x10), pz = rd<int32_t>(o + 0x18);
        std::vector<std::pair<int, int>> p;
        if (end > tri && (end - tri) % 0x60 == 0 && inRam(tri, end - tri))
            for (uint32_t t = tri; t < end; t += 0x60)
                for (int k = 0; k < 3; k++) p.push_back({rd<int32_t>(t + 0x28 + k * 12), rd<int32_t>(t + 0x30 + k * 12)});
        p = hull(std::move(p));
        if (p.size() < 3) {   /* no collision: a square in its bounding circle */
            const int r = std::max(64, rd<int32_t>(o + 0xC) / 4 * 7 / 10), x = px / 4, z = pz / 4;
            p = {{x - r, z - r}, {x + r, z - r}, {x + r, z + r}, {x - r, z + r}};
        }
        const unsigned tough = inRam(info, 0x4C) ? rd<uint8_t>(info + 4) : 0;
        int flags = 0;
        if (tough == 1 || tough == 0xFF) flags |= MO_SMALL;   /* (obj_tally doesn't count these as buildings) */
        if (rd<int32_t>(o + 0x30) == 0x38) flags |= MO_END;
        if (rd<uint8_t>(o + 0xEB) != 0) flags |= MO_PATH;
        s.push_back(flags);
        s.push_back(int32_t(p.size()));
        for (const auto &v : p) s.push_back(v.first), s.push_back(v.second);
        g_basePos.push_back(px), g_basePos.push_back(pz);
        g_shapeFlags.push_back(flags);
        g_hulls.push_back(std::move(p));
    }
    g_shapesSerial++;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_shapes = std::move(s);
}

/* obj_parts_destroyed (77E20.c): every part the level's list names for this path building is at 100 */
bool pathPartsDown(uint32_t obj) {
    const uint32_t t = rd<uint32_t>(0x803BE708u);   /* gPathParts */
    if (!inRam(t, 4)) return false;
    const int n = rd<int32_t>(t);
    if (n < 0 || n > 64 || !inRam(t, 4 + uint32_t(n) * 0x18)) return false;
    for (int i = 0; i < n; i++) {
        const uint32_t r = t + 4 + uint32_t(i) * 0x18;
        if (rd<uint32_t>(r) != obj) continue;
        const int parts = std::min(16, rd<int32_t>(r + 4));
        for (int k = 0; k < parts; k++)
            if (rd<uint8_t>(obj + 0xEC + rd<uint8_t>(r + 8 + k)) != 100) return false;
        return true;
    }
    return false;
}

/* the records of `size` bytes at `base`: how many there are, held to `max` */
int listCount(uint32_t base, int n, uint32_t size, int max) {
    return n > 0 && n <= max && inRam(base, uint32_t(n) * size) ? n : 0;
}

/* the carrier's reach: how far before its centre it touches a building (map units; measured: 35 to 71 over its crashes
 * into levels 1, 3 and 9), and half the width of what it needs */
const double kCarrierFront = 55, kCarrierHalf = 20;

/* the carrier's place and direction, and what it meets first */
struct Ahead {
    double x, z, dx, dz;        /* map units; the unit vector it drives along */
    double gap = 1e9;           /* from its centre to the nearest thing in its way */

    double forward(double px, double pz) const { return (px - x) * dx + (pz - z) * dz; }
    /* the nearest point of the outline (1/8 units, moved by mx, mz) inside its width */
    void meet(const std::vector<std::pair<int, int>> &p, double mx, double mz) {
        double first = 1e9, last = -1e9;
        for (size_t i = 0; i < p.size(); i++) {
            const auto &a = p[i], &b = p[(i + 1) % p.size()];
            const double ax = a.first / 8.0 + mx, az = a.second / 8.0 + mz, bx = b.first / 8.0 + mx, bz = b.second / 8.0 + mz;
            const double f0 = forward(ax, az), f1 = forward(bx, bz);
            const double s0 = (ax - x) * dz - (az - z) * dx, s1 = (bx - x) * dz - (bz - z) * dx;
            double t0 = 0, t1 = 1;
            if (s0 == s1) {
                if (std::abs(s0) > kCarrierHalf) continue;
            } else {
                const double u = (-kCarrierHalf - s0) / (s1 - s0), v = (kCarrierHalf - s0) / (s1 - s0);
                t0 = std::max(t0, std::min(u, v)), t1 = std::min(t1, std::max(u, v));
                if (t0 > t1) continue;
            }
            for (double t : {t0, t1}) first = std::min(first, f0 + (f1 - f0) * t), last = std::max(last, f0 + (f1 - f0) * t);
        }
        if (last > 0) gap = std::min(gap, std::max(0.0, first));   /* (else behind it, or beside its way) */
    }
    void meet(double px, double pz) {
        const double f = forward(px, pz);
        if (f > 0) gap = std::min(gap, f);
    }
};

/* tenths of a second until the carrier touches what is `gap` map units before its centre, at the speed it had over the
 * last second or so of play (retraces, 60 a second); -1: not known (nothing there, standing still, just started) */
int carrierEta(unsigned frames, double x, double z, double gap, bool paused) {
    static unsigned from;
    static double fromX, fromZ, perSec;
    static int last = -1;
    if (paused) {
        from = frames, fromX = x, fromZ = z;
        return last;
    }
    const double way = std::hypot(x - fromX, z - fromZ);
    if (frames < from || frames - from > 240 || way > 500) from = frames, fromX = x, fromZ = z, perSec = 0;
    else if (frames - from >= 45) perSec = way * 60.0 / double(frames - from), from = frames, fromX = x, fromZ = z;
    last = perSec > 1 && gap < 1e8 ? int(std::min(6000.0, std::max(0.0, gap - kCarrierFront) / perSec * 10.0)) : -1;
    return last;
}

/* is the game's target the one of the attempt before?  It stays in memory over a restart until the game looks again:
 * after a load, or a jump of the carrier back to its start, it counts once it has changed */
bool targetStale(int dist, int tx, int tz, int cx, int cz) {
    static int shapes = -1, atX, atZ, oldDist, oldX, oldZ;
    static bool stale;
    if (shapes != g_shapesSerial || std::abs(cx - atX) > 2000 || std::abs(cz - atZ) > 2000)
        stale = true, oldDist = dist, oldX = tx, oldZ = tz;
    else if (dist != oldDist || tx != oldX || tz != oldZ)
        stale = false;
    shapes = g_shapesSerial, atX = cx, atZ = cz;
    return stale;
}

void takeState(unsigned frames) {
    std::vector<int32_t> s(MW_COUNT, 0);
    const uint64_t mode = rd<uint64_t>(0x80364A90u);
    const int level = rd<int32_t>(0x802E8BDCu);
    const uint32_t lvl = rd<uint32_t>(0x80358074u);
    const bool in = (mode & kLevelModes) != 0 && level >= 0 && level < 60 && inRam(lvl, 0xC8);
    s[MW_IN_LEVEL] = in;
    s[MW_LEVEL] = level;
    if (in) {
        wantImage(level);
        takeShapes(level);
        const uint32_t info = 0x802E8F94u + uint32_t(level) * 0x44u;
        const bool timed = rd<uint8_t>(info) != 1;
        s[MW_SHAPES] = g_shapesSerial;
        s[MW_KIND] = rd<uint8_t>(info);
        s[MW_TARGET] = rd<int32_t>(info + 0x18);
        const bool carrier = rd<uint8_t>(0x803643DBu) != 0;
        s[MW_FLAGS] = (carrier ? MF_CARRIER : 0) | (rd<uint8_t>(0x803643D7u) ? MF_DONE : 0) |
                      (rd<uint8_t>(0x803643D6u) ? MF_FAILED : 0) | (rd<uint8_t>(0x802E8BD0u) ? MF_PAUSED : 0) |
                      (timed ? MF_TIMED : 0) | (mode & kModeAttract ? MF_DEMO : 0) |
                      (rd<uint8_t>(0x80364AC1u) ? MF_SHUTTLE : 0);
        s[MW_PX] = rd<int32_t>(0x803643E0u), s[MW_PZ] = rd<int32_t>(0x803643E8u);
        s[MW_HEADING] = rd<uint16_t>(0x80364440u) & 0xFFF;
        {   /* the view matrix of the last frame built (an N64 Mtx in gDynamicBufs) */
            const uint32_t dyn = 0x803156F8u + (rd<uint8_t>(0x8035805Cu) & 1) * 0x21498u;
            double m[4][4], yaw = 0, pitch = 0;
            orbit::Vec3 eye, fwd;
            orbit::mtxFromN64(reinterpret_cast<const uint32_t *>(uintptr_t(dyn + 0x140u)), m);
            if (orbit::viewEye(m, eye, fwd)) orbit::angles(fwd, yaw, pitch);
            s[MW_VIEW] = int(std::lround(yaw * 4096.0 / 360.0)) & 0xFFF;
        }
        s[MW_VEHICLE] = rd<uint8_t>(0x80364456u);
        s[MW_TDIST] = s[MW_ETA] = -1;
        Ahead ahead{};
        ahead.gap = 1e9;
        if (carrier) {
            s[MW_CX] = rd<int32_t>(0x803EF6DCu), s[MW_CZ] = rd<int32_t>(0x803EF6E4u);
            s[MW_CHEADING] = rd<uint16_t>(0x803EF630u + 0x4Eu) & 0xFFF;
            s[MW_CSX] = rd<int32_t>(0x803EF6F4u), s[MW_CSZ] = rd<int32_t>(0x803EF6F8u);
            s[MW_ROUTE] = rd<int32_t>(0x803EF6F0u);
            const int d = rd<int32_t>(0x803F7660u);
            s[MW_TX] = rd<int32_t>(0x803F7670u), s[MW_TZ] = rd<int32_t>(0x803F7678u);
            /* -1: none (the game's 9999999), -2: not looked for yet (place 0, 0, or the last attempt's) */
            const bool stale = targetStale(d, s[MW_TX], s[MW_TZ], s[MW_CX], s[MW_CZ]);
            s[MW_TDIST] = stale || (s[MW_TX] == 0 && s[MW_TZ] == 0) ? -2 : d >= 0 && d < 9999999 ? d : -1;
            const double h = s[MW_CHEADING] * 2 * 3.14159265358979 / 4096;
            ahead.x = s[MW_CX] / 32.0, ahead.z = s[MW_CZ] / 32.0, ahead.dx = std::sin(h), ahead.dz = std::cos(h);
            if (s[MW_TDIST] >= 0) ahead.meet(s[MW_TX] / 32.0, s[MW_TZ] / 32.0);
            s[MW_DANGER] = rd<uint8_t>(0x80364A6Fu);
        }
        s[MW_PEOPLE] = rd<uint8_t>(0x8036EA79u), s[MW_PEOPLE_ALL] = rd<uint8_t>(0x8036EB93u);
        s[MW_TIME] = timed ? rd<uint16_t>(0x80367BF6u) : 0;
        s[MW_LAP] = rd<uint8_t>(0x80367B54u);
        const unsigned n = std::min(objectCount(), unsigned(g_basePos.size() / 2));
        s[MW_N_OBJ] = int(n);
        for (unsigned i = 0; i < n; i++) {
            const uint32_t o = kObjects + i * kObjSize, model = rd<uint32_t>(o);
            int flags = g_shapeFlags[i];
            const bool down = rd<uint8_t>(o + 0xEA) != 0;
            const int parts = std::min<int>(16, rd<uint8_t>(o + 0xE9));
            int pct = 0;
            for (int k = 0; k < parts; k++) pct += std::min<int>(100, rd<uint8_t>(o + 0xEC + k));
            if (flags & MO_PATH) {
                s[MW_PATH]++;
                if (pathPartsDown(o)) s[MW_PATH_DOWN]++, flags &= ~MO_PATH;   /* (out of the carrier's way) */
            }
            if (!(flags & (MO_SMALL | MO_END))) s[MW_BUILDINGS]++, s[MW_DOWN] += down;
            if (down) {
                flags |= MO_DOWN;
                if (inRam(model, 0x4C)) s[MW_MONEY] += rd<int32_t>(model + 8);
            }
            s.push_back(flags);
            s.push_back(down ? 100 : parts ? pct / parts : 0);
            s.push_back(rd<int32_t>(o + 0x10) - g_basePos[i * 2]);
            s.push_back(rd<int32_t>(o + 0x18) - g_basePos[i * 2 + 1]);
            if ((flags & (MO_PATH | MO_DOWN)) == MO_PATH)
                ahead.meet(g_hulls[i], s[s.size() - 2] / 32.0, s[s.size() - 1] / 32.0);
        }
        {
            const uint32_t p = rd<uint32_t>(0x8036BED8u);
            const int k = listCount(p, rd<uint16_t>(0x8036EB90u), 0x88, 400);
            s[MW_N_RDU] = k;
            for (int i = 0; i < k; i++) {
                const uint32_t r = p + uint32_t(i) * 0x88;
                const int lit = rd<uint8_t>(r + 6) != 0;
                s.push_back(rd<int16_t>(r)), s.push_back(rd<int16_t>(r + 4)), s.push_back(lit);
                s[MW_RDUS_LIT] += lit;
            }
        }
        {
            const uint32_t p = 0x80364460u, end = rd<uint32_t>(0x803649D0u);
            const int k = end > p && (end - p) % 0x74 == 0 ? listCount(p, int((end - p) / 0x74), 0x74, 12) : 0;
            s[MW_N_VEH] = k;
            for (int i = 0; i < k; i++) {
                const uint32_t r = p + uint32_t(i) * 0x74;
                s.push_back(rd<int32_t>(r + 0x5C));
                s.push_back(rd<int32_t>(r + 0x64) / 32), s.push_back(rd<int32_t>(r + 0x6C) / 32);
            }
        }
        for (int i = 0, k = listCount(0x8039B070u, rd<int32_t>(0x8039B610u), 0x48, 20); i < k; i++) {
            const uint32_t r = 0x8039B070u + uint32_t(i) * 0x48;
            if (rd<uint8_t>(r + 0x18) == 0) continue;   /* exploded */
            s[MW_N_TNT]++;
            s.push_back(rd<int32_t>(r) / 32), s.push_back(rd<int32_t>(r + 8) / 32);
            s.push_back(rd<int32_t>(r + 0x14) != 0);
        }
        for (int i = 0, k = listCount(0x8039AF00u, rd<int32_t>(0x8039B068u), 0x18, 15); i < k; i++) {
            const uint32_t r = 0x8039AF00u + uint32_t(i) * 0x18;
            if (rd<uint8_t>(r + 7) != 0) continue;      /* collected */
            s[MW_N_CRATE]++;
            s.push_back(rd<int16_t>(r)), s.push_back(rd<int16_t>(r + 4));
        }
        for (int i = 0, k = listCount(0x803FBBB0u, rd<uint8_t>(0x803FC1F0u), 0x14, 8); i < k; i++) {
            const uint32_t r = 0x803FBBB0u + uint32_t(i) * 0x14;
            s[MW_N_COMM]++;
            s.push_back(rd<int32_t>(r) / 32), s.push_back(rd<int32_t>(r + 8) / 32);
            s.push_back(rd<uint16_t>(r + 0x10) != 0);
        }
        for (int i = 0, k = listCount(0x8039C718u, rd<int32_t>(0x8039C7F8u), 0x1C, 8); i < k; i++) {
            const uint32_t r = 0x8039C718u + uint32_t(i) * 0x1C;
            s[MW_N_SLOT]++;
            s.push_back(rd<int32_t>(r) / 32), s.push_back(rd<int32_t>(r + 8) / 32), s.push_back(rd<uint8_t>(r + 0x11) != 0);
            if (s.back() == 0) ahead.meet(s[s.size() - 3], s[s.size() - 2]);   /* (an open gap in its way) */
        }
        for (int i = 0, k = listCount(0x8039C550u, rd<int32_t>(0x8039C710u), 0x38, 8); i < k; i++) {
            const uint32_t r = 0x8039C550u + uint32_t(i) * 0x38;
            s[MW_N_BLOCK]++;
            s.push_back(rd<int32_t>(r) / 32), s.push_back(rd<int32_t>(r + 8) / 32), s.push_back(rd<uint8_t>(r + 0x11) != 0);
        }
        if (carrier) {
            const int eta = carrierEta(frames, ahead.x, ahead.z, ahead.gap, (s[MW_FLAGS] & MF_PAUSED) != 0);
            if (s[MW_TDIST] >= 0) s[MW_ETA] = eta;
        }
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    s[MW_IMAGE] = in ? g_imageSerial : 0;
    s[MW_SERIAL] = g_state.empty() ? 0 : g_state[MW_SERIAL];
    if (s == g_state) return;
    s[MW_SERIAL] = ++g_serial;
    g_state = std::move(s);
}

/* ---- testing ------------------------------------------------------------------------ */
std::vector<unsigned> g_testFrames;
bool g_testLevels;
std::string g_testDir = ".";

void writeWords(const std::string &name, const std::vector<int32_t> &w) {
    FILE *f = fopen((g_testDir + "/" + name).c_str(), "wb");
    if (f == nullptr) {
        host_log("live: --map-test: can't write %s\n", name.c_str());
        return;
    }
    fwrite(w.data(), 4, w.size(), f);
    fclose(f);
}

void testLevels() {
    for (int l = 0; l < 60; l++) {
        const uint8_t *file = nullptr;
        size_t size = 0;
        Image im;
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        if (port_level_original(l, &file, &size) != 0 || !drawLevel(file, size, im, err)) {
            host_log("live: --map-test: level %d: no picture (%s)\n", l, err.c_str());
            continue;
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        size_t drawn = 0;
        std::vector<uint8_t> rgba;
        for (uint32_t p : im.px) {
            drawn += p >> 24 != 0;
            rgba.insert(rgba.end(), {uint8_t(p >> 16), uint8_t(p >> 8), uint8_t(p), uint8_t(p >> 24)});
        }
        size_t n = 0;
        char name[64];
        snprintf(name, sizeof name, "/map_level_%02d.png", l);
        if (uint8_t *png = tc_png_encode(rgba.data(), uint32_t(im.w), uint32_t(im.h), &n)) {
            if (FILE *f = fopen((g_testDir + name).c_str(), "wb")) fwrite(png, 1, n, f), fclose(f);
            free(png);
        }
        host_log("live: --map-test: level %d: %dx%d, scale %.3f, %.0f%% covered, %.0f ms\n", l, im.w, im.h, im.scale,
                 100.0 * double(drawn) / double(im.px.size()), ms);
    }
}

}  // namespace

void mapEnable(bool on) {
    g_on = on;
}

bool mapEnabled() {
    return g_on;
}

void mapWatch(bool on) {
    g_watched = on;
}

void mapVi(unsigned frames) {
    readNames();
    if (g_testLevels) {
        g_testLevels = false;
        testLevels();
    }
    if (!g_testFrames.empty()) g_watched = true;
    if (!g_on || !g_watched) return;
    static unsigned tick;
    if ((tick++ & 1) == 0) takeState(frames);
    if (!g_testFrames.empty() && frames >= g_testFrames.front()) {
        const std::vector<int32_t> image = mapImage();
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (image.empty() && !g_state.empty() && g_state[MW_IN_LEVEL]) return;   /* (the picture is on its way) */
        }
        const std::string base = "map_" + std::to_string(g_testFrames.front()) + "_";
        g_testFrames.erase(g_testFrames.begin());
        std::vector<int32_t> st;
        mapState(0, st);
        writeWords(base + "state.bin", st);
        writeWords(base + "shapes.bin", mapShapes());
        writeWords(base + "image.bin", image);
        host_log("live: --map-test: %s at frame %u (level %d \"%s\")\n", base.c_str(), frames,
                 st.empty() ? -1 : st[MW_LEVEL], st.empty() ? "" : mapLevelName(st[MW_LEVEL]).c_str());
    }
}

bool mapState(int serial, std::vector<int32_t> &out) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.empty() || g_state[MW_SERIAL] == serial) return false;
    out = g_state;
    return true;
}

std::vector<int32_t> mapShapes() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_shapes;
}

std::vector<int32_t> mapImage() {
    std::shared_ptr<const Image> im;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        im = g_image;
    }
    std::vector<int32_t> r;
    if (!im) return r;
    r.reserve(5 + im->px.size());
    r = {im->w, im->h, im->left, im->top, int32_t(std::lround(im->scale * 1024))};
    for (uint32_t p : im->px) r.push_back(int32_t(p));
    return r;
}

std::string mapLevelName(int level) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return level >= 0 && level < 60 ? g_names[level] : std::string();
}

bool mapSetTest(const std::string &spec) {
    size_t p = 0;
    while (p <= spec.size()) {
        const size_t q = std::min(spec.find(',', p), spec.size());
        const std::string w = spec.substr(p, q - p);
        if (w == "levels") g_testLevels = true;
        else {
            char *end = nullptr;
            const unsigned long f = strtoul(w.c_str(), &end, 10);
            if (w.empty() || *end != 0) return false;
            g_testFrames.push_back(unsigned(f));
        }
        p = q + 1;
    }
    std::sort(g_testFrames.begin(), g_testFrames.end());
    return true;
}

void mapSetTestDir(const std::string &dir) {
    g_testDir = dir;
}

}  // namespace live
