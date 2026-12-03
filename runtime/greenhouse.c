/* The bigger greenhouse (biggreenhouse): a built greenhouse is 12 rows deeper, 7 x 19 fields
 * instead of 7 x 7. Hooks emitted by tools/recomp.py (GF_FARM).
 *
 * The fields: the farm's 45 x 25 (80071DFC) and the greenhouse's 7 x 7 (80074124) are 8 bytes each,
 * row after row, in the saved block; the greenhouse's rows go on towards -z (row y from z = 1220 -
 * 400 y, 8011E090). Rows 7-18 are kept in RAM nothing uses (8009B9F0) and saved in the card's file
 * past the game's own data. A field's address the game works out past the greenhouse's last row
 * (800742AC) is one of them (the farm's never get there).
 *
 * The model: the greenhouse is map 124 + the season; the area's model (pack + 0x2000, at 80128818)
 * is 24 parts of 1600 x 1600 sharing one vertex table, each part's polygons as GPU packets (a word
 * with the mode in its top byte and 08h in its low byte for a field, the texture words, the
 * colours, then the vertex numbers in halfwords), and after the parts a point per part (the
 * middle of its 1600 square) the renderer (8001C0D4) looks at to skip the parts out of sight.
 * The deeper greenhouse is made from it, by zone across x: on the fields and paths what is past
 * z = -1600 (the back edge) moves back 4800 and row 4's strip (z -800 to -400: the middle, no edge
 * in its colours) is repeated 12 times as rows 7-18; on the door's side (the box's column, x from 2000) the cut is at
 * -2000, so the shipping box's corner (the box, a placed thing at 2400 / -1480, and its shadow)
 * stays by the door, and the strip fills from there; the left wall (to x = -1888) is panes of 800
 * and pillars of 120: past -1080 moves back and its pillar + pane (-1080 to -160) is repeated 6
 * times, squeezed to 800. Rows 5 and 6 (darker towards the edge) get row 4's colours and give
 * theirs to rows 17 and 18. An old part is split where its polygons move or not (a part is drawn
 * or skipped by one point).
 * The new parts go after the old
 * ones; the old polygons stay where they are (the
 * fields' table, 8009E5F8: 45 a row, a pointer per field to its floor polygon, which the game
 * repaints when the field changes). The new model goes past what the area's data uses
 * (pack + *8005E328, which grows by it).
 *
 * The wide greenhouse (with buildorder, two more of the carpenter's works after the bigger one):
 * 7 more columns past the left wall (x -4400 to -1600), the 3rd stage beside rows 0-6 (49 fields)
 * and the 4th beside rows 7-18 (84); with the 3rd alone the room is already wide and the 4th's
 * part is bare ground (its floor without the field's mark). To the game the new fields are more rows of 7 (the same address sums): rows
 * 19-25 the 3rd stage's, 26-37 the 4th's, row 19 + r column x at world row r, world column x - 7
 * (x = -1620 + 400 (x - 7)); kept in RAM nothing uses (8009C400) and in the card's file. Where
 * the game goes from a place to a field (8011E090) or back (800D812C, the things drawn) the new
 * columns are worked out here; their floor polygons are in the fields' table past the 7 columns
 * of the first 19 rows (row 19 + r at r x 45 + 7 + x). */
#include "psx.h"
#include "psx_recomp.h"
#include <string.h>

#define GH_BUILT 0x80070D0Cu       /* halfword: the greenhouse is built */
#define GH_GRID 0x80074124u        /* 7 x 7 fields of 8 bytes */
#define GH_END 0x800742ACu         /* past its last row */
#define GH_EXTRA 0x8009B9F0u       /* rows 7-18 */
#define GH_COLS 7
#define GH_ROWS 19
#define GH_EXTRA_N (12 * GH_COLS * 8)
#define GH_WIDE 0x8009C400u        /* the wide greenhouse's fields: rows 19-37 */
#define WIDE_ROWS 19
#define GH_WIDE_N (WIDE_ROWS * GH_COLS * 8)
#define ALL_ROWS (GH_ROWS + WIDE_ROWS)
#define WIDE_DX 2800               /* the left wall moves out 7 columns */
#define MAP_NOW 0x800A046Cu        /* the map loaded (word) */
#define AREA_KIND 0x800A0466u      /* halfword: 6 the greenhouse */
#define FIELD_PRIMS 0x8009E5F8u    /* a pointer per field, 45 a row */
#define GRID_SIZES 0x80123E04u     /* (width, height) per grid (halfwords): the greenhouse's at +4 */
#define AREA_MODEL 0x80128818u     /* the area model's object: +0 the model, +4 its parts' points */
#define PACK_AT 0x8007AFF0u        /* -> the area's data */
#define PACK_USED 0x8005E328u      /* how much of it is used */
#define MODEL_INIT 0x8001BFA8u     /* (object, model) */
#define FLOOR_PAINT 0x8011E1E8u    /* (x, y, look): a field's floor polygon */
#define CUT (-1600)                /* past it (the back): moved back */
#define SRC_LO (-800)              /* the strip repeated: row 4 (the middle: no edge in its colours) */
#define SRC_HI (-400)
#define SRC_GAP 800                /* row 4 to row 7: 1200, then 400 each */
/* by x: the left wall (and the strip beside it) to x = -1888, the door's side from x = 2000 (the box's
 * column: from 1600, the old back edge beside the box stayed and stopped the farmer at z -1814) */
#define WALL_X (-1888)
#define DOOR_X 2000
#define WALL_CUT (-1080)           /* the wall: past its pillar at -1080 moved back ... */
#define WALL_UNIT 920              /* ... and the pillar + pane from -1080 to -160 repeated */
#define WALL_STEP 800              /* (each copy over 2 rows of the fields) */
#define DOOR_CUT (-2000)           /* the door's side: the shipping box's corner stays */
#define DEEPER 4800

static int big(void) {
    return g_cfg.biggreenhouse && MEM_R16(GH_BUILT) != 0 && build_has(2);
}

/* the wide greenhouse: 0 not, 1 the 3rd stage, 2 the 4th */
static int wide(void) {
    if (!big() || !g_cfg.buildorder) return 0;
    uint32_t owned = build_owned();
    return owned & 8u ? 2 : owned & 4u ? 1 : 0;
}

/* the rows to the game: 7, 19, 26 (+ the 3rd stage's), 38 */
static int rows_now(void) {
    if (!big()) return 7;
    int w = wide();
    return w == 2 ? ALL_ROWS : w == 1 ? GH_ROWS + 7 : GH_ROWS;
}

static uint32_t field(int x, int y) {
    return y < 7 ? GH_GRID + (uint32_t)((y * GH_COLS + x) * 8)
         : y < GH_ROWS ? GH_EXTRA + (uint32_t)(((y - 7) * GH_COLS + x) * 8)
         : GH_WIDE + (uint32_t)(((y - GH_ROWS) * GH_COLS + x) * 8);
}

/* the fields' table (45 a row): rows 0-18 the game's way, rows 19-37 past their 7 columns */
static uint32_t prim_slot(int x, int y) {
    return FIELD_PRIMS + (uint32_t)(y < GH_ROWS ? y * 45 + x : (y - GH_ROWS) * 45 + GH_COLS + x) * 4u;
}

uint32_t gh_addr(uint32_t a) {
    if (a >= GH_END && a < GH_END + GH_EXTRA_N + GH_WIDE_N && big()) {
        uint32_t off = a - GH_END;
        return off < GH_EXTRA_N ? GH_EXTRA + off : GH_WIDE + (off - GH_EXTRA_N);
    }
    return a;
}

/* 800DAF60 (grid, x, y): a field's address, 0 out of the grid */
int gh_field_at(CPU *c) {
    if (c->r[4] == 0 || !big()) return 0;
    int x = (int16_t)c->r[5], y = (int16_t)c->r[6];
    c->r[2] = x >= 0 && x < GH_COLS && y >= 0 && y < rows_now() ? field(x, y) : 0;
    return 1;
}

/* the greenhouse's rows in 8011E090 (slti v1, a2, 7: the place's row, 19 at most), in the things
 * drawn (800DA358: all the rows) and the night's (the height at sp+24) */
uint32_t gh_row_ok(uint32_t y, uint32_t ok) {
    return big() ? (int32_t)(int16_t)y < GH_ROWS : ok;
}

uint32_t gh_draw_row_ok(uint32_t y, uint32_t ok) {
    return big() ? (int32_t)(int16_t)y < rows_now() : ok;
}

/* a field drawn by lot among the greenhouse's (49), its address worked out from the number */
uint32_t gh_fields(uint32_t n) {
    return big() && n == 49 ? (uint32_t)(GH_COLS * rows_now()) : n;
}

void gh_night_rows(CPU *c) {
    if (big()) MEM_W32(c->r[29] + 24, (uint32_t)rows_now());
}

/* where a field of the greenhouse lies (its middle, as 800D812C): by its number, 7 a row */
void gh_bed_xz(int i, int32_t *x, int32_t *z) {
    int col = i % GH_COLS, row = i / GH_COLS;
    if (row >= GH_ROWS) {
        col -= GH_COLS;
        row -= GH_ROWS;
    }
    *x = 400 * col - 1420;
    *z = 1020 - 400 * row;
}

/* 8011E090 (the place at a0, -> its column at a1 and row at a2): a place past the old left edge
 * (x + 1620 < 0) in the wide greenhouse is one of the new columns. v0 as the game's: 2 before the
 * grid, 3 past it, else 0 a field, 1 not (in the greenhouse; 0 in another area) */
int gh_world_field(CPU *c) {
    int w = wide();

    if (!w) return 0;
    uint32_t p = c->r[4];
    int dx = (int16_t)(uint16_t)(MEM_R16(p) + 1620u);
    if (dx >= 0) return 0;                          /* the old columns: the game's */
    int dz = (int16_t)(uint16_t)(1220u - MEM_R16(p + 8));
    int col = GH_COLS + (dx - 399) / 400;           /* dx -1..-400: column 6, the next to the old */
    int row = dz < 0 ? -1 : dz / 400;
    MEM_W16(c->r[5], (uint16_t)col);
    MEM_W16(c->r[6], (uint16_t)(GH_ROWS + row));
    if (col < 0 || row < 0) { c->r[2] = 2; return 1; }
    if (row >= (w == 2 ? GH_ROWS : 7)) { c->r[2] = 3; return 1; }
    uint32_t prim = MEM_R32(prim_slot(col, GH_ROWS + row));
    if ((int16_t)MEM_R16(AREA_KIND) != 6) c->r[2] = 0;
    else c->r[2] = !prim || !(MEM_R32(prim) & 8u) ? 1 : 0;
    return 1;
}

/* 800D806C (column a0, row a1, a2 test the ground, grid a3): v0 0 a field to work (with a2 its
 * floor polygon marked 8), 1 not. Its slot in the fields' table is row x 45 + column, which for
 * the wide greenhouse's rows (19+) is not where they are (prim_slot): seeds fell on nothing. */
int gh_field_ok(CPU *c) {
    int col = (int16_t)c->r[4], row = (int16_t)c->r[5];
    if ((int16_t)c->r[7] != 1 || row < GH_ROWS || !wide()) return 0;
    if (col < 0 || col >= GH_COLS || row >= rows_now()) { c->r[2] = 1; return 1; }
    if (!(int16_t)c->r[6]) { c->r[2] = 0; return 1; }
    uint32_t prim = MEM_R32(prim_slot(col, row));
    c->r[2] = prim && (MEM_R32(prim) & 8u) ? 0 : 1;
    return 1;
}

/* 800C5134 (a tool's job, after the field it works out: base + the tool's step, a0 column and a1
 * row, the column also at sp+24; the base (the farmer's field) at 80128CC0 / CC2, the grid at CC4,
 * 1 the greenhouse's): in the wide greenhouse the step is taken across the room, so from the old
 * columns' first one a step to the left is the new columns' last (and back), and a step past the
 * back row of either part is out of the grid (not the other part's front row). */
#define TOOL_COL 0x80128CC0u
#define TOOL_ROW 0x80128CC2u
#define TOOL_GRID 0x80128CC4u
static void to_room(int col, int row, int *rx, int *ry) {
    if (row >= GH_ROWS) { *rx = col; *ry = row - GH_ROWS; }
    else { *rx = col + GH_COLS; *ry = row; }
}
void gh_tool_target(CPU *c) {
    int w = wide();
    if (!w || (int16_t)MEM_R16(TOOL_GRID) != 1) return;
    int bc = (int16_t)MEM_R16(TOOL_COL), br = (int16_t)MEM_R16(TOOL_ROW);
    if (bc < 0 || bc >= GH_COLS || br < 0 || br >= rows_now()) return;
    int dx = (int16_t)c->r[4] - bc, dy = (int16_t)c->r[5] - br;
    int rx, ry, col = -1, row = -1;
    to_room(bc, br, &rx, &ry);
    rx += dx;
    ry += dy;
    if (rx >= GH_COLS && rx < 2 * GH_COLS && ry >= 0 && ry < GH_ROWS) { col = rx - GH_COLS; row = ry; }
    else if (rx >= 0 && rx < GH_COLS && ry >= 0 && ry < (w == 2 ? WIDE_ROWS : 7)) { col = rx; row = GH_ROWS + ry; }
    c->r[4] = (uint32_t)col;
    c->r[5] = (uint32_t)row;
    c->r[2] = (uint32_t)row;
    MEM_W16(c->r[29] + 24, (uint16_t)col);
}

/* 800D812C (column, row, -> x at a2 and z at a2 + 8, a3 0 the farm): a new column's field */
int gh_bed_pos(CPU *c) {
    int y = (int16_t)c->r[5];
    if ((c->r[7] & 0xFFFFu) == 0 || y < GH_ROWS || !wide()) return 0;
    int32_t x, z;
    gh_bed_xz(y * GH_COLS + (int16_t)c->r[4], &x, &z);
    MEM_W32(c->r[6], (uint32_t)x);
    MEM_W32(c->r[6] + 8, (uint32_t)z);
    c->r[2] = (uint32_t)z;
    return 1;
}

/* the things drawn on the fields (800D9F1C: row s1, column s2; the place at sp+24 just stored,
 * its z in v0 for the delay slot of 800D9F94): a new column's place */
void gh_draw_pos(CPU *c) {
    int y = (int)c->r[17];
    if (y < GH_ROWS || !wide()) return;
    int32_t x, z;
    gh_bed_xz(y * GH_COLS + (int)c->r[18], &x, &z);
    MEM_W16(c->r[29] + 24, (uint16_t)(x + 170));    /* (the game's: x - 1250, z 850) */
    c->r[2] = (uint32_t)(z - 170);
}

/* 8011E1E8 (column, row, look) paints a field's floor polygon: its slot in the fields' table
 * (v1 = a3 + 4 (45 row + column), a3 the table's base - 13832) */
uint32_t gh_paint_slot(CPU *c, uint32_t slot) {
    int y = (int16_t)c->r[5];
    if (y < GH_ROWS || !big()) return slot;
    return prim_slot((int16_t)c->r[8], y) - 13832u;
}

static void empty_fields(uint32_t from, uint32_t to) {
    for (uint32_t a = from; a < to; a += 8) {
        MEM_W16(a, 359);
        MEM_W16(a + 2, 359);
        MEM_W8(a + 4, 0);
        MEM_W8(a + 5, 0);
        MEM_W16(a + 6, 0);
    }
}

static void empty_rows(void) {
    empty_fields(GH_EXTRA, GH_EXTRA + GH_EXTRA_N);
    empty_fields(GH_WIDE, GH_WIDE + GH_WIDE_N);
}

/* a stage of the wide greenhouse built (1 the 3rd, 2 the 4th): its fields empty */
void gh_clear_wide(int stage) {
    uint32_t row7 = GH_WIDE + 7u * GH_COLS * 8u;
    if (stage == 1) empty_fields(GH_WIDE, row7);
    else empty_fields(row7, GH_WIDE + GH_WIDE_N);
}

/* 800BE5A0 (entry): people (the sprites, 0x10 of 800BEB28's mask) walk only inside rectangles kept
 * per kind of area (20 bytes: x, z from, x, z to as words, +16 the kind); the greenhouse's (kind 6,
 * x -1900 to 1750) ended at z -1900, the old back edge: a sprite watering a field of rows 7-18
 * walked to and fro there. With the bigger greenhouse it reaches the new back edge (and with the
 * wide one the moved left wall). */
#define WALK_RECT 0x801229E0u      /* 801228DC + 13 * 20 */
#define WALK_X_OLD (-1900)
#define WALK_Z_OLD (-1900)
void gh_walk_area(void) {
    if (MEM_R16(WALK_RECT + 16) != 6 || (int32_t)MEM_R32(WALK_RECT + 8) != 1750) return;
    int32_t x = (int32_t)MEM_R32(WALK_RECT);
    if (x != WALK_X_OLD && x != WALK_X_OLD - WIDE_DX) return;
    MEM_W32(WALK_RECT, (uint32_t)(wide() ? WALK_X_OLD - WIDE_DX : WALK_X_OLD));
    MEM_W32(WALK_RECT + 4, (uint32_t)(big() ? WALK_Z_OLD - DEEPER : WALK_Z_OLD));
}

/* 800D7B24: the greenhouse's fields are emptied (broken, a new game) */
void gh_clear(void) {
    if (g_cfg.biggreenhouse) empty_rows();
}

static uint32_t call3(CPU *c, uint32_t at, uint32_t a0, uint32_t a1, uint32_t a2) {
    uint32_t regs[32], hi = c->hi, lo = c->lo;
    memcpy(regs, c->r, sizeof regs);
    c->r[29] = regs[29] - 0x80;
    c->r[4] = a0;
    c->r[5] = a1;
    c->r[6] = a2;
    call_addr(c, at);
    uint32_t v = c->r[2];
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
    return v;
}

/* rows 7-37's floor polygons (made with the model) into the fields' table: the game fills rows
 * 0-6 after the model is loaded and leaves the rest */
#define FIRST_NEW 7
static uint32_t new_floor[ALL_ROWS - FIRST_NEW][GH_COLS];
static uint32_t floor_model;

static void set_floor(void) {
    for (int y = FIRST_NEW; y < ALL_ROWS; y++)
        for (int x = 0; x < GH_COLS; x++)
            if (new_floor[y - FIRST_NEW][x]) MEM_W32(prim_slot(x, y), new_floor[y - FIRST_NEW][x]);
}

/* 8011E45C paints rows 0-6's floor polygons as the fields are (once the greenhouse is loaded);
 * at its end, rows 7-37 the same way */
void gh_floor_paint(CPU *c) {
    if (!big() || (int16_t)MEM_R16(AREA_KIND) != 6 || !floor_model || MEM_R32(0x80128818u) != floor_model) return;
    set_floor();
    int rows = rows_now();
    for (int y = FIRST_NEW; y < rows; y++)
        for (int x = 0; x < GH_COLS; x++) {
            if (!new_floor[y - FIRST_NEW][x]) continue;    /* (no polygon made: the slot is another area's) */
            uint32_t f = field(x, y);
            int look = (int)MEM_R16(f + 2) - 359;
            if (look < 0 || look > 4) look = 0;
            if (MEM_R16(f) == 54 && MEM_R8(f + 4)) look = ((MEM_R8(f + 4) - 1) << 3 | 5) + (MEM_R16(f + 6) & 15);
            call3(c, FLOOR_PAINT, (uint32_t)x, (uint32_t)y, (uint32_t)(int16_t)look);
        }
}

/* ---- the model ---- */
static int prim_words(uint32_t mode) {
    int n = mode & 8 ? 4 : 3;
    return 1 + (mode & 4 ? n : 0) + (mode & 0x10 ? n : 1) + (n + 1) / 2;
}

#define MAX_PARTS 320
#define MAX_VERTS 4096
static int16_t vx[MAX_VERTS][4];
static int nv;

static int vert(int16_t x, int16_t y, int16_t z) {
    for (int i = 0; i < nv; i++)
        if (vx[i][0] == x && vx[i][1] == y && vx[i][2] == z) return i;
    if (nv == MAX_VERTS) return -1;
    vx[nv][0] = x;
    vx[nv][1] = y;
    vx[nv][2] = z;
    vx[nv][3] = 0;
    return nv++;
}

static int cell(int v) {                /* the middle of the 1600 square v is in */
    return (v >= 0 ? v / 1600 : (v - 1599) / 1600) * 1600 + 800;
}

typedef struct { uint32_t at; int words; int nidx; int idx[4]; int zlo, zhi, xlo, xhi; } Prim;

static void read_prim(uint32_t p, uint32_t vtab, Prim *q) {
    uint32_t mode = MEM_R32(p) >> 24;
    q->at = p;
    q->words = prim_words(mode);
    q->nidx = mode & 8 ? 4 : 3;
    uint32_t iw = p + (uint32_t)(q->words - (q->nidx + 1) / 2) * 4;
    q->zlo = q->xlo = 1 << 30;
    q->zhi = q->xhi = -(1 << 30);
    for (int k = 0; k < q->nidx; k++) {
        q->idx[k] = MEM_R16(iw + (uint32_t)k * 2);
        int z = (int16_t)MEM_R16(vtab + (uint32_t)q->idx[k] * 8 + 4);
        int x = (int16_t)MEM_R16(vtab + (uint32_t)q->idx[k] * 8);
        if (z < q->zlo) q->zlo = z;
        if (z > q->zhi) q->zhi = z;
        if (x < q->xlo) q->xlo = x;
        if (x > q->xhi) q->xhi = x;
    }
}

/* a vertex's z for the left wall's k-th copy of its unit (z -1080 to -160, a pillar and a pane,
 * 920): squeezed to 800, so 6 fill the 4800 */
static int wall_z(int z, int k) {
    return WALL_CUT - WALL_STEP * k + (z - WALL_CUT) * WALL_STEP / WALL_UNIT;
}

/* the vertex numbers of a polygon at p (in place), each vertex moved dz (or, wall > 0, to the
 * wall's copy number wall) */
static int move_prim_to(uint32_t p, uint32_t vtab, int dz, int wall);

static int move_prim(uint32_t p, uint32_t vtab, int dz) {
    return move_prim_to(p, vtab, dz, 0);
}

static int move_prim_to(uint32_t p, uint32_t vtab, int dz, int wall) {
    Prim q;
    read_prim(p, vtab, &q);
    uint32_t iw = p + (uint32_t)(q.words - (q.nidx + 1) / 2) * 4;
    for (int k = 0; k < q.nidx; k++) {
        uint32_t v = vtab + (uint32_t)q.idx[k] * 8;
        int z = (int16_t)MEM_R16(v + 4);
        /* (the grass beside the wall is trapezoids from the pillars, at the wall, to the fields'
         * 400s, at x = -1888, a pillar or a pane each: that side stays on the 400s, the unit's
         * -1200 to -400 moved 800 a copy, where the grass beside the fields has its corners) */
        if (wall > 0 && (int16_t)MEM_R16(v) == WALL_X) z -= WALL_STEP * wall;
        else z = wall > 0 ? wall_z(z, wall) : z + dz;
        int n = vert((int16_t)MEM_R16(v), (int16_t)MEM_R16(v + 2), (int16_t)z);
        if (n < 0) return 0;
        MEM_W16(iw + (uint32_t)k * 2, (uint16_t)n);
    }
    return 1;
}

/* a polygon's colours: 1 (flat) or one per vertex (shaded), after the texture words */
static int colour_at(uint32_t p, int *count) {
    uint32_t mode = MEM_R32(p) >> 24;
    int n = mode & 8 ? 4 : 3;
    *count = mode & 0x10 ? n : 1;
    return 1 + (mode & 4 ? n : 0);
}

static uint32_t get_colours(uint32_t p, uint32_t c[4]) {
    int n, at = colour_at(p, &n);
    for (int i = 0; i < 4; i++) c[i] = MEM_R32(p + (uint32_t)(at + (i < n ? i : 0)) * 4);
    return (uint32_t)n;
}

static void put_colours(uint32_t p, const uint32_t c[4], uint32_t from) {
    int n, at = colour_at(p, &n);
    for (int i = 0; i < n; i++) MEM_W32(p + (uint32_t)(at + i) * 4, c[i < (int)from ? i : 0]);
}

typedef struct { uint32_t prims; int n; int16_t pt[4]; uint32_t entry; } Part;
static Part part[MAX_PARTS];
static int nparts;

/* ---- the wide greenhouse's model: made from the bigger one's (vertices in vx) ----
 * Across x: what is left of column 0 (x to -1600: the left wall, the grass at its foot, its
 * corners) moves out 2800 and the gap is filled with column 3 (x -400 to 0, the middle: no edge in
 * its colours) 6 times and column 0 once (the new far column, with the edge's colours; column 0
 * then gets column 3's). The front wall (z from 1484: the wall at 1760 and the grass at its foot,
 * trapezoids from its pillars to the fields' 400s at z 1484) is panes of 1000 and pillars of 120:
 * left of its pillar at -1080 moves out and its unit (the pillar and the pane to 40, the grass
 * from -1200 to 0 at z 1484) is put in twice, a pitch of 1400 each (4 columns at 1484, then 3:
 * the grass is slanted), the panes stretched. With the 3rd stage alone the 4th's fields (rows 7-18 of the new
 * columns) are bare ground: the same floor polygons without the field's mark. */
#define FRONT_Z 1484               /* the front: from here on */
#define FRONT_CUT (-1080)          /* its unit: the pillar at -1080 ... */
#define FRONT_UNIT_HI 40           /* ... and the pane to the next pillar */
#define FLOOR_CUT (-1600)          /* the fields and paths: what is left of column 0 */
#define MAX_COPIES 1536

typedef struct { int xlo, xhi, ylo, yhi, zlo, zhi, nidx, idx[4], px_lo, px_hi, all40; } HPrim;

static void read_host(uint32_t p, HPrim *h) {
    uint32_t mode = MEM_R32(p) >> 24;
    int words = prim_words(mode);
    h->nidx = mode & 8 ? 4 : 3;
    uint32_t iw = p + (uint32_t)(words - (h->nidx + 1) / 2) * 4;
    h->xlo = h->ylo = h->zlo = h->px_lo = 1 << 30;
    h->xhi = h->yhi = h->zhi = h->px_hi = -(1 << 30);
    h->all40 = 1;
    for (int k = 0; k < h->nidx; k++) {
        int i = MEM_R16(iw + (uint32_t)k * 2);
        h->idx[k] = i;
        int x = vx[i][0], y = vx[i][1], z = vx[i][2];
        if (x < h->xlo) h->xlo = x;
        if (x > h->xhi) h->xhi = x;
        if (y < h->ylo) h->ylo = y;
        if (y > h->yhi) h->yhi = y;
        if (z < h->zlo) h->zlo = z;
        if (z > h->zhi) h->zhi = z;
        if (z != FRONT_Z) {                 /* (the pillars' side of the front's grass) */
            if (x < h->px_lo) h->px_lo = x;
            if (x > h->px_hi) h->px_hi = x;
        }
        if (x != FRONT_UNIT_HI) h->all40 = 0;
    }
}

static int moves_out(const HPrim *h) {
    return h->zlo >= FRONT_Z ? h->xhi <= FRONT_CUT : h->xhi <= FLOOR_CUT;
}

/* the front's unit put in as copy k (0: 4 columns, next to the moved part; 1: 3, next to the unit) */
static int front_x(int x, int z, int k) {
    if (z == FRONT_Z) return k ? x - 1200 : x >= 0 ? -2400 : x - 2800;
    int pitch = 1400, base = FRONT_CUT - (k ? 1400 : 2800);
    return x <= FRONT_CUT + 120 ? base + (x - FRONT_CUT) : base + 120 + (x - FRONT_CUT - 120) * (pitch - 120) / 1000;
}

enum { C_DX, C_FRONT, C_LAWN, C_EDGE };
/* the 3rd stage alone: the new columns only beside the first greenhouse (to z -1600; the 4th
 * stage's fields would be behind it). The left wall moves out from its pillar at -1880 on (the
 * pillar copied out, kept for the old wall's end), and the new columns end in a copy of the far
 * end's edge (the grass and its border, z -6800 to -6400), 4800 nearer: z -2000 to -1600 */
#define L_FLOOR (-1600)
#define L_PILLAR_LO (-1880)
#define L_PILLAR_HI (-1776)
#define EDGE_FROM (-6400)
#define EDGE_DZ 4800
typedef struct { uint32_t src, entry; int kind, arg, key; int16_t pt[4]; } Copy;
static Copy copies[MAX_COPIES];
static int ncopies;


static void transformed(const HPrim *h, int kind, int arg, int *cx, int *cz) {
    int xlo = 1 << 30, xhi = -(1 << 30), zlo = 1 << 30, zhi = -(1 << 30);
    for (int k = 0; k < h->nidx; k++) {
        int x = vx[h->idx[k]][0], z = vx[h->idx[k]][2];
        x = kind == C_FRONT ? front_x(x, z, arg) : x + arg;
        if (kind == C_EDGE) z += EDGE_DZ;
        if (x < xlo) xlo = x;
        if (x > xhi) xhi = x;
        if (z < zlo) zlo = z;
        if (z > zhi) zhi = z;
    }
    *cx = (xlo + xhi) / 2;
    *cz = (zlo + zhi) / 2;
}

static void add_copy(uint32_t src, const HPrim *h, const Part *from, int kind, int arg) {
    if (ncopies == MAX_COPIES) return;
    int cx, cz;
    transformed(h, kind, arg, &cx, &cz);
    Copy *k = &copies[ncopies++];
    k->src = src;
    k->entry = from->entry;
    k->kind = kind;
    k->arg = arg;
    k->pt[0] = (int16_t)cell(cx);
    k->pt[1] = (int16_t)(h->ylo < -100 ? -800 : 800);
    k->pt[2] = (int16_t)cell(cz);
    k->pt[3] = from->pt[3];
    k->key = (k->pt[0] + 8000) / 1600 * 64 + (k->pt[2] + 16000) / 1600 * 2 + (k->pt[1] < 0);
}

static int emit_copy(const Copy *k, uint32_t *pw) {
    uint32_t src = k->src;
    uint32_t mode = MEM_R32(src) >> 24;
    int words = prim_words(mode), n = mode & 8 ? 4 : 3;
    for (int w = 0; w < words; w++) MEM_W32(*pw + (uint32_t)w * 4, MEM_R32(src + (uint32_t)w * 4));
    uint32_t iw = *pw + (uint32_t)(words - (n + 1) / 2) * 4;
    for (int v = 0; v < n; v++) {
        int o = MEM_R16(iw + (uint32_t)v * 2);
        int x = vx[o][0], y = vx[o][1], z = vx[o][2];
        x = k->kind == C_FRONT ? front_x(x, z, k->arg) : x + k->arg;
        if (k->kind == C_EDGE) z += EDGE_DZ;
        int i = vert((int16_t)x, (int16_t)y, (int16_t)z);
        if (i < 0) return 0;
        MEM_W16(iw + (uint32_t)v * 2, (uint16_t)i);
    }
    if (k->kind == C_LAWN) MEM_W32(*pw, MEM_R32(*pw) & ~0xFFu);   /* not a field (yet) */
    *pw += (uint32_t)words * 4;
    return 1;
}

static uint32_t get_colours(uint32_t p, uint32_t c[4]);
static void put_colours(uint32_t p, const uint32_t c[4], uint32_t from);

static int widen(uint32_t *pwp, int stage) {
    /* what is put in, from where it is now */
    ncopies = 0;
    int crossing = 0;
    for (int i = 0; i < nparts; i++) {
        uint32_t p = part[i].prims;
        for (int k = 0; k < part[i].n; k++) {
            HPrim h;
            read_host(p, &h);
            int field = (MEM_R32(p) & 0xFF) == 8, words = prim_words(MEM_R32(p) >> 24);
            if (h.zlo < FRONT_Z) {
                int behind = stage == 1 && h.zhi <= L_FLOOR, edge = stage == 1 && h.zhi <= EDGE_FROM;
                (void)field;
                if (h.xlo < FLOOR_CUT && h.xhi > FLOOR_CUT) crossing++;
                if (h.xlo >= -400 && h.xhi <= 0 && !(h.xlo == h.xhi && (h.xlo == -400 || h.xlo == 0))) {
                    if (!behind)
                        for (int j = 1; j < GH_COLS; j++) add_copy(p, &h, &part[i], C_DX, -1200 - 400 * j);
                    else if (edge)
                        for (int j = 1; j < GH_COLS; j++) add_copy(p, &h, &part[i], C_EDGE, -1200 - 400 * j);
                }
                if (h.xlo >= FLOOR_CUT && h.xhi <= -1200 && !(h.xlo == h.xhi && h.xlo == -1200)) {
                    if (!behind) add_copy(p, &h, &part[i], C_DX, -WIDE_DX);
                    else if (edge) add_copy(p, &h, &part[i], C_EDGE, -WIDE_DX);
                }
                if (stage == 1 && moves_out(&h)) {
                    if (edge) add_copy(p, &h, &part[i], C_EDGE, -WIDE_DX);
                    else if (h.zlo >= L_PILLAR_LO && h.zhi <= L_PILLAR_HI) add_copy(p, &h, &part[i], C_DX, -WIDE_DX);
                }
            } else if (!moves_out(&h) && h.px_lo >= FRONT_CUT && h.px_hi <= FRONT_UNIT_HI && !h.all40) {
                add_copy(p, &h, &part[i], C_FRONT, 0);
                add_copy(p, &h, &part[i], C_FRONT, 1);
            }
            p += (uint32_t)words * 4;
        }
    }
    /* what moves out (in place; a part split where its polygons move or not) */
    int nold = nparts;
    static Part old[MAX_PARTS];
    memcpy(old, part, sizeof(Part) * (size_t)nold);
    nparts = 0;
    int moved = 0;
    for (int i = 0; i < nold; i++) {
        uint32_t p = old[i].prims, run = p;
        int run_n = 0, run_out = -1;
        for (int k = 0; k <= old[i].n; k++) {
            int out = -2, words = 0;
            HPrim h;
            if (k < old[i].n) {
                read_host(p, &h);
                out = moves_out(&h) && (stage != 1 || h.zlo >= FRONT_Z || h.zlo >= L_PILLAR_HI);
                words = prim_words(MEM_R32(p) >> 24);
            }
            if (run_n && out != run_out) {      /* the run ends */
                if (nparts == MAX_PARTS) return 0;
                part[nparts] = old[i];
                part[nparts].prims = run;
                part[nparts].n = run_n;
                if (run_out) part[nparts].pt[0] = (int16_t)(old[i].pt[0] - WIDE_DX);
                nparts++;
                run = p;
                run_n = 0;
            }
            if (k == old[i].n) break;
            if (out) {
                uint32_t iw = p + (uint32_t)(words - (h.nidx + 1) / 2) * 4;
                for (int v = 0; v < h.nidx; v++) {
                    int o = h.idx[v];
                    int n = vert((int16_t)(vx[o][0] - WIDE_DX), vx[o][1], vx[o][2]);
                    if (n < 0) return 0;
                    MEM_W16(iw + (uint32_t)v * 2, (uint16_t)n);
                }
                moved++;
            }
            if (!run_n) { run = p; run_out = out; }
            run_n++;
            p += (uint32_t)words * 4;
        }
    }
    /* the 3rd stage alone: the old wall's foot beside the new columns' edge (the grass from
     * -1888 and its last pillar's trapezoid, z -2000 to -1600) is left out (all its corners one):
     * the edge's copies take its place, their corners on the fields' */
    if (stage == 1)
        for (int i = 0; i < nparts; i++) {
            uint32_t p = part[i].prims;
            for (int k = 0; k < part[i].n; k++) {
                HPrim h;
                read_host(p, &h);
                int words = prim_words(MEM_R32(p) >> 24);
                uint32_t iw = p + (uint32_t)(words - (h.nidx + 1) / 2) * 4;
                int foot = h.ylo == 0 && h.yhi == 0 && h.zlo >= L_FLOOR - 400 && h.zhi <= L_FLOOR
                           && h.xhi <= FLOOR_CUT && h.xlo >= WALL_X - 300;
                /* and the old wall behind (it stood between the camera and the new columns): only
                 * the green at its foot stays until the 4th stage puts the wall out there */
                int wall = h.ylo < -10 && h.zlo < FRONT_Z && h.xhi <= FLOOR_CUT && h.xlo > WALL_X - 600
                           && h.zhi <= L_PILLAR_HI;
                if (foot || wall)
                    for (int v = 1; v < h.nidx; v++) MEM_W16(iw + (uint32_t)v * 2, (uint16_t)h.idx[0]);
                p += (uint32_t)words * 4;
            }
        }
    /* the copies, a part per square of 1600 (and above / on the floor); in a part the renderer
     * (8001C37C) takes the polygons kind after kind (21, 31, 25, 35, 29, 39, 2D, 3D: the mode
     * without its 02 bit) and stops at one out of that order */
    uint32_t pw = *pwp;
    static uint8_t done[MAX_COPIES];
    memset(done, 0, sizeof done);
    int parts_new = 0;
    static const uint8_t kinds[] = { 0x21, 0x31, 0x25, 0x35, 0x29, 0x39, 0x2D, 0x3D };
    for (int a = 0; a < ncopies; a++) {
        if (done[a]) continue;
        if (nparts == MAX_PARTS) return 0;
        uint32_t first = pw;
        int count = 0;
        for (int kd = 0; kd < (int)sizeof kinds; kd++)
            for (int b = a; b < ncopies; b++) {
                if (done[b] || copies[b].key != copies[a].key) continue;
                uint32_t w0 = MEM_R32(copies[b].src);
                if (((w0 >> 24) & 0xFDu) != kinds[kd]) continue;
                if (!emit_copy(&copies[b], &pw)) return 0;
                done[b] = 1;
                count++;
            }
        for (int b = a; b < ncopies; b++)          /* (none other seen) */
            if (!done[b] && copies[b].key == copies[a].key) done[b] = 1;
        part[nparts].prims = first;
        part[nparts].n = count;
        memcpy(part[nparts].pt, copies[a].pt, sizeof part[nparts].pt);
        part[nparts].entry = copies[a].entry;
        nparts++;
        parts_new++;
    }
    *pwp = pw;
    /* column 0: column 3's colours (its edge's went with the copy to the far column) */
    int recoloured = 0;
    for (int i = 0; i < nparts; i++) {
        uint32_t p = part[i].prims;
        for (int k = 0; k < part[i].n; k++) {
            HPrim h;
            read_host(p, &h);
            int words = prim_words(MEM_R32(p) >> 24);
            if (h.zlo < FRONT_Z && h.xlo >= FLOOR_CUT && h.xhi <= -1200 && h.xlo < h.xhi) {
                for (int i3 = 0; i3 < nparts; i3++) {
                    uint32_t p3 = part[i3].prims, found = 0;
                    for (int k3 = 0; k3 < part[i3].n; k3++) {
                        HPrim g;
                        read_host(p3, &g);
                        if (g.xlo == h.xlo + 1200 && g.xhi == h.xhi + 1200 && g.zlo == h.zlo && g.zhi == h.zhi &&
                            g.ylo == h.ylo && g.yhi == h.yhi && g.nidx == h.nidx &&
                            (MEM_R32(p3) & 0xFF) == (MEM_R32(p) & 0xFF)) {
                            uint32_t c3[4], n3 = get_colours(p3, c3);
                            put_colours(p, c3, n3);
                            recoloured++;
                            found = 1;
                            break;
                        }
                        p3 += (uint32_t)prim_words(MEM_R32(p3) >> 24) * 4;
                    }
                    if (found) break;
                }
            }
            p += (uint32_t)words * 4;
        }
    }
    LOGI("greenhouse: wide (stage %d): %d moved out, %d put in (%d parts), %d recoloured, %d crossing",
         stage + 2, moved, ncopies, parts_new, recoloured, crossing);
    return 1;
}

/* the grass at the left wall's foot (x -1888 to -1600, moved out with the wide one): its piece at
 * z -1600 to -1200 (the old back corner's) is darker than the rest: the next one's colours */
static void wall_foot_colours(uint32_t vt, int dx) {
    uint32_t odd = 0, next = 0;
    for (int i = 0; i < nparts; i++) {
        uint32_t p = part[i].prims;
        for (int k = 0; k < part[i].n; k++) {
            Prim a;
            read_prim(p, vt, &a);
            int flat = 1;
            for (int v = 0; v < a.nidx; v++) if (vx[a.idx[v]][1] != 0) flat = 0;
            if (flat && a.xlo == WALL_X + dx && a.xhi == -1600 + dx) {
                if (a.zlo == -1600 && a.zhi == -1200) odd = p;
                if (a.zlo == -1200 && a.zhi == -800) next = p;
            }
            p += (uint32_t)a.words * 4;
        }
    }
    if (odd && next && (MEM_R32(odd) >> 24) == (MEM_R32(next) >> 24)) {
        uint32_t cc[4], n = get_colours(next, cc);
        put_colours(odd, cc, n);
    }
}

void gh_model(CPU *c) {
    uint32_t map = MEM_R32(MAP_NOW);
    if (map < 124 || map > 127) return;
    MEM_W16(GRID_SIZES + 6, (uint16_t)rows_now());   /* the wide one's columns are rows 19+ */
    if (!big()) return;
    uint32_t m = MEM_R32(AREA_MODEL);
    if (MEM_R32(m + 8) != 24) return;
    uint32_t base = m + 12, n = 24;
    uint32_t vtab = base + MEM_R32(base), vcount = MEM_R32(base + 4);
    uint32_t points = base + n * 28;
    if (vcount > MAX_VERTS) return;
    /* the new model: past what the area's data uses */
    uint32_t pack = MEM_R32(PACK_AT), used = MEM_R32(PACK_USED);
    uint32_t out = (pack + used + 3) & ~3u, start = out;

    nv = 0;
    for (uint32_t i = 0; i < vcount; i++) {
        uint32_t v = vtab + i * 8;
        vx[nv][0] = (int16_t)MEM_R16(v);
        vx[nv][1] = (int16_t)MEM_R16(v + 2);
        vx[nv][2] = (int16_t)MEM_R16(v + 4);
        vx[nv][3] = (int16_t)MEM_R16(v + 6);
        nv++;
    }
    nparts = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = base + i * 28;
        part[nparts].prims = base + MEM_R32(o + 16);
        part[nparts].n = (int)MEM_R32(o + 20);
        part[nparts].entry = o;
        for (int k = 0; k < 4; k++) part[nparts].pt[k] = (int16_t)MEM_R16(points + 4 + i * 8 + (uint32_t)k * 2);
        nparts++;
    }
    /* by zone (x): what is past its cut moves back (in place; an old part is split into runs of
     * moved or not), and the gap is filled with new parts: the fields and paths with row 4's strip
     * (12 x 400), the door's side the same from its cut, the left wall with its unit (6 x 800) */
    int nold = nparts;
    Part old[24];
    memcpy(old, part, sizeof old);
    nparts = 0;
    uint32_t pw = out;
    for (int i = 0; i < nold; i++) {
        uint32_t p = old[i].prims;
        Prim q[64];
        int zone[64], back[64];
        int np = old[i].n < 64 ? old[i].n : 64;
        for (int k = 0; k < np; k++) {
            read_prim(p, vtab, &q[k]);
            p += (uint32_t)q[k].words * 4;
            zone[k] = q[k].xhi <= WALL_X ? 1 : q[k].xlo >= DOOR_X ? 2 : 0;
            int cut = zone[k] == 1 ? WALL_CUT : zone[k] == 2 ? DOOR_CUT : CUT;
            /* (the wall's pillar face standing at its cut stays: it is its unit's, repeated) */
            back[k] = zone[k] == 1 ? q[k].zhi < cut || (q[k].zhi == cut && q[k].zlo < cut) : q[k].zhi <= cut;
        }
        for (int k = 0; k < np;) {      /* runs of the same: moved or not */
            int e = k;
            while (e < np && back[e] == back[k]) e++;
            if (nparts == MAX_PARTS) return;
            part[nparts] = old[i];
            part[nparts].prims = q[k].at;
            part[nparts].n = e - k;
            if (back[k]) {
                for (int j = k; j < e; j++)
                    if (!move_prim_to(q[j].at, vtab, -DEEPER, zone[j] == 1 ? -1 : 0)) return;
                part[nparts].pt[2] = (int16_t)(old[i].pt[2] - DEEPER);
            }
            nparts++;
            k = e;
        }
        for (int rep = 0; rep < 2; rep++) {
            int times = rep ? DEEPER / WALL_STEP : DEEPER / 400;
            for (int t = 1; t <= times; t++) {
                uint32_t first = pw;
                int count = 0, xlo = 1 << 30, xhi = -(1 << 30), ylo = 1 << 30, zsum = 0;
                for (int k = 0; k < np; k++) {
                    int take, off = 0;
                    if (rep) {          /* the wall's unit (not the next pillar's face at -160; the
                                         * grass under the pillar is a piece from -1200 to -800) */
                        take = zone[k] == 1 && q[k].zlo >= WALL_CUT - 120 && q[k].zhi <= -160 &&
                               !(q[k].zlo == q[k].zhi && q[k].zlo == -160);
                    } else {            /* row 4's strip (not a face standing on its edge, like the
                                         * door step's end at -400) */
                        take = zone[k] != 1 && q[k].zlo >= SRC_LO && q[k].zhi <= SRC_HI &&
                               !(q[k].zlo == q[k].zhi && (q[k].zlo == SRC_LO || q[k].zlo == SRC_HI));
                        off = -(SRC_GAP + 400 * t) - (zone[k] == 2 ? CUT - DOOR_CUT : 0);
                    }
                    if (!take) continue;
                    for (int w = 0; w < q[k].words; w++) MEM_W32(pw + (uint32_t)w * 4, MEM_R32(q[k].at + (uint32_t)w * 4));
                    if (!move_prim_to(pw, vtab, off, rep ? t : 0)) return;
                    if (q[k].xlo < xlo) xlo = q[k].xlo;
                    if (q[k].xhi > xhi) xhi = q[k].xhi;
                    for (int v = 0; v < q[k].nidx; v++)
                        if (vx[q[k].idx[v]][1] < ylo) ylo = vx[q[k].idx[v]][1];
                    zsum += rep ? wall_z((q[k].zlo + q[k].zhi) / 2, t) : (q[k].zlo + q[k].zhi) / 2 + off;
                    pw += (uint32_t)q[k].words * 4;
                    count++;
                }
                if (!count) continue;
                if (nparts == MAX_PARTS) return;
                part[nparts].prims = first;
                part[nparts].n = count;
                part[nparts].pt[0] = (int16_t)cell((xlo + xhi) / 2);
                part[nparts].pt[1] = (int16_t)(ylo < -100 ? -800 : 800);
                part[nparts].pt[2] = (int16_t)cell(zsum / count);
                part[nparts].pt[3] = old[i].pt[3];
                part[nparts].entry = old[i].entry;
                nparts++;
            }
        }
    }
    int w = wide();
    if (w && !widen(&pw, w)) return;
    /* the header */
    uint32_t hdr = pw, nb = hdr + 12;
    MEM_W32(hdr, MEM_R32(m));
    MEM_W32(hdr + 4, MEM_R32(m + 4));
    MEM_W32(hdr + 8, (uint32_t)nparts);
    uint32_t pts = nb + (uint32_t)nparts * 28;
    uint32_t vt = pts + 4 + (uint32_t)nparts * 8;
    vt = (vt + 7) & ~7u;
    for (int i = 0; i < nparts; i++) {
        uint32_t o = nb + (uint32_t)i * 28, old = part[i].entry;
        MEM_W32(o, vt - nb);
        MEM_W32(o + 4, (uint32_t)nv);
        MEM_W32(o + 8, MEM_R32(old + 8));
        MEM_W32(o + 12, MEM_R32(old + 12));
        MEM_W32(o + 16, part[i].prims - nb);
        MEM_W32(o + 20, (uint32_t)part[i].n);
        MEM_W32(o + 24, MEM_R32(old + 24));
    }
    MEM_W32(pts, MEM_R32(points));
    for (int i = 0; i < nparts; i++)
        for (int k = 0; k < 4; k++) MEM_W16(pts + 4 + (uint32_t)i * 8 + (uint32_t)k * 2, (uint16_t)part[i].pt[k]);
    for (int i = 0; i < nv; i++)
        for (int k = 0; k < 4; k++) MEM_W16(vt + (uint32_t)i * 8 + (uint32_t)k * 2, (uint16_t)vx[i][k]);
    uint32_t end = vt + (uint32_t)nv * 8;
    MEM_W32(PACK_USED, end - pack);
    call3(c, MODEL_INIT, AREA_MODEL, hdr, 0);
    /* every field's floor polygon (a field's mark in their low byte), from where it lies now (x from
     * -1600, or -4400 wide, z down from 1200, 400 a field): rows 7-37 into the fields' table; the
     * edge's darker colours of rows 5 and 6 go to rows 17 and 18, and rows 5 and 6 get row 4's */
    static uint32_t floor_at[GH_ROWS][2 * GH_COLS];
    memset(floor_at, 0, sizeof floor_at);
    memset(new_floor, 0, sizeof new_floor);
    int floors = 0;
    for (int i = 0; i < nparts; i++) {
        uint32_t p = part[i].prims;
        for (int k = 0; k < part[i].n; k++) {
            Prim a;
            read_prim(p, vt, &a);
            int mark = (MEM_R32(p) & 0xFF) == 8;
            if (mark || w == 1) {
                int xlo = 1 << 30, xhi = -(1 << 30), zlo = 1 << 30, zhi = -(1 << 30), flat = 1;
                for (int v = 0; v < a.nidx; v++) {
                    if (vx[a.idx[v]][0] < xlo) xlo = vx[a.idx[v]][0];
                    if (vx[a.idx[v]][0] > xhi) xhi = vx[a.idx[v]][0];
                    if (vx[a.idx[v]][2] < zlo) zlo = vx[a.idx[v]][2];
                    if (vx[a.idx[v]][2] > zhi) zhi = vx[a.idx[v]][2];
                    if (vx[a.idx[v]][1] != 0) flat = 0;
                }
                int wc = xlo >= -4400 ? (xlo + 4400) / 400 : -1, y = (1200 - zhi) / 400;
                /* (with the 3rd stage alone the 4th's fields are bare ground: their colours too) */
                int lawn = !mark && flat && wc >= 0 && wc < GH_COLS && xhi - xlo == 400 && zhi - zlo == 400
                           && (xlo + 4400) % 400 == 0 && (1200 - zhi) % 400 == 0 && y >= 7;
                if ((mark || lawn) && wc >= 0 && wc < 2 * GH_COLS && y >= 0 && y < GH_ROWS && (w || wc >= GH_COLS)) {
                    floor_at[y][wc] = p;
                    int lx = wc >= GH_COLS ? wc - GH_COLS : wc, ly = wc >= GH_COLS ? y : GH_ROWS + y;
                    if (mark && ly >= FIRST_NEW) {
                        new_floor[ly - FIRST_NEW][lx] = p;
                        floors++;
                    }
                }
            }
            p += (uint32_t)a.words * 4;
        }
    }
    for (int x = 0; x < 2 * GH_COLS; x++) {
        uint32_t c5[4], c6[4], m5, m6;
        if (!floor_at[4][x] || !floor_at[5][x] || !floor_at[6][x]) continue;
        m5 = get_colours(floor_at[5][x], c5);
        m6 = get_colours(floor_at[6][x], c6);
        uint32_t c4[4], m4 = get_colours(floor_at[4][x], c4);
        put_colours(floor_at[5][x], c4, m4);
        put_colours(floor_at[6][x], c4, m4);
        if (floor_at[17][x]) put_colours(floor_at[17][x], c5, m5);   /* (the 3rd stage alone: none */
        if (floor_at[18][x]) put_colours(floor_at[18][x], c6, m6);   /*  in the new columns) */
    }
    wall_foot_colours(vt, w ? -WIDE_DX : 0);
    floor_model = hdr;
    set_floor();
    LOGI("greenhouse: %d parts, %d vertices, %d fields of rows 7-37, %u bytes at %08X", nparts, nv, floors, end - start, start);
}

/* the card's file (the 32 KB buffer at 80137830): rows 7-18 past the game's own data, with a mark.
 * The check sum (80135AE0, after the serialization) puts a byte at +127 of each block of 128 from
 * +640 (the xor of the block's other 127): the rows go round those bytes ("GH92"). The first
 * version ("GH91") wrote the rows straight on: 5 bytes of theirs (+0x737F, +0x73FF, +0x747F,
 * +0x74FF, +0x757F, each the high byte of a field's second halfword) were the block's check sum
 * once saved; read back, each is taken from the field beside it in the row. */
#define CARD_FILE 0x80137830u
#define CARD_ROWS (CARD_FILE + 0x7300u)
#define ROWS_MARK 0x32394847u      /* "GH92" */
#define OLD_MARK 0x31394847u       /* "GH91" */
#define SUM_BYTE(o) (((o) & 0x7Fu) == 0x7Fu)   /* the block check sum's byte (blocks from +640) */
#define CARD_WIDE (CARD_FILE + 0x7680u)        /* the wide greenhouse's rows 19-37 (after buildorder.c's) */
#define WIDE_MARK 0x31305747u      /* "GW01" */

/* (only with the option: without it the card's file and the RAM are the game's own; a field of
 * zeros, RAM never set, is an empty one) */
static void fix_empty_in(uint32_t from, uint32_t to) {
    for (uint32_t a = from; a < to; a += 8)
        if (!MEM_R32(a) && !MEM_R32(a + 4)) {
            MEM_W16(a, 359);
            MEM_W16(a + 2, 359);
        }
}

static void fix_empty(void) {
    fix_empty_in(GH_EXTRA, GH_EXTRA + GH_EXTRA_N);
    fix_empty_in(GH_WIDE, GH_WIDE + GH_WIDE_N);
}

/* n bytes from ram to the card's file at o (round the check sum's bytes), or back */
static void card_copy(uint32_t o, uint32_t ram, uint32_t n, int save) {
    for (uint32_t i = 0; i < n; i++, o++) {
        if (SUM_BYTE(o)) o++;
        if (save) MEM_W8(CARD_FILE + o, MEM_R8(ram + i));
        else MEM_W8(ram + i, MEM_R8(CARD_FILE + o));
    }
}

void gh_card_save(void) {
    if (!g_cfg.biggreenhouse) return;
    fix_empty();
    MEM_W32(CARD_ROWS, ROWS_MARK);
    card_copy(0x7304u, GH_EXTRA, GH_EXTRA_N, 1);
    MEM_W32(CARD_WIDE, WIDE_MARK);
    card_copy(0x7684u, GH_WIDE, GH_WIDE_N, 1);
}

void gh_card_load(void) {
    if (!g_cfg.biggreenhouse) return;
    uint32_t mark = MEM_R32(CARD_ROWS);
    if (MEM_R32(CARD_WIDE) == WIDE_MARK) card_copy(0x7684u, GH_WIDE, GH_WIDE_N, 0);
    else empty_fields(GH_WIDE, GH_WIDE + GH_WIDE_N);
    if (mark == ROWS_MARK) {
        card_copy(0x7304u, GH_EXTRA, GH_EXTRA_N, 0);
    } else if (mark == OLD_MARK) {
        for (uint32_t i = 0; i < GH_EXTRA_N; i++) MEM_W8(GH_EXTRA + i, MEM_R8(CARD_ROWS + 4 + i));
        for (uint32_t o = 0x7304u; o < 0x7304u + GH_EXTRA_N; o++) {
            if (!SUM_BYTE(o)) continue;
            uint32_t i = o - 0x7304u, field = i / 8, col = field % GH_COLS;
            uint32_t beside = col ? i - 8 : i + 8;           /* the same byte of the field beside */
            MEM_W8(GH_EXTRA + i, MEM_R8(GH_EXTRA + beside));
        }
        LOGI("greenhouse: rows 7-18 read from a card of the first version (5 bytes from the fields beside)");
    } else {
        empty_rows();
        return;
    }
    fix_empty();
}

