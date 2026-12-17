/* The live level map for a second screen (live_map.cpp): what a view outside the game needs to draw the level
 * from above while it is played.  Android's lower screen draws it (android/app/java SecondScreen.java,
 * MapDraw.java; live_android.cpp hands it over); on Windows only the tests use it (--map-test).
 *
 * Three pieces, each with a serial that changes when it does:
 *   the picture  the level's drawn triangles from straight above, textured, made once per level on a thread of
 *                its own;
 *   the shapes   each level object's outline (the convex hull of its collision triangles), once per load;
 *   the state    the positions and counts of this moment, copied on the game's thread at every second retrace.
 * The game's memory is only read, so the game runs exactly as without it.
 *
 * Coordinates: map units (the game's world units / 32) unless said otherwise.  On the map +z is up and +x is
 * to the LEFT: the world is right-handed with y up, so looking down with +z ahead, +x lies on the left. */
#ifndef LIVE_MAP_H
#define LIVE_MAP_H

#include <cstdint>
#include <string>
#include <vector>

namespace live {

/* the state's words (MapDraw.java has the same list) */
enum MapWord {
    MW_SERIAL, MW_IN_LEVEL, MW_SHAPES, MW_IMAGE, MW_LEVEL, MW_KIND, MW_TARGET, MW_FLAGS,
    MW_PX, MW_PZ,                 /* the player, 1/32 units */
    MW_HEADING,                   /* the player's, 0..4095: 0 = +z, 0x400 = +x */
    MW_VIEW,                      /* the camera's, the same way */
    MW_VEHICLE,                   /* VEH_*: 0 on foot */
    MW_CX, MW_CZ, MW_CHEADING,    /* the carrier (1/32 units) */
    MW_CSX, MW_CSZ, MW_ROUTE,     /* its start and the length of its route (1/32 units) */
    MW_TDIST, MW_TX, MW_TZ,       /* its next target: distance (-1: none, -2: not known yet), place (1/32 units) */
    MW_ETA, MW_DANGER,            /* tenths of a second until it hits something (-1: not known); 0 far, 1 near, 2 very near */
    MW_DOWN, MW_BUILDINGS,        /* the level's counted buildings destroyed, and all */
    MW_PATH_DOWN, MW_PATH,        /* those in the carrier's way */
    MW_RDUS_LIT, MW_PEOPLE, MW_PEOPLE_ALL, MW_MONEY,
    MW_TIME,                      /* tenths of a second left (timed levels) */
    MW_LAP,
    MW_N_OBJ, MW_N_RDU, MW_N_VEH, MW_N_TNT, MW_N_CRATE, MW_N_COMM, MW_N_SLOT, MW_N_BLOCK,
    MW_COUNT = 48
    /* then the lists, in the order of their counts:
     *   object  flags (MO_*), damage 0..100, x and z moved since the shapes were taken (1/32 units)
     *   RDU     x, z, lit          vehicle  type, x, z       TNT   x, z, fuse burning
     *   crate   x, z               comm     x, z, taken      slot  x, z, filled
     *   block   x, z, in its slot */
};
enum MapFlag { MF_CARRIER = 1, MF_DONE = 2, MF_FAILED = 4, MF_PAUSED = 8, MF_TIMED = 16, MF_DEMO = 32, MF_SHUTTLE = 64 };
enum MapObjFlag { MO_DOWN = 1, MO_PATH = 2, MO_SMALL = 4, MO_END = 8 };

/* the second screen's setting (video.second_screen), and whether something shows the map: the state is only
 * collected while both hold */
void mapEnable(bool on);
bool mapEnabled();
void mapWatch(bool on);

/* the game's thread, at every retrace */
void mapVi(unsigned frames);

/* any thread.  The state when it changed since `serial` (false: it didn't) */
bool mapState(int serial, std::vector<int32_t> &out);
/* the shapes: count, then for each object: flags (MO_SMALL, MO_END, MO_PATH), points, then x, z per point (1/8 units) */
std::vector<int32_t> mapShapes();
/* the picture: width, height, x of its left edge, z of its top edge, picture pixels per map unit * 1024, then
 * 0xAARRGGBB pixels from the top left (alpha 0: nothing there); empty while there is none */
std::vector<int32_t> mapImage();
std::string mapLevelName(int level);

/* (testing) --map-test F,F..: the pieces at those frames into DIR (map_F_state.bin, _shapes.bin, _image.bin:
 * their words, little-endian); "levels": every level's picture as map_level_NN.png */
bool mapSetTest(const std::string &spec);
void mapSetTestDir(const std::string &dir);

}  // namespace live

#endif
