/* The level map's drawing: the game's state (live_map.h has the layout) on a Canvas, with nothing of Android but
 * android.graphics, so it can be drawn off a device too.  All of it runs on one thread.
 *
 * On the map +z is up and +x to the left (live_map.h), turned so that the view's direction is up when `turn`
 * is on.  Headings: 4096 to a turn, 0 = +z, 1024 = +x: counter-clockwise on the map. */
package io.github.jrsegrist.blastdecorps;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

final class MapDraw {
    /* the state's words (live_map.h MapWord) */
    static final int SERIAL = 0, IN_LEVEL = 1, SHAPES = 2, IMAGE = 3, LEVEL = 4, KIND = 5, TARGET = 6, FLAGS = 7,
        PX = 8, PZ = 9, HEADING = 10, VIEW = 11, VEHICLE = 12, CX = 13, CZ = 14, CHEADING = 15, CSX = 16, CSZ = 17,
        ROUTE = 18, TDIST = 19, TX = 20, TZ = 21, ETA = 22, DANGER = 23, DOWN = 24, BUILDINGS = 25, PATH_DOWN = 26,
        PATH = 27, RDUS_LIT = 28, PEOPLE = 29, PEOPLE_ALL = 30, MONEY = 31, TIME = 32, LAP = 33, N_OBJ = 34,
        N_RDU = 35, N_VEH = 36, N_TNT = 37, N_CRATE = 38, N_COMM = 39, N_SLOT = 40, N_BLOCK = 41, COUNT = 48;
    static final int F_CARRIER = 1, F_DONE = 2, F_FAILED = 4, F_PAUSED = 8, F_TIMED = 16, F_DEMO = 32;
    static final int O_DOWN = 1, O_PATH = 2, O_SMALL = 4, O_END = 8;
    private static final String[] VEHICLES = { "", "Sideswipe", "Thunderfist", "Skyfall", "Ramdozer", "Backlash", "Crane",
        "Train", "American Dream", "J-Bomb", "Ballista", "Barge", "", "Police car", "A-Team van", "Starski", "Cyclone Suit",
        "Barge", "Barge" };

    boolean turn;             /* the view's direction is up (else +z) */
    boolean showRdus = true;  /* the ones not found yet too */

    private int[] s = new int[COUNT];
    private String name = "";
    private Path[] shapes = new Path[0];
    private float[][] box = new float[0][];   /* the shapes' x0, z0, x1, z1 (map units) */
    private Bitmap image;
    private int[] head;
    /* what is in the middle (map units), pixels per map unit for a screen 1000 high, following the player */
    private float midX, midZ, zoom = 0.55f;
    private boolean follow = true;
    private boolean fit;      /* the whole level */
    private int lastLevel = -1;
    private float turned;     /* degrees, clockwise */

    private int w = 1, h = 1;
    private float u = 1;      /* a thousandth of the screen's smaller side */
    private final Matrix toScreen = new Matrix();
    private final Paint fill = new Paint(), line = new Paint(), text = new Paint(), pic = new Paint();
    private final float[] pt = new float[2];
    private final Path arrow = new Path();

    private static final class Button {
        final int id;
        final String label;
        final boolean on;
        float x0, y0, x1, y1;

        Button(int id, String label, boolean on) {
            this.id = id;
            this.label = label;
            this.on = on;
        }
    }
    private final List<Button> buttons = new ArrayList<Button>();

    MapDraw() {
        for (Paint p : new Paint[] { fill, line, text }) p.setAntiAlias(true);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeJoin(Paint.Join.ROUND);
        pic.setFilterBitmap(true);
        arrow.moveTo(0, -1.35f);
        arrow.lineTo(0.95f, 1.05f);
        arrow.lineTo(0, 0.55f);
        arrow.lineTo(-0.95f, 1.05f);
        arrow.close();
    }

    int level() {
        return lastLevel;
    }

    void setName(String n) {
        name = n == null ? "" : n;
    }

    void setImage(Bitmap b, int[] header) {
        image = b;
        head = header;
    }

    void setShapes(int[] d) {
        if (d == null) d = new int[] { 0 };
        int n = d[0], at = 1;
        shapes = new Path[n];
        box = new float[n][];
        for (int i = 0; i < n; i++) {
            int k = d[at + 1];
            at += 2;
            Path p = new Path();
            float[] b = { Float.MAX_VALUE, Float.MAX_VALUE, -Float.MAX_VALUE, -Float.MAX_VALUE };
            for (int j = 0; j < k; j++, at += 2) {
                float x = d[at] / 8f, z = d[at + 1] / 8f;
                if (j == 0) p.moveTo(x, z);
                else p.lineTo(x, z);
                b[0] = Math.min(b[0], x);
                b[1] = Math.min(b[1], z);
                b[2] = Math.max(b[2], x);
                b[3] = Math.max(b[3], z);
            }
            p.close();
            shapes[i] = p;
            box[i] = b;
        }
    }

    void setState(int[] state) {
        s = state;
        if (s[LEVEL] != lastLevel) {
            lastLevel = s[LEVEL];
            follow = true;
            fit = false;
        }
    }

    boolean animating() {
        return s[IN_LEVEL] != 0 && (s[FLAGS] & F_CARRIER) != 0 && s[TDIST] >= 0;
    }

    /* ---- touch ---- */
    /* fingers moved by dx, dy and spread by `scale` around fx, fy */
    void drag(float dx, float dy, float scale, float fx, float fy) {
        if (s[IN_LEVEL] == 0) return;
        float z0 = pixels(), a = (float) Math.toRadians(turned);
        if (fit) {
            zoom = z0 * 1000f / h;
            fit = false;
        }
        float z1 = Math.max(0.02f, Math.min(6f, zoom * scale)) * h / 1000f;
        zoom = z1 * 1000f / h;
        /* the map point under the fingers stays under them */
        float ox = fx - dx - w / 2f, oy = fy - dy - h / 2f, nx = fx - w / 2f, ny = fy - h / 2f;
        float c = (float) Math.cos(a), n = (float) Math.sin(a);
        float mx = ox / z0 - nx / z1, my = oy / z0 - ny / z1;
        if (scale != 1 && follow) return;   /* (a pinch while following: only the size) */
        follow = false;
        midX -= mx * c + my * n;
        midZ -= -mx * n + my * c;
    }

    /* true: a button was pressed */
    boolean tap(float x, float y) {
        for (Button b : buttons)
            if (x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1) {
                switch (b.id) {
                case 0:
                    follow = true;
                    if (fit) fit = false;
                    break;
                case 1:
                    fit = !fit;
                    if (!fit) follow = true;
                    break;
                case 2:
                    turn = !turn;
                    break;
                default:
                    showRdus = !showRdus;
                    break;
                }
                return true;
            }
        return false;
    }

    /* ---- drawing ---- */
    private float pixels() {
        if (fit && head != null) {
            float mw = head[0] * 1024f / head[4], mh = head[1] * 1024f / head[4];
            return Math.min(w / mw, (h - 218 * u) / mh);   /* (between the strip and the buttons) */
        }
        return zoom * h / 1000f;
    }

    private void place(float x, float z) {
        pt[0] = x;
        pt[1] = z;
        toScreen.mapPoints(pt);
    }

    private boolean near(float margin) {
        return pt[0] > -margin && pt[0] < w + margin && pt[1] > -margin && pt[1] < h + margin;
    }

    void draw(Canvas c, int width, int height) {
        w = width;
        h = height;
        u = Math.min(w, h) / 1000f;
        buttons.clear();
        c.drawColor(0xFF0B0E13);
        if (s[IN_LEVEL] == 0) {
            text.setTextAlign(Paint.Align.CENTER);
            text.setColor(0xFFFFC21A);
            text.setFakeBoldText(true);
            text.setTextSize(76 * u);
            c.drawText("BLAST DECORPS", w / 2f, h / 2f - 20 * u, text);
            text.setFakeBoldText(false);
            text.setColor(0xFF8E99A8);
            text.setTextSize(34 * u);
            c.drawText("The level map shows here while you play", w / 2f, h / 2f + 50 * u, text);
            return;
        }
        if (follow) {
            midX = s[PX] / 32f;
            midZ = s[PZ] / 32f;
        }
        float cx = midX, cz = midZ;
        if (fit && head != null) {
            cx = head[2] - head[0] * 512f / head[4];
            cz = head[3] - head[1] * 512f / head[4];
        }
        turned = turn && !fit ? s[VIEW] * 360f / 4096f : 0;
        float px = pixels();
        toScreen.reset();
        toScreen.postTranslate(-cx, -cz);
        toScreen.postScale(-px, -px);
        toScreen.postRotate(turned);
        toScreen.postTranslate(w / 2f, h / 2f + (fit ? 13 * u : 0));

        if (image != null && head != null) {
            c.save();
            c.concat(toScreen);
            c.translate(head[2], head[3]);
            c.scale(-1024f / head[4], -1024f / head[4]);
            c.drawBitmap(image, 0, 0, pic);
            c.restore();
        }
        route(c, px);
        objects(c, px);
        markers(c, px);
        actors(c, px);
        status(c);
        bar(c);
    }

    private void route(Canvas c, float px) {
        if ((s[FLAGS] & F_CARRIER) == 0) return;
        double a = s[CHEADING] * Math.PI / 2048;
        place(s[CX] / 32f, s[CZ] / 32f);
        float x = pt[0], y = pt[1];
        place((float) (s[CSX] + Math.sin(a) * s[ROUTE]) / 32f, (float) (s[CSZ] + Math.cos(a) * s[ROUTE]) / 32f);
        line.setPathEffect(new DashPathEffect(new float[] { 22 * u, 14 * u }, 0));
        line.setStrokeWidth(6 * u);
        line.setColor(0xC0FF4A3D);
        c.drawLine(x, y, pt[0], pt[1], line);
        line.setPathEffect(null);
        fill.setColor(0xFFFF4A3D);
        c.drawCircle(pt[0], pt[1], 9 * u, fill);
    }

    private void objects(Canvas c, float px) {
        int at = COUNT, n = Math.min(s[N_OBJ], shapes.length);
        for (int i = 0; i < n; i++) {
            int o = s[at + i * 4], pct = s[at + i * 4 + 1];
            float dx = s[at + i * 4 + 2] / 32f, dz = s[at + i * 4 + 3] / 32f;
            boolean down = (o & O_DOWN) != 0;
            if (down) dx = dz = 0;
            float[] b = box[i];
            place((b[0] + b[2]) / 2 + dx, (b[1] + b[3]) / 2 + dz);
            float size = Math.max(b[2] - b[0], b[3] - b[1]) * px;
            if (!near(size)) continue;
            int body, edge;
            if ((o & O_END) != 0) {
                body = 0x8030D060;
                edge = 0xFF7CFFA8;
            } else if (down) {
                body = 0x50000000;
                edge = 0x60707880;
            } else if ((o & O_PATH) != 0) {
                body = mix(0xD0FF8A1E, 0xD07A2B12, pct);
                edge = 0xFFFFE0B0;
            } else if ((o & O_SMALL) != 0) {
                /* (a fence's outline is the whole yard it runs around: not filled) */
                body = Math.max(b[2] - b[0], b[3] - b[1]) > 260 ? 0 : 0x70B4BCC8;
                edge = body == 0 ? 0x50DCE2EA : 0x90DCE2EA;
            } else {
                body = mix(0xC07FA8D8, 0xC0374A66, pct);
                edge = 0xFFDCE9FA;
            }
            if (down && (o & O_SMALL) != 0) continue;
            c.save();
            c.concat(toScreen);
            c.translate(dx, dz);
            fill.setColor(body);
            c.drawPath(shapes[i], fill);
            line.setColor(edge);
            line.setStrokeWidth(((o & O_SMALL) != 0 || down ? 1.5f : 3f) * u / px);
            c.drawPath(shapes[i], line);
            c.restore();
        }
    }

    private static int mix(int a, int b, int pct) {
        int r = 0;
        for (int k = 0; k < 32; k += 8) {
            int x = a >>> k & 255, y = b >>> k & 255;
            r |= (x + (y - x) * pct / 100) << k;
        }
        return r;
    }

    private void dot(Canvas c, float r, int color) {
        fill.setColor(0xFF101418);
        c.drawCircle(pt[0], pt[1], r + 3 * u, fill);
        fill.setColor(color);
        c.drawCircle(pt[0], pt[1], r, fill);
    }

    private void square(Canvas c, float r, int color) {
        fill.setColor(0xFF101418);
        c.drawRect(pt[0] - r - 3 * u, pt[1] - r - 3 * u, pt[0] + r + 3 * u, pt[1] + r + 3 * u, fill);
        fill.setColor(color);
        c.drawRect(pt[0] - r, pt[1] - r, pt[0] + r, pt[1] + r, fill);
    }

    private void label(Canvas c, String t, float dy, int color) {
        text.setTextAlign(Paint.Align.CENTER);
        text.setTextSize(27 * u);
        text.setFakeBoldText(true);
        text.setColor(0xE0000000);
        c.drawText(t, pt[0] + 2 * u, pt[1] + dy + 2 * u, text);
        text.setColor(color);
        c.drawText(t, pt[0], pt[1] + dy, text);
        text.setFakeBoldText(false);
    }

    private void markers(Canvas c, float px) {
        float k = Math.max(0.6f, Math.min(1.2f, px / 0.5f));   /* smaller from far away */
        int at = COUNT + s[N_OBJ] * 4;
        for (int i = 0; i < s[N_RDU]; i++, at += 3) {
            boolean lit = s[at + 2] != 0;
            if (!lit && !showRdus) continue;
            place(s[at], s[at + 1]);
            if (near(20 * u)) dot(c, 5.5f * u * k, lit ? 0xFF58E070 : 0xFFE070FF);
        }
        int veh = at;
        at += s[N_VEH] * 3;
        for (int i = 0; i < s[N_TNT]; i++, at += 3) {
            place(s[at], s[at + 1]);
            if (!near(40 * u)) continue;
            square(c, 10 * u * k, s[at + 2] != 0 ? 0xFFFFFFFF : 0xFFE03A2E);
            if (px > 0.3f) label(c, "TNT", -18 * u, 0xFFFF9A90);
        }
        for (int i = 0; i < s[N_CRATE]; i++, at += 2) {
            place(s[at], s[at + 1]);
            if (near(20 * u)) square(c, 8 * u * k, 0xFF9AD05A);
        }
        for (int i = 0; i < s[N_COMM]; i++, at += 3) {
            place(s[at], s[at + 1]);
            if (near(20 * u)) square(c, 9 * u * k, s[at + 2] != 0 ? 0xFF3F7F86 : 0xFF40E0F0);
        }
        for (int i = 0; i < s[N_SLOT]; i++, at += 3) {
            if (s[at + 2] != 0) continue;
            place(s[at], s[at + 1]);
            line.setColor(0xFFFFFFFF);
            line.setStrokeWidth(4 * u);
            if (near(20 * u)) c.drawCircle(pt[0], pt[1], 15 * u * k, line);
        }
        for (int i = 0; i < s[N_BLOCK]; i++, at += 3) {
            if (s[at + 2] != 0) continue;
            place(s[at], s[at + 1]);
            if (near(20 * u)) square(c, 12 * u * k, 0xFFD8D8D8);
        }
        at = veh;
        for (int i = 0; i < s[N_VEH]; i++, at += 3) {
            int t = s[at];
            if (t <= 0 || t >= VEHICLES.length || t == s[VEHICLE]) continue;   /* (the driver, the carrier, yours) */
            place(s[at + 1], s[at + 2]);
            if (!near(80 * u)) continue;
            dot(c, 13 * u * k, 0xFF4AA8FF);
            if (px > 0.3f) label(c, VEHICLES[t], -24 * u, 0xFFB8DCFF);
        }
    }

    private void arrowAt(Canvas c, int heading, float size, int color) {
        c.save();
        c.translate(pt[0], pt[1]);
        c.rotate(turned - heading * 360f / 4096f);
        c.scale(size, size);
        fill.setColor(color);
        c.drawPath(arrow, fill);
        line.setColor(0xFF101418);
        line.setStrokeWidth(0.22f);
        c.drawPath(arrow, line);
        c.restore();
    }

    private void actors(Canvas c, float px) {
        if ((s[FLAGS] & F_CARRIER) != 0) {
            int red = s[DANGER] == 2 ? 0xFFFF2A1E : s[DANGER] == 1 ? 0xFFFF9A1E : 0xFFFFE04A;
            if (s[TDIST] >= 0) {
                place(s[TX] / 32f, s[TZ] / 32f);
                double beat = (System.currentTimeMillis() % 900) / 900.0;
                line.setColor(red);
                line.setStrokeWidth(7 * u);
                c.drawCircle(pt[0], pt[1], (34 + 16 * (float) beat) * u, line);
            }
            place(s[CX] / 32f, s[CZ] / 32f);
            boolean here = near(0);
            if (here) {
                c.save();
                c.translate(pt[0], pt[1]);
                c.rotate(turned - s[CHEADING] * 360f / 4096f);
                float hw = Math.max((fit ? 8 : 13) * u, 28 * px), hl = Math.max((fit ? 18 : 30) * u, 62 * px);
                fill.setColor(0xFF101418);
                c.drawRect(-hw - 4 * u, -hl - 4 * u, hw + 4 * u, hl + 4 * u, fill);
                fill.setColor(0xFFFF4A3D);
                c.drawRect(-hw, -hl, hw, hl, fill);
                fill.setColor(0xFFFFFFFF);
                c.drawRect(-hw * 0.35f, -hl * 0.85f, hw * 0.35f, hl * 0.6f, fill);
                c.restore();
            } else edgeMark(c, 0xFFFF4A3D);
        }
        place(s[PX] / 32f, s[PZ] / 32f);
        if (near(0)) {
            fill.setColor(0x30FFFFFF);
            c.drawCircle(pt[0], pt[1], (fit ? 28 : 40) * u, fill);
            arrowAt(c, s[HEADING], (fit ? 15 : 21) * u, 0xFFFFE21A);
        } else edgeMark(c, 0xFFFFE21A);
    }

    /* something off the screen: an arrow at the edge toward it */
    private void edgeMark(Canvas c, int color) {
        float dx = pt[0] - w / 2f, dy = pt[1] - h / 2f;
        float top = 130 * u, m = 46 * u;
        float f = 1;
        if (dx != 0) f = Math.min(f, (w / 2f - m) / Math.abs(dx));
        if (dy != 0) f = Math.min(f, (dy < 0 ? h / 2f - top : h / 2f - 150 * u) / Math.abs(dy));
        c.save();
        c.translate(w / 2f + dx * f, h / 2f + dy * f);
        c.rotate((float) Math.toDegrees(Math.atan2(dx, -dy)));
        c.scale(20 * u, 20 * u);
        fill.setColor(color);
        c.drawPath(arrow, fill);
        line.setColor(0xFF101418);
        line.setStrokeWidth(0.22f);
        c.drawPath(arrow, line);
        c.restore();
    }

    /* ---- the strip at the top ---- */
    private float item(Canvas c, float x, String what, String value, int color) {
        text.setTextAlign(Paint.Align.LEFT);
        text.setFakeBoldText(false);
        text.setTextSize(24 * u);
        float wide = text.measureText(what);
        text.setColor(0xFF9AA6B5);
        c.drawText(what, x, 70 * u, text);
        text.setTextSize(36 * u);
        text.setFakeBoldText(true);
        wide = Math.max(wide, text.measureText(value));
        text.setColor(color);
        c.drawText(value, x, 108 * u, text);
        text.setFakeBoldText(false);
        return x + wide + 34 * u;
    }

    private static String clock(int tenths) {
        return String.format(Locale.ROOT, "%d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
    }

    private void status(Canvas c) {
        final int white = 0xFFF2F5F8;
        fill.setColor(0xD00B0E13);
        c.drawRect(0, 0, w, 122 * u, fill);
        text.setTextAlign(Paint.Align.LEFT);
        text.setTextSize(30 * u);
        text.setFakeBoldText(true);
        text.setColor(0xFFFFC21A);
        c.drawText(name.isEmpty() ? "Level " + s[LEVEL] : name, 24 * u, 36 * u, text);
        int f = s[FLAGS];
        String note = (f & F_DEMO) != 0 ? "Demo" : (f & F_DONE) != 0 ? "Complete!" : (f & F_FAILED) != 0 ? "Failed"
            : (f & F_PAUSED) != 0 ? "Paused" : "";
        text.setTextAlign(Paint.Align.RIGHT);
        text.setColor((f & F_FAILED) != 0 ? 0xFFFF6A5E : (f & F_DONE) != 0 ? 0xFF7CFFA8 : 0xFF9AA6B5);
        c.drawText(note, w - 24 * u, 36 * u, text);
        text.setFakeBoldText(false);

        float x = 24 * u;
        if ((f & F_TIMED) != 0) x = item(c, x, "Time left", clock(s[TIME]), s[TIME] < 100 ? 0xFFFF6A5E : white);
        switch (s[KIND]) {
        case 2:
            x = item(c, x, "Lap", Math.max(1, s[LAP]) + "/" + s[TARGET], white);
            break;
        case 4:
            x = item(c, x, "Targets", s[DOWN] + "/" + s[TARGET], white);
            break;
        case 8:
            x = item(c, x, "Damage", money(s[MONEY]) + " of " + money(s[TARGET]), white);
            break;
        default:
            break;
        }
        if (s[PATH] > 0) x = item(c, x, (f & F_CARRIER) != 0 ? "In the way" : "To destroy", "" + (s[PATH] - s[PATH_DOWN]),
            s[PATH] == s[PATH_DOWN] ? 0xFF7CFFA8 : 0xFFFFA94A);
        if ((f & F_CARRIER) != 0) {
            int color = s[DANGER] == 2 ? 0xFFFF5A4E : s[DANGER] == 1 ? 0xFFFFA94A : white;
            if (s[TDIST] == -1) x = item(c, x, "Carrier", "Path clear", 0xFF7CFFA8);
            else x = item(c, x, "Carrier hits in", s[ETA] < 0 ? "-" : "~" + (s[ETA] + 5) / 10 + " s", color);
        }
        if (s[BUILDINGS] > 0) x = item(c, x, "Buildings", s[DOWN] + "/" + s[BUILDINGS], white);
        if (s[N_RDU] > 0) x = item(c, x, "RDUs", s[RDUS_LIT] + "/" + (s[KIND] == 0x10 ? s[TARGET] : s[N_RDU]), white);
        if (s[PEOPLE_ALL] > 0) x = item(c, x, "Survivors", s[PEOPLE] + "/" + s[PEOPLE_ALL], white);
        if (s[KIND] != 8 && s[MONEY] > 0) item(c, x, "Damage", money(s[MONEY]), white);
    }

    private static String money(int v) {
        return String.format(Locale.ROOT, "$%,d", v);
    }

    /* ---- the buttons at the bottom ---- */
    private void bar(Canvas c) {
        if (!follow || fit) buttons.add(new Button(0, "Find me", false));
        buttons.add(new Button(1, "Whole level", fit));
        if (!fit) buttons.add(new Button(2, "Turn with view", turn));
        if (s[N_RDU] > 0) buttons.add(new Button(3, "Unfound RDUs", showRdus));
        text.setTextAlign(Paint.Align.LEFT);
        text.setTextSize(31 * u);
        float x = 20 * u, y0 = h - 96 * u, y1 = h - 20 * u;
        for (Button b : buttons) {
            b.x0 = x;
            b.y0 = y0;
            b.x1 = x + text.measureText(b.label) + 48 * u;
            b.y1 = y1;
            fill.setColor(b.on ? 0xF0FFC21A : 0xD01C232D);
            c.drawRoundRect(b.x0, b.y0, b.x1, b.y1, 18 * u, 18 * u, fill);
            text.setColor(b.on ? 0xFF14181E : 0xFFF2F5F8);
            c.drawText(b.label, x + 24 * u, y0 + 49 * u, text);
            x = b.x1 + 16 * u;
        }
    }
}
