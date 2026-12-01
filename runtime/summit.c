/* Widescreen at the summit of Mother's Hill (maps 60-63, one a season, the same model): the sky
 * behind it is a flat wall in the area's model, made just long enough for the 4:3 view. The wider
 * view looks past its two ends, and the screen's top corners stayed black there (the see-through
 * clouds in front of it, nothing behind).
 *
 * The wall: parts 85-101 of the model (sky only), 8 rows of 32 quads, its columns 376 apart along
 * x + z (from -12948 to -932; y 948 to 2788), its texture repeating every 4 columns (u 0 at the
 * left end, 126 at the right one) and its colours changing by row only. So it goes on seamless
 * when its last 4 columns at an end are drawn again moved out along it by whole periods. A period
 * is 748 or 752 in x and in z, by row (the vertices are rounded: the columns are 372 or 376
 * apart); the copies move 748 a period, so they overlap the wall and each other by up to 8 along
 * x + z, where the texture is the same, instead of leaving a gap of up to 4 (with Vulkan's SSAA,
 * a darker line of sky at each joint). The quads of those columns (in parts 93, 94, 95, 85 and 86 on the right; 101, 100,
 * 92 and 91 on the left, a run or two of each part's polygons) are drawn moved out 1, 2, ...
 * periods, each copy once the renderer's own test (8001C1C0, the view's planes, widened for
 * widescreen) finds the middle of its quads in sight, until no copy at that distance is.
 *
 * At the end of the model renderer's loop over the parts (8001C0D4; the last pass's delay slot,
 * 8001C18C), with the GTE's matrix the parts were drawn with: a copy is the part drawn (8001C37C)
 * with the GTE's translation moved and the part's polygons narrowed to the run (its entry put
 * back after). The model and its parts' points stay as they are, so it works the same from a save
 * state made before, and without widescreen nothing changes. The renderer's count of the
 * polygons drawn (628(gp), what it returns) stays the game's own. */
#include "psx.h"
#include "psx_recomp.h"
#include "gte.h"
#include <string.h>

#define AREA_MODEL 0x80128818u      /* the area model's object: +0 the model, +4 its parts' points */
#define MAP_NOW 0x800A046Cu         /* the map loaded (word): the summit is 60 + the season */
#define SUMMIT 60u
#define PART_SEEN 0x8001C1C0u       /* (point): a part there is in sight */
#define PART_DRAW 0x8001C37Cu       /* (the model's parts, a part's entry): its polygons into the frame */
#define DRAWN 628u                  /* gp + : the polygons the renderer drew */
#define PARTS 102
#define WALL_LEFT (-12948)          /* x + z of the wall's ends */
#define WALL_RIGHT (-932)
#define COLUMN 376                  /* along x + z */
#define PERIOD 748                  /* 4 columns, along x and along z (748 or 752: the shorter) */
#define MAX_PERIODS 8               /* the wall's length again, each way */
#define MAX_RUNS 4

static const struct { int part, dir; int16_t x, y, z; } ends[] = {     /* and the parts' points */
    { 93, 1, -12000, 800, 12000 }, { 94, 1, -12000, 800, 10400 }, { 95, 1, -13600, 800, 10400 },
    { 85, 1, -12000, 2400, 10400 }, { 86, 1, -13600, 2400, 10400 },
    { 101, -1, -18400, 800, 5600 }, { 100, -1, -16800, 800, 5600 },
    { 92, -1, -18400, 2400, 5600 }, { 91, -1, -16800, 2400, 5600 },
};
#define ENDS (int)(sizeof ends / sizeof *ends)

typedef struct { uint32_t off, n; } Run;          /* polygons of a part: offset (as its entry's), count */
typedef struct { Run run[MAX_RUNS]; int runs; int16_t mid[3]; } EndPiece;

static int prim_words(uint32_t mode) {
    int n = mode & 8 ? 4 : 3;
    return 1 + (mode & 4 ? n : 0) + (mode & 0x10 ? n : 1) + (n + 1) / 2;
}

/* the polygons of the part at entry e within the last 4 columns at end dir, and their middle */
static int end_piece(uint32_t base, uint32_t e, int dir, EndPiece *p) {
    uint32_t vt = base + MEM_R32(e), off = MEM_R32(e + 16), n = MEM_R32(e + 20), a = base + off;
    int64_t sum[3] = { 0, 0, 0 };
    int nv = 0, in_run = 0;
    p->runs = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t mode = MEM_R32(a) >> 24;
        int words = prim_words(mode), nidx = mode & 8 ? 4 : 3, smin = 1 << 30, smax = -(1 << 30);
        uint32_t iw = a + (uint32_t)(words - (nidx + 1) / 2) * 4;
        int16_t v[4][3];
        for (int i = 0; i < nidx; i++) {
            uint32_t at = vt + MEM_R16(iw + (uint32_t)i * 2) * 8u;
            for (int j = 0; j < 3; j++) v[i][j] = (int16_t)MEM_R16(at + (uint32_t)j * 2);
            int s = v[i][0] + v[i][2];
            smin = s < smin ? s : smin;
            smax = s > smax ? s : smax;
        }
        int take = dir > 0 ? smin >= WALL_RIGHT - 4 * COLUMN - COLUMN / 2 : smax <= WALL_LEFT + 4 * COLUMN + COLUMN / 2;
        if (take) {
            if (!in_run) {
                if (p->runs == MAX_RUNS) return 0;
                p->run[p->runs].off = a - base;
                p->run[p->runs++].n = 0;
            }
            p->run[p->runs - 1].n++;
            for (int i = 0; i < nidx; i++)
                for (int j = 0; j < 3; j++) sum[j] += v[i][j];
            nv += nidx;
        }
        in_run = take;
        a += (uint32_t)words * 4;
    }
    for (int j = 0; j < 3 && nv; j++) p->mid[j] = (int16_t)(sum[j] / nv);
    return p->runs > 0;
}

static uint32_t call2(CPU *c, uint32_t sp, uint32_t at, uint32_t a0, uint32_t a1) {
    c->r[29] = sp - 0x80;
    c->r[4] = a0;
    c->r[5] = a1;
    call_addr(c, at);
    return c->r[2];
}

/* the hook: s3 the model being drawn */
void summit_sky(CPU *c) {
    uint32_t m = c->r[19];
    if (!g_cfg.ws_w || m != MEM_R32(AREA_MODEL) || MEM_R32(MAP_NOW) - SUMMIT > 3u || MEM_R32(m + 8) != PARTS)
        return;
    uint32_t pts = MEM_R32(AREA_MODEL + 4) + 4, base = m + 12;
    EndPiece piece[ENDS];
    for (int i = 0; i < ENDS; i++) {
        uint32_t p = pts + (uint32_t)ends[i].part * 8;
        if ((int16_t)MEM_R16(p) != ends[i].x || (int16_t)MEM_R16(p + 2) != ends[i].y ||
            (int16_t)MEM_R16(p + 4) != ends[i].z)
            return;                     /* not the summit's model as the disc has it */
        if (!end_piece(base, base + (uint32_t)ends[i].part * 28, ends[i].dir, &piece[i]))
            return;
    }
    uint32_t regs[32], hi = c->hi, lo = c->lo;
    memcpy(regs, c->r, sizeof regs);
    const uint32_t sp = regs[29], pt = sp - 0x10, drawn = regs[28] + DRAWN;
    const uint16_t count = MEM_R16(drawn);
    int16_t rt[9];
    for (int k = 0; k < 4; k++) {
        uint32_t w = gte_read_ctrl(k);
        rt[2 * k] = (int16_t)w;
        rt[2 * k + 1] = (int16_t)(w >> 16);
    }
    rt[8] = (int16_t)gte_read_ctrl(4);
    const uint32_t tr[3] = { gte_read_ctrl(5), gte_read_ctrl(6), gte_read_ctrl(7) };
    for (int n = 1; n <= MAX_PERIODS; n++) {
        int seen = 0;
        for (int i = 0; i < ENDS; i++) {
            const EndPiece *p = &piece[i];
            const int d = ends[i].dir * n * PERIOD;     /* moved (d, 0, d) */
            MEM_W16(pt, (uint16_t)(p->mid[0] + d));
            MEM_W16(pt + 2, (uint16_t)p->mid[1]);
            MEM_W16(pt + 4, (uint16_t)(p->mid[2] + d));
            MEM_W16(pt + 6, 0);
            if (!call2(c, sp, PART_SEEN, pt, 0))
                continue;
            seen = 1;
            for (int r = 0; r < 3; r++)
                gte_write_ctrl(5 + r, tr[r] + (uint32_t)(((int64_t)(rt[3 * r] + rt[3 * r + 2]) * d + 2048) >> 12));
            uint32_t e = base + (uint32_t)ends[i].part * 28, off = MEM_R32(e + 16), cnt = MEM_R32(e + 20);
            for (int k = 0; k < p->runs; k++) {
                MEM_W32(e + 16, p->run[k].off);
                MEM_W32(e + 20, p->run[k].n);
                call2(c, sp, PART_DRAW, base, e);
            }
            MEM_W32(e + 16, off);
            MEM_W32(e + 20, cnt);
            for (int r = 0; r < 3; r++)
                gte_write_ctrl(5 + r, tr[r]);
        }
        if (!seen)
            break;                      /* (further out is further out of sight) */
    }
    MEM_W16(drawn, count);
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
}
