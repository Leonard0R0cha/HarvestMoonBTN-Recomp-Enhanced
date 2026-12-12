/* The extension of an area's ground past its edge, made from the area's own model (see mapgen.h). A port of
 * tools/blender/gen_extension.py (and gen_backdrop.py for the summit), which says how and why:
 *
 * The ground (faces at most 45 degrees steep, nothing lower under their middle) is put in a grid of buckets; an
 * edge used by one ground face is an outer edge when a ray from its middle, outward, leaves the area's box without
 * meeting ground. Per ring each outer-edge vertex moves outward along the mean of its edges' normals (mitred,
 * clamped), the strips between share their inner edge's vertices exactly (no seams) and take the source face's
 * texture page, CLUT, colours and mirrored UVs. The height goes on with the slope across the edge. Fences, walls
 * and hedges that run into the edge are repeated outward end to end.
 *
 * Deterministic: no random numbers, no dependence on hash-table order (they only answer lookups; the lists that
 * are walked keep their order), the same model gives the same extension. Doubles are used the way the script
 * does. Areas that need other settings (a hillside, a stretch the original cuts off) have them in opts_for(). */
#include "mapgen.h"
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUCKET 400
#define RISE_MAX 100           /* carried ground rises at most this far above y=0 (y is down), unless its source already does */
#define MITER_MAX 1.8
#define W_MIN 160
#define W_MAX 800
#define GROW 1.3
#define KEEP_RINGS 4           /* the first rings keep the source face's width */
#define SMOOTH 2
#define REACH 7000
#define BUDGET 9000            /* ring faces: another ring is not begun once there are this many */
#define GROUND_SHARE 0.7
#define FENCE_NEAR 150
#define FENCE_TUBE 130
#define FENCE_REACH 5500
#define FENCE_DEPTH 450
#define FENCE_GAP 500
#define GN 256                 /* buckets a side (-128..127 of 400 units; further out shares the last one) */

typedef struct { double ground_slope, slope_max, black_max; int fence_h, nskip, skip[4][2], next, ext[4][7], ncopy, copy[8][4], bd_tsb, bd_obj_max; } Opts;

/* the settings of each area, by its kind: the ones the authored files were made with */
static void opts_for(int kind, Opts *o) {
    memset(o, 0, sizeof *o);
    o->ground_slope = 0.7; o->slope_max = 0.3; o->fence_h = 450;
    switch (kind) {
    case 1:   /* the farm: a hole under the bridge, seen from some angles, filled by copies of the polygon at that spot (x, z, dx, dz) */
        { static const int c[][4] = {{-3800, -11015, -800, 0}, {-3800, -11015, -1200, 0}, {-4613, -9926, -400, 0}, {-4684, -9831, -400, 0}, {-4533, -9780, -400, 0}};
          o->ncopy = 5; memcpy(o->copy, c, sizeof c); }
        break;
    case 12: o->ground_slope = 0.5; o->fence_h = 800; break;                            /* the way up the mountain: a hillside */
    case 13:                                                                             /* the upper mountain: + the waterfall's cliff stair and the rock plateau */
        o->ground_slope = 0.3; o->fence_h = 800; o->black_max = 0.5;
        { static const int e[][7] = {{-2500, -1200, 11200, 12000, 0, 800, 3}, {-1700, -1200, 2700, 6200, 284, 0, 6}};
          o->next = 2; memcpy(o->ext, e, sizeof e); }
        break;
    case 14: o->ground_slope = 0.3; o->fence_h = 800; o->black_max = 0.5; break;
    case 52: o->black_max = 0.5; o->nskip = 1; o->skip[0][0] = 134; o->skip[0][1] = 15828; break;   /* the lumberjack's wood: the tree leaves are flat and high, not ground */
    case 15: o->bd_tsb = 134; o->bd_obj_max = 85; break;                                 /* the summit: the far hills wall goes on, not the ground */
    default: break;
    }
}

/* ---- memory: everything of one run is freed together ---- */
static jmp_buf bail;
static void **mem;
static int nmem, capmem;

static void *ar(size_t n) {
    if (nmem == capmem) {
        int nc = capmem ? capmem * 2 : 256;
        void **m = realloc(mem, sizeof *m * (size_t)nc);
        if (!m) longjmp(bail, 1);
        mem = m; capmem = nc;
    }
    void *p = calloc(1, n ? n : 1);
    if (!p) longjmp(bail, 1);
    mem[nmem++] = p;
    return p;
}
static void ar_free(void) {
    for (int i = 0; i < nmem; i++) free(mem[i]);
    free(mem); mem = NULL; nmem = capmem = 0;
}
#define LIST(T) struct { T *a; int n, cap; }
#define PUSH(L, V) do { if ((L).n == (L).cap) { int nc_ = (L).cap ? (L).cap * 2 : 64; void *np_ = ar((size_t)nc_ * sizeof *(L).a); \
    if ((L).n) memcpy(np_, (L).a, (size_t)(L).n * sizeof *(L).a); (L).a = np_; (L).cap = nc_; } (L).a[(L).n++] = (V); } while (0)

/* ---- small geometry ---- */
typedef struct { double x, z; } V2;
typedef struct { int x, y, z; } P3;
static V2 v2(double x, double z) { V2 r = {x, z}; return r; }
static double dot(V2 a, V2 b) { return a.x * b.x + a.z * b.z; }
static double len2(double x, double z) { return sqrt(x * x + z * z); }
static V2 norm(V2 a) { double n = len2(a.x, a.z); return n > 1e-9 ? v2(a.x / n, a.z / n) : v2(0, 0); }
static int p3eq(P3 a, P3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
static int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
static int rnd(double x) { return (int)rint(x); }     /* round half to even, like Python's round() */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static double area2(const V2 *p, int n) {
    double s = 0;
    for (int i = 0; i < n; i++) s += p[i].x * p[(i + 1) % n].z - p[(i + 1) % n].x * p[i].z;
    return s;
}
static uint32_t p3hash(P3 p) { return ((uint32_t)p.x * 73856093u) ^ ((uint32_t)p.y * 19349663u) ^ ((uint32_t)p.z * 83492791u); }

/* ---- the faces ---- */
typedef struct { MgPoly p; P3 pt[4]; int obj, xcopy; } XPoly;                  /* a polygon of the model, with its corners as points */
typedef struct { int nv; P3 p[4]; int uv[4][2]; int rgb[4][3]; int tsb, cba; uint32_t hdr; int loop[4]; int obj, xcopy; double cx, cz; } Face;
typedef struct { uint32_t hdr; int v[3]; int uv[3][2]; int rgb[3][3]; int tsb, cba, ring, orient; } Tri;   /* a polygon of the result */
typedef struct { P3 a, b, ina, inb; int uva[2], uvb[2], uvia[2], uvib[2], rgba[3], rgbb[3], rgbia[3], rgbib[3]; int tsb, cba; uint32_t hdr; V2 n; int orient; double w, fade; } Strip;
typedef struct { P3 a, b; V2 n; } Edge0;

static LIST(XPoly) xp;
static LIST(Face) faces, steep;      /* ground-like, and the rest (textured) */
static LIST(int) gnd;                /* indices into faces: the ground proper (nothing lower under it) */
static LIST(Tri) outf;
static LIST(P3) verts;
static LIST(Edge0) edges0;
static MgTexFn texfn;
static void *texuser;

static int *vmap; static int vcap;                    /* the result's vertices, by position */
static int vid(P3 p) {
    for (uint32_t s = p3hash(p) & (uint32_t)(vcap - 1);; s = (s + 1) & (uint32_t)(vcap - 1)) {
        if (!vmap[s]) {
            if (verts.n >= 65535) longjmp(bail, 2);
            PUSH(verts, p);
            vmap[s] = verts.n;
            return verts.n - 1;
        }
        if (p3eq(verts.a[vmap[s] - 1], p)) return vmap[s] - 1;
    }
}

/* ---- bucket grids ---- */
typedef struct { int *head, *tail, *next, *item, n, cap; } BGrid;
static void bg_init(BGrid *g) { memset(g, 0, sizeof *g); g->head = ar(sizeof(int) * GN * GN); g->tail = ar(sizeof(int) * GN * GN); }
static int bk(int c) { return clampi(floor_div(c, BUCKET) + GN / 2, 0, GN - 1); }
static int bkf(double c) { return clampi((int)floor(c / BUCKET) + GN / 2, 0, GN - 1); }
static void bg_add(BGrid *g, int item, int x0, int x1, int z0, int z1) {
    for (int i = bk(x0); i <= bk(x1); i++)
        for (int j = bk(z0); j <= bk(z1); j++) {
            if (g->n == g->cap) {
                int nc = g->cap ? g->cap * 2 : 1024;
                int *nn = ar(sizeof(int) * (size_t)nc), *ni = ar(sizeof(int) * (size_t)nc);
                if (g->n) { memcpy(nn, g->next, sizeof(int) * (size_t)g->n); memcpy(ni, g->item, sizeof(int) * (size_t)g->n); }
                g->next = nn; g->item = ni; g->cap = nc;
            }
            int c = i * GN + j, k = g->n++;
            g->item[k] = item;
            g->next[k] = 0;
            if (!g->head[c]) g->head[c] = k + 1; else g->next[g->tail[c] - 1] = k + 1;
            g->tail[c] = k + 1;
        }
}
#define BG_EACH(G, I, C, K) for (int K = (G)->head[C]; K && ((I) = (G)->item[K - 1], 1); K = (G)->next[K - 1])

/* polygons (xz points) in buckets: "is this point on ground" */
typedef struct { int n; int x[4], z[4]; } PPoly;
typedef struct { BGrid g; LIST(PPoly) polys; } Grid;
static void grid_init(Grid *G) { memset(G, 0, sizeof *G); bg_init(&G->g); }
static void grid_add(Grid *G, const int *x, const int *z, int n) {
    PPoly p; p.n = n;
    int x0 = x[0], x1 = x[0], z0 = z[0], z1 = z[0];
    for (int i = 0; i < n; i++) { p.x[i] = x[i]; p.z[i] = z[i]; if (x[i] < x0) x0 = x[i]; if (x[i] > x1) x1 = x[i]; if (z[i] < z0) z0 = z[i]; if (z[i] > z1) z1 = z[i]; }
    PUSH(G->polys, p);
    bg_add(&G->g, G->polys.n - 1, x0, x1, z0, z1);
}
static int point_in(double x, double y, const PPoly *p) {
    int inside = 0;
    for (int i = 0; i < p->n; i++) {
        double x1 = p->x[i], y1 = p->z[i], x2 = p->x[(i + 1) % p->n], y2 = p->z[(i + 1) % p->n];
        if ((y1 > y) != (y2 > y) && x < (x2 - x1) * (y - y1) / (y2 - y1) + x1) inside = !inside;
    }
    return inside;
}
static int grid_hit(const Grid *G, double x, double z) {
    int i, c = bkf(x) * GN + bkf(z);
    BG_EACH(&G->g, i, c, k) if (point_in(x, z, &G->polys.a[i])) return 1;
    return 0;
}

/* triangles in buckets: the y at an (x, z), or none */
typedef struct { P3 p[3]; } Tri3;
typedef struct { BGrid g; LIST(Tri3) tris; } Heights;
static void he_add(Heights *H, const Tri3 *t) {
    int x0 = t->p[0].x, x1 = x0, z0 = t->p[0].z, z1 = z0;
    for (int i = 1; i < 3; i++) { if (t->p[i].x < x0) x0 = t->p[i].x; if (t->p[i].x > x1) x1 = t->p[i].x; if (t->p[i].z < z0) z0 = t->p[i].z; if (t->p[i].z > z1) z1 = t->p[i].z; }
    PUSH(H->tris, *t);
    bg_add(&H->g, H->tris.n - 1, x0, x1, z0, z1);
}
static int he_at(const Heights *H, double x, double z, double *y) {
    int i, c = bkf(x) * GN + bkf(z);
    BG_EACH(&H->g, i, c, k) {
        const P3 *a = &H->tris.a[i].p[0], *b = &H->tris.a[i].p[1], *cc = &H->tris.a[i].p[2];
        double det = (double)(b->z - cc->z) * (a->x - cc->x) + (double)(cc->x - b->x) * (a->z - cc->z);
        if (det == 0) continue;
        double u = ((b->z - cc->z) * (x - cc->x) + (cc->x - b->x) * (z - cc->z)) / det;
        double v = ((cc->z - a->z) * (x - cc->x) + (a->x - cc->x) * (z - cc->z)) / det;
        if (u >= -0.01 && v >= -0.01 && u + v <= 1.01) { *y = u * a->y + v * b->y + (1 - u - v) * cc->y; return 1; }
    }
    return 0;
}

/* ---- the model: ground faces and the rest ---- */
static void face_of(Face *f, const XPoly *q) {
    const MgPoly *p = &q->p;
    f->nv = p->nv; f->obj = q->obj; f->xcopy = q->xcopy; f->tsb = p->tsb; f->cba = p->cba; f->hdr = p->hdr;
    static const int l4[4] = {0, 1, 3, 2}, l3[4] = {0, 1, 2, 0};
    memcpy(f->loop, p->nv == 4 ? l4 : l3, sizeof f->loop);
    double sx = 0, sz = 0;
    for (int k = 0; k < p->nv; k++) {
        f->p[k] = q->pt[k];
        f->uv[k][0] = p->uv[k][0]; f->uv[k][1] = p->uv[k][1];
        for (int a = 0; a < 3; a++) f->rgb[k][a] = p->col[p->ncol == 1 ? 0 : k][a];
        sx += q->pt[k].x; sz += q->pt[k].z;
    }
    f->cx = sx / p->nv; f->cz = sz / p->nv;
}

/* the textured polygons; a stretch the original cuts off (a cliff stair that stops at the map's edge) as the polygons in a
 * box, again and again shifted, as one more stretch of the same; faces with a skipped texture left out */
static int load(const MgModel *m, const Opts *o) {
    for (int i = 0; i < m->npoly; i++) {
        const MgPoly *q = &m->poly[i];
        if (!q->tex || q->nv < 3 || q->nv > 4) continue;
        XPoly x; memset(&x, 0, sizeof x);
        x.p = *q; x.obj = q->obj;
        for (int k = 0; k < q->nv; k++) { const int16_t *v = m->vert[q->vi[k]]; x.pt[k].x = v[0]; x.pt[k].y = v[1]; x.pt[k].z = v[2]; }
        PUSH(xp, x);
    }
    for (int e = 0; e < o->next; e++) {
        const int *b = o->ext[e];
        int n0 = xp.n;
        LIST(int) src = {0};
        for (int i = 0; i < n0; i++) {
            const XPoly *q = &xp.a[i];
            double cx = 0, cz = 0;
            for (int k = 0; k < q->p.nv; k++) { cx += q->pt[k].x; cz += q->pt[k].z; }
            cx /= q->p.nv; cz /= q->p.nv;
            if (b[0] <= cx && cx < b[1] && b[2] <= cz && cz < b[3]) PUSH(src, i);
        }
        for (int k = 1; k <= b[6]; k++)                  /* shift 1 of every polygon of the box, then shift 2, ... */
            for (int s = 0; s < src.n; s++) {
                XPoly c = xp.a[src.a[s]]; c.xcopy = 1;
                for (int j = 0; j < c.p.nv; j++) { c.pt[j].x += b[4] * k; c.pt[j].z += b[5] * k; }
                PUSH(xp, c);
            }
    }
    return 1;
}

/* ground faces (up to 45 degrees steep, or the option's) and the rest */
static void classify(const Opts *o) {
    for (int i = 0; i < xp.n; i++) {
        const XPoly *q = &xp.a[i];
        int skip = 0;
        for (int s = 0; s < o->nskip; s++) if (q->p.tsb == o->skip[s][0] && q->p.cba == o->skip[s][1]) skip = 1;
        if (skip) continue;
        Face f; face_of(&f, q);
        const P3 *a = &f.p[f.loop[0]], *b = &f.p[f.loop[1]], *c = &f.p[f.loop[2]];
        double u0 = b->x - a->x, u1 = b->y - a->y, u2 = b->z - a->z, w0 = c->x - a->x, w1 = c->y - a->y, w2 = c->z - a->z;
        double n0 = u1 * w2 - u2 * w1, n1 = u2 * w0 - u0 * w2, n2 = u0 * w1 - u1 * w0;
        double nl = sqrt(n0 * n0 + n1 * n1 + n2 * n2);
        if (nl < 1) continue;
        double share = fabs(n1) / nl;
        if (share >= GROUND_SHARE || share >= o->ground_slope) PUSH(faces, f); else PUSH(steep, f);
    }
}

/* ground only: not a roof or ledge with ground lower (larger y) under its middle */
static void drop_covered(void) {
    BGrid g; bg_init(&g);
    for (int i = 0; i < faces.n; i++) {
        const Face *f = &faces.a[i];
        int x0 = f->p[0].x, x1 = x0, z0 = f->p[0].z, z1 = z0;
        for (int k = 1; k < f->nv; k++) { if (f->p[k].x < x0) x0 = f->p[k].x; if (f->p[k].x > x1) x1 = f->p[k].x; if (f->p[k].z < z0) z0 = f->p[k].z; if (f->p[k].z > z1) z1 = f->p[k].z; }
        bg_add(&g, i, x0, x1, z0, z1);
    }
    for (int i = 0; i < faces.n; i++) {
        const Face *f = &faces.a[i];
        int ymax = f->p[0].y;
        for (int k = 1; k < f->nv; k++) if (f->p[k].y > ymax) ymax = f->p[k].y;
        int covered = 0, j, c = bkf(f->cx) * GN + bkf(f->cz);
        BG_EACH(&g, j, c, kk) {
            if (j == i) continue;
            const Face *o = &faces.a[j];
            int ymin = o->p[0].y;
            for (int k = 1; k < o->nv; k++) if (o->p[k].y < ymin) ymin = o->p[k].y;
            if (ymin > ymax + 40) {
                PPoly pp; pp.n = o->nv;
                for (int k = 0; k < o->nv; k++) { pp.x[k] = o->p[o->loop[k]].x; pp.z[k] = o->p[o->loop[k]].z; }
                if (point_in(f->cx, f->cz, &pp)) { covered = 1; break; }
            }
        }
        if (!covered) PUSH(gnd, i);
    }
}

/* ---- rings of strips ---- */
static double tri_area(const int (*uv)[2], const int *k) {
    double ax = uv[k[0]][0], ay = uv[k[0]][1], bx = uv[k[1]][0], by = uv[k[1]][1], cx = uv[k[2]][0], cy = uv[k[2]][1];
    return fabs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay));
}
/* the map (x, z) -> f through three corners: a, b, c with f = a x + b z + c; 0 if the corners are in a line */
static int affine_solve(const P3 *p, const double *f, double *abc) {
    double x0 = p[0].x, z0 = p[0].z, x1 = p[1].x, z1 = p[1].z, x2 = p[2].x, z2 = p[2].z;
    double det = (x1 - x0) * (z2 - z0) - (x2 - x0) * (z1 - z0);
    if (det == 0) return 0;
    abc[0] = ((f[1] - f[0]) * (z2 - z0) - (f[2] - f[0]) * (z1 - z0)) / det;
    abc[1] = ((x1 - x0) * (f[2] - f[0]) - (x2 - x0) * (f[1] - f[0])) / det;
    abc[2] = f[0] - abc[0] * x0 - abc[1] * z0;
    return 1;
}
typedef struct { P3 p; int uv[2], rgb[3]; } Corner;
/* four corners in loop order (split 0 1 2 / 0 2 3): a triangle with no UV area gets its free corner's UV from the map of the
 * other triangle (the texture goes on over it); the pair's shared corners stay */
static void repair_quad(Corner *cs) {
    static const int bads[2][3] = {{0, 1, 2}, {0, 2, 3}}, goods[2][3] = {{0, 2, 3}, {0, 1, 2}}, frees[2] = {1, 3};
    for (int t = 0; t < 2; t++) {
        int uvs[4][2];
        for (int k = 0; k < 4; k++) { uvs[k][0] = cs[k].uv[0]; uvs[k][1] = cs[k].uv[1]; }
        if (tri_area(uvs, bads[t]) < 40 && tri_area(uvs, goods[t]) >= 40) {
            P3 gp[3]; double fu[3], fv[3], mu[3], mv[3];
            for (int k = 0; k < 3; k++) { gp[k] = cs[goods[t][k]].p; fu[k] = cs[goods[t][k]].uv[0]; fv[k] = cs[goods[t][k]].uv[1]; }
            if (affine_solve(gp, fu, mu) && affine_solve(gp, fv, mv)) {
                double x = cs[frees[t]].p.x, z = cs[frees[t]].p.z;
                cs[frees[t]].uv[0] = clampi(rnd(mu[0] * x + mu[1] * z + mu[2]), 0, 255);
                cs[frees[t]].uv[1] = clampi(rnd(mv[0] * x + mv[1] * z + mv[2]), 0, 255);
            }
        }
    }
}
/* the UVs of one triangle: corners whose UVs are in a line draw nothing, or a streak of one texel row: such a triangle gets a
 * small square of the texture where its UVs were (its colour, no pattern) */
static void fix_uvs(int (*uv)[2]) {
    int ax = uv[0][0], ay = uv[0][1], bx = uv[1][0], by = uv[1][1], cx = uv[2][0], cy = uv[2][1];
    if (abs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay)) >= 40) return;
    int mx = clampi(floor_div(ax + bx + cx, 3), 8, 247), my = clampi(floor_div(ay + by + cy, 3), 8, 247);
    uv[0][0] = mx - 6; uv[0][1] = my - 6; uv[1][0] = mx + 6; uv[1][1] = my - 6; uv[2][0] = mx; uv[2][1] = my + 6;
}

/* the 256 x 256 picture of a strip's texture: a green strip (grass) in a texture few others use takes the usual grass */
typedef struct { int key, cba; } TKey;
static int strip_green(const Strip *s) {
    if (!texfn) return 0;
    const uint16_t *im = texfn(s->tsb & 0x1FF, s->cba, texuser);
    if (!im) return 0;
    int x0 = 255, x1 = 0, y0 = 255, y1 = 0;
    const int (*u[4]) = {s->uva, s->uvb, s->uvia, s->uvib};
    for (int k = 0; k < 4; k++) { if (u[k][0] < x0) x0 = u[k][0]; if (u[k][0] > x1) x1 = u[k][0]; if (u[k][1] < y0) y0 = u[k][1]; if (u[k][1] > y1) y1 = u[k][1]; }
    double r = 0, g = 0, b = 0; int n = 0;
    for (int y = y0; y <= y1 && y < 256; y++)
        for (int x = x0; x <= x1 && x < 256; x++) {
            unsigned t = im[y * 256 + x], rr = t & 31u, gg = (t >> 5) & 31u, bb = (t >> 10) & 31u;
            r += (rr << 3) | (rr >> 2); g += (gg << 3) | (gg >> 2); b += (bb << 3) | (bb >> 2); n++;
        }
    if (!n) return 0;
    r /= n; g /= n; b /= n;
    return g > r + 10 && g > b + 25;
}

static void unify_grass(Strip *st, int n) {
    if (!texfn || !n) return;
    static int keys[1024], counts[1024];
    int nk = 0;
    for (int i = 0; i < n; i++) {
        int key = (st[i].tsb & 0x1FF) << 16 | st[i].cba, k = 0;
        while (k < nk && keys[k] != key) k++;
        if (k == nk) { if (nk >= 1024) return; keys[nk] = key; counts[nk++] = 0; }
        counts[k]++;
    }
    LIST(int) good = {0};
    LIST(int) israre = {0};
    for (int i = 0; i < n; i++) {
        int key = (st[i].tsb & 0x1FF) << 16 | st[i].cba, k = 0;
        while (keys[k] != key) k++;
        int common = counts[k] >= 6;
        PUSH(israre, !common);
        if (common && strip_green(&st[i])) PUSH(good, i);
    }
    for (int i = 0; i < n; i++) {
        if (!israre.a[i] || !strip_green(&st[i])) continue;
        double mx = (st[i].a.x + st[i].b.x) / 2.0, mz = (st[i].a.z + st[i].b.z) / 2.0, best = 0;
        int near = -1;
        for (int j = 0; j < good.n; j++) {
            const Strip *g = &st[good.a[j]];
            if (dot(g->n, st[i].n) <= 0.5) continue;
            double gx = (g->a.x + g->b.x) / 2.0 - mx, gz = (g->a.z + g->b.z) / 2.0 - mz, d = gx * gx + gz * gz;
            if (near < 0 || d < best) { near = good.a[j]; best = d; }
        }
        if (near >= 0) {
            const Strip *g = &st[near];
            st[i].tsb = g->tsb; st[i].cba = g->cba; st[i].hdr = g->hdr;
            memcpy(st[i].uva, g->uva, sizeof st[i].uva); memcpy(st[i].uvb, g->uvb, sizeof st[i].uvb);
            memcpy(st[i].uvia, g->uvia, sizeof st[i].uvia); memcpy(st[i].uvib, g->uvib, sizeof st[i].uvib);
            memcpy(st[i].rgba, g->rgba, sizeof st[i].rgba); memcpy(st[i].rgbb, g->rgbb, sizeof st[i].rgbb);
            memcpy(st[i].rgbia, g->rgbia, sizeof st[i].rgbia); memcpy(st[i].rgbib, g->rgbib, sizeof st[i].rgbib);
        }
    }
}

/* the strips' vertices of one ring, in the order they first appear */
typedef struct { P3 p; LIST(int) ss; LIST(int) nb; V2 dir, dir2; } RVert;

typedef LIST(Strip) StripList;

static int build(const Opts *o) {
    /* the ground as it is: edge (by its xz ends) -> its first face and side */
    Grid ground; grid_init(&ground);
    typedef struct { int ax, az, bx, bz, fi, i; } EdgeKey;
    LIST(EdgeKey) edges = {0};
    int ecap = 1; while (ecap < gnd.n * 8 + 16) ecap <<= 1;
    int *etab = ar(sizeof(int) * (size_t)ecap);
    for (int gi = 0; gi < gnd.n; gi++) {
        const Face *f = &faces.a[gnd.a[gi]];
        int xs[4], zs[4];
        for (int k = 0; k < f->nv; k++) { xs[k] = f->p[f->loop[k]].x; zs[k] = f->p[f->loop[k]].z; }
        grid_add(&ground, xs, zs, f->nv);
        for (int i = 0; i < f->nv; i++) {
            int j = (i + 1) % f->nv, ax = xs[i], az = zs[i], bx = xs[j], bz = zs[j];
            if (ax > bx || (ax == bx && az > bz)) { int t = ax; ax = bx; bx = t; t = az; az = bz; bz = t; }
            uint32_t h = (uint32_t)ax * 73856093u ^ (uint32_t)az * 19349663u ^ (uint32_t)bx * 83492791u ^ (uint32_t)bz * 2654435761u;
            uint32_t s = h & (uint32_t)(ecap - 1);
            int found = 0;
            for (; etab[s]; s = (s + 1) & (uint32_t)(ecap - 1)) {
                const EdgeKey *e = &edges.a[etab[s] - 1];
                if (e->ax == ax && e->az == az && e->bx == bx && e->bz == bz) { found = 1; break; }
            }
            if (!found) { EdgeKey e = {ax, az, bx, bz, gi, i}; PUSH(edges, e); etab[s] = edges.n; }
        }
    }
    int bx0 = 1 << 30, bx1 = -(1 << 30), bz0 = 1 << 30, bz1 = -(1 << 30);
    for (int gi = 0; gi < gnd.n; gi++) {
        const Face *f = &faces.a[gnd.a[gi]];
        for (int k = 0; k < f->nv; k++) { if (f->p[k].x < bx0) bx0 = f->p[k].x; if (f->p[k].x > bx1) bx1 = f->p[k].x; if (f->p[k].z < bz0) bz0 = f->p[k].z; if (f->p[k].z > bz1) bz1 = f->p[k].z; }
    }
    if (!gnd.n) return 0;
    bx0 -= 1; bx1 += 1; bz0 -= 1; bz1 += 1;

    StripList strips = {0};
    for (int ei = 0; ei < edges.n; ei++) {
        const Face *f = &faces.a[gnd.a[edges.a[ei].fi]];
        int i = edges.a[ei].i, m = f->nv;
        P3 loop[4]; int luv[4][2], lrgb[4][3];
        for (int k = 0; k < m; k++) { loop[k] = f->p[f->loop[k]]; luv[k][0] = f->uv[f->loop[k]][0]; luv[k][1] = f->uv[f->loop[k]][1]; memcpy(lrgb[k], f->rgb[f->loop[k]], sizeof lrgb[k]); }
        P3 a = loop[i], b = loop[(i + 1) % m];
        V2 e = v2(b.x - a.x, b.z - a.z);
        if (len2(e.x, e.z) < 8) continue;
        double cx = 0, cz = 0;
        for (int k = 0; k < m; k++) { cx += loop[k].x; cz += loop[k].z; }
        cx /= m; cz /= m;
        V2 n = norm(v2(-e.z, e.x));
        V2 mid = v2((a.x + b.x) / 2.0, (a.z + b.z) / 2.0);
        if (dot(n, v2(mid.x - cx, mid.z - cz)) < 0) n = v2(-n.x, -n.z);
        /* a ray from mid along n leaves the box meeting no ground */
        int open = 0;
        for (double t = 12.0;; t += t < 200 ? 40.0 : 100.0) {
            double px = mid.x + n.x * t, pz = mid.z + n.z * t;
            if (!(bx0 <= px && px <= bx1 && bz0 <= pz && pz <= bz1)) { open = 1; break; }
            if (grid_hit(&ground, px, pz)) break;
        }
        if (!open) continue;
        int ia, ib;
        if (m == 4) { ia = (i - 1 + m) % m; ib = (i + 2) % m; } else ia = ib = (i + 2) % m;
        double da = fabs(dot(v2(loop[ia].x - a.x, loop[ia].z - a.z), n)), db = fabs(dot(v2(loop[ib].x - b.x, loop[ib].z - b.z), n));
        double depth = da > db ? da : db;
        Strip s; memset(&s, 0, sizeof s);
        s.a = a; s.b = b; s.ina = loop[ia]; s.inb = loop[ib];
        memcpy(s.uva, luv[i], sizeof s.uva); memcpy(s.uvb, luv[(i + 1) % m], sizeof s.uvb);
        memcpy(s.uvia, luv[ia], sizeof s.uvia); memcpy(s.uvib, luv[ib], sizeof s.uvib);
        memcpy(s.rgba, lrgb[i], sizeof s.rgba); memcpy(s.rgbb, lrgb[(i + 1) % m], sizeof s.rgbb);
        memcpy(s.rgbia, lrgb[ia], sizeof s.rgbia); memcpy(s.rgbib, lrgb[ib], sizeof s.rgbib);
        s.tsb = f->tsb; s.cba = f->cba; s.hdr = f->hdr; s.n = n;
        V2 lxz[4]; for (int k = 0; k < m; k++) lxz[k] = v2(loop[k].x, loop[k].z);
        s.orient = area2(lxz, m) > 0 ? 1 : -1;
        s.w = depth < W_MIN ? W_MIN : depth > W_MAX ? W_MAX : depth;
        s.fade = 1.0;
        PUSH(strips, s);
    }
    unify_grass(strips.a, strips.n);
    for (int i = 0; i < strips.n; i++) { Edge0 e = {strips.a[i].a, strips.a[i].b, strips.a[i].n}; PUSH(edges0, e); }

    double covered = 0;
    int ring = 0;
    while (strips.n && covered < REACH && outf.n < BUDGET) {
        ring++;
        /* per vertex: the incident strips, and the neighbours along the edge */
        LIST(RVert) rv = {0};
        int tcap = 1; while (tcap < strips.n * 4 + 16) tcap <<= 1;
        int *tab = ar(sizeof(int) * (size_t)tcap);
        int *ai = ar(sizeof(int) * (size_t)strips.n), *bi = ar(sizeof(int) * (size_t)strips.n);
        for (int si = 0; si < strips.n; si++)
            for (int side = 0; side < 2; side++) {
                P3 p = side ? strips.a[si].b : strips.a[si].a;
                uint32_t s = p3hash(p) & (uint32_t)(tcap - 1);
                int idx = -1;
                for (; tab[s]; s = (s + 1) & (uint32_t)(tcap - 1)) if (p3eq(rv.a[tab[s] - 1].p, p)) { idx = tab[s] - 1; break; }
                if (idx < 0) { RVert r; memset(&r, 0, sizeof r); r.p = p; PUSH(rv, r); idx = rv.n - 1; tab[s] = rv.n; }
                PUSH(rv.a[idx].ss, si);
                if (side) bi[si] = idx; else ai[si] = idx;
            }
        for (int si = 0; si < strips.n; si++) { PUSH(rv.a[ai[si]].nb, bi[si]); PUSH(rv.a[bi[si]].nb, ai[si]); }
        for (int v = 0; v < rv.n; v++) {      /* the mean of the edges' normals, longer edges counting more */
            double sx = 0, sz = 0;
            for (int k = 0; k < rv.a[v].ss.n; k++) {
                const Strip *s = &strips.a[rv.a[v].ss.a[k]];
                double l = len2(s->b.x - s->a.x, s->b.z - s->a.z);
                sx += l * s->n.x; sz += l * s->n.z;
            }
            rv.a[v].dir = norm(v2(sx, sz));
        }
        for (int it = 0; it < SMOOTH; it++) {     /* ragged edges (a bank) would turn their strips every way: smooth along the edge */
            for (int v = 0; v < rv.n; v++) {
                double sx = 2 * rv.a[v].dir.x, sz = 2 * rv.a[v].dir.z;
                for (int k = 0; k < rv.a[v].nb.n; k++) { sx += rv.a[rv.a[v].nb.a[k]].dir.x; sz += rv.a[rv.a[v].nb.a[k]].dir.z; }
                rv.a[v].dir2 = norm(v2(sx, sz));
            }
            for (int v = 0; v < rv.n; v++) rv.a[v].dir = rv.a[v].dir2;
        }
        P3 *newv = ar(sizeof(P3) * (size_t)rv.n);
        for (int v = 0; v < rv.n; v++) {
            const RVert *r = &rv.a[v];
            V2 dirv = r->dir;
            if (dirv.x == 0.0 && dirv.z == 0.0) dirv = strips.a[r->ss.a[0]].n;
            double cosv = 1e9, wsum = 0, sl = 0;
            for (int k = 0; k < r->ss.n; k++) { double c = dot(dirv, strips.a[r->ss.a[k]].n); if (c < cosv) cosv = c; }
            double miter = 1.0 / (cosv > 0.3 ? cosv : 0.3);
            if (miter > MITER_MAX) miter = MITER_MAX;
            for (int k = 0; k < r->ss.n; k++) wsum += strips.a[r->ss.a[k]].w;
            double w = wsum / r->ss.n;
            for (int k = 0; k < r->ss.n; k++) {     /* slope of the ground across the edge at this vertex (height - the inner neighbour's, per unit of depth) */
                const Strip *s = &strips.a[r->ss.a[k]];
                P3 inner = p3eq(r->p, s->a) ? s->ina : s->inb;
                double dist = fabs(dot(v2(inner.x - r->p.x, inner.z - r->p.z), s->n));
                if (dist < 1.0) dist = 1.0;
                sl += (r->p.y - inner.y) / dist * s->fade;
            }
            sl /= r->ss.n;
            if (sl > o->slope_max) sl = o->slope_max;
            if (sl < -o->slope_max) sl = -o->slope_max;
            double ylo = r->p.y < -RISE_MAX ? r->p.y : -RISE_MAX, yv = r->p.y + sl * w;
            newv[v].x = rnd(r->p.x + dirv.x * w * miter);
            newv[v].y = rnd(yv > ylo ? yv : ylo);
            newv[v].z = rnd(r->p.z + dirv.z * w * miter);
        }
        StripList nxt = {0};
        double wsum = 0;
        for (int si = 0; si < strips.n; si++) {
            const Strip *s = &strips.a[si];
            P3 a = s->a, b = s->b, a2 = newv[ai[si]], b2 = newv[bi[si]];
            /* corners of the strip in loop order a, b, b2, a2 with the source's mirrored UVs / colours */
            Corner cs[4];
            cs[0].p = a; memcpy(cs[0].uv, s->uva, 8); memcpy(cs[0].rgb, s->rgba, 12);
            cs[1].p = b; memcpy(cs[1].uv, s->uvb, 8); memcpy(cs[1].rgb, s->rgbb, 12);
            cs[2].p = b2; memcpy(cs[2].uv, s->uvib, 8); memcpy(cs[2].rgb, s->rgbib, 12);
            cs[3].p = a2; memcpy(cs[3].uv, s->uvia, 8); memcpy(cs[3].rgb, s->rgbia, 12);
            V2 q[4]; for (int k = 0; k < 4; k++) q[k] = v2(cs[k].p.x, cs[k].p.z);
            if (area2(q, 4) * s->orient < 0) { Corner t = cs[0]; cs[0] = cs[3]; cs[3] = t; t = cs[1]; cs[1] = cs[2]; cs[2] = t; }
            repair_quad(cs);      /* two triangles, not a quad: the game draws a warped quad's second triangle wrongly now and then (a hole) */
            static const int tris[2][3] = {{0, 1, 2}, {0, 2, 3}};
            for (int t = 0; t < 2; t++) {
                Tri f; memset(&f, 0, sizeof f);
                f.hdr = 0x35u << 24 | 1u << 16 | (s->hdr & 0xFFFFu) | ((s->hdr >> 24 & 2u) << 24);
                for (int k = 0; k < 3; k++) {
                    const Corner *c = &cs[tris[t][k]];
                    f.v[k] = vid(c->p); f.uv[k][0] = c->uv[0]; f.uv[k][1] = c->uv[1]; memcpy(f.rgb[k], c->rgb, 12);
                }
                fix_uvs(f.uv);
                f.tsb = s->tsb; f.cba = s->cba; f.ring = ring; f.orient = s->orient;
                PUSH(outf, f);
            }
            V2 e = v2(b2.x - a2.x, b2.z - a2.z);
            if (len2(e.x, e.z) < 8) continue;
            V2 n = norm(v2(-e.z, e.x));
            V2 mida = v2((a.x + b.x) / 2.0 - (a2.x + b2.x) / 2.0, (a.z + b.z) / 2.0 - (a2.z + b2.z) / 2.0);
            if (dot(n, mida) > 0) n = v2(-n.x, -n.z);
            double w = s->w * (ring > KEEP_RINGS ? GROW : 1.0);
            w = w < W_MIN ? W_MIN : w > W_MAX ? W_MAX : w;
            Strip t; memset(&t, 0, sizeof t);
            t.a = a2; t.b = b2; t.ina = a; t.inb = b;
            memcpy(t.uva, s->uvia, 8); memcpy(t.uvb, s->uvib, 8); memcpy(t.uvia, s->uva, 8); memcpy(t.uvib, s->uvb, 8);
            memcpy(t.rgba, s->rgbia, 12); memcpy(t.rgbb, s->rgbib, 12); memcpy(t.rgbia, s->rgba, 12); memcpy(t.rgbib, s->rgbb, 12);
            t.tsb = s->tsb; t.cba = s->cba; t.hdr = s->hdr; t.n = n; t.orient = s->orient; t.w = w; t.fade = s->fade * 0.6;
            PUSH(nxt, t);
        }
        for (int si = 0; si < strips.n; si++) wsum += strips.a[si].w;
        covered += wsum / strips.n;
        strips = nxt;
    }

    /* a far ring of a concave edge can turn back over the ground or the rings it grew from: that would stand out of it as a
     * shard. Ring by ring, a face whose middle is on what is already there is dropped. */
    int w = 0;
    for (int r0 = 0, r1; r0 < outf.n; r0 = r1) {
        for (r1 = r0; r1 < outf.n && outf.a[r1].ring == outf.a[r0].ring; r1++) {}
        int kept0 = w;
        for (int i = r0; i < r1; i++) {
            const Tri *f = &outf.a[i];
            double cx = (verts.a[f->v[0]].x + verts.a[f->v[1]].x + verts.a[f->v[2]].x) / 3.0, cz = (verts.a[f->v[0]].z + verts.a[f->v[1]].z + verts.a[f->v[2]].z) / 3.0;
            if (!grid_hit(&ground, cx, cz)) outf.a[w++] = *f;
        }
        for (int i = kept0; i < w; i++) {
            int xs[3], zs[3];
            for (int k = 0; k < 3; k++) { xs[k] = verts.a[outf.a[i].v[k]].x; zs[k] = verts.a[outf.a[i].v[k]].z; }
            grid_add(&ground, xs, zs, 3);
        }
    }
    outf.n = w;
    /* a ring turned inside out at a sharp corner leaves faces wound the wrong way round: the game culls those by their screen winding
     * and the ground under them shows black. Flipped, they cover what is left bare there. */
    for (int i = 0; i < outf.n; i++) {
        Tri *f = &outf.a[i];
        V2 q[3]; for (int k = 0; k < 3; k++) q[k] = v2(verts.a[f->v[k]].x, verts.a[f->v[k]].z);
        if (area2(q, 3) * f->orient < 0) {
            int t = f->v[0]; f->v[0] = f->v[2]; f->v[2] = t;
            for (int a = 0; a < 2; a++) { int u = f->uv[0][a]; f->uv[0][a] = f->uv[2][a]; f->uv[2][a] = u; }
            for (int a = 0; a < 3; a++) { int u = f->rgb[0][a]; f->rgb[0][a] = f->rgb[2][a]; f->rgb[2][a] = u; }
        }
    }
    return 1;
}

/* ---- fences, walls and hedges that run into the ground's outer edge go on past it: the stretch inside, repeated outward
 * end to end (shifted by its own length, so the panels and posts keep their pattern and spacing), with the height of the
 * extension's ground. Houses, lamp posts and trees do not touch the edge, or are not low: they are left. ---- */
typedef struct { P3 p[4]; int nv; const Face *f; } Made;
static LIST(Made) made;

static double seg_dist(double px, double pz, P3 a, P3 b) {
    double ex = b.x - a.x, ez = b.z - a.z, d = ex * ex + ez * ez;
    double t = ((px - a.x) * ex + (pz - a.z) * ez) / (d != 0 ? d : 1);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return len2(px - a.x - t * ex, pz - a.z - t * ez);
}
typedef struct { int n, u[4]; } Sig;          /* a face's sorted distinct u values */
static Sig sig_of(const Face *f) {
    Sig s; s.n = 0;
    for (int k = 0; k < f->nv; k++) {
        int u = f->uv[k][0], j = 0;
        while (j < s.n && s.u[j] != u) j++;
        if (j == s.n) s.u[s.n++] = u;
    }
    for (int i = 1; i < s.n; i++) for (int j = i; j > 0 && s.u[j - 1] > s.u[j]; j--) { int t = s.u[j]; s.u[j] = s.u[j - 1]; s.u[j - 1] = t; }
    return s;
}
static int sig_eq(const Sig *a, const Sig *b) { return a->n == b->n && !memcmp(a->u, b->u, sizeof(int) * (size_t)a->n); }

typedef struct { double key; const Face *f; int ord; } KF;
static int kf_cmp(const void *a, const void *b) {
    const KF *x = a, *y = b;
    return x->key < y->key ? -1 : x->key > y->key ? 1 : x->ord - y->ord;
}

static void fences(const Opts *o) {
    Heights he; memset(&he, 0, sizeof he); bg_init(&he.g);
    for (int i = 0; i < outf.n; i++) { Tri3 t; for (int k = 0; k < 3; k++) t.p[k] = verts.a[outf.a[i].v[k]]; he_add(&he, &t); }
    LIST(const Face *) cand = {0};
    LIST(const Face *) tops = {0};
    for (int i = 0; i < steep.n; i++) {
        const Face *f = &steep.a[i];
        int y0 = f->p[0].y, y1 = y0;
        for (int k = 1; k < f->nv; k++) { if (f->p[k].y < y0) y0 = f->p[k].y; if (f->p[k].y > y1) y1 = f->p[k].y; }
        if (y1 - y0 > o->fence_h) continue;
        const Face *fp = f; PUSH(cand, fp);
    }
    {   /* the ground faces the covered test dropped (a hedge's top and back) */
        char *in = ar((size_t)faces.n + 1);
        for (int i = 0; i < gnd.n; i++) in[gnd.a[i]] = 1;
        for (int i = 0; i < faces.n; i++) if (!in[i]) { const Face *fp = &faces.a[i]; PUSH(tops, fp); }
    }
    typedef struct { V2 c, n; } Axis;
    LIST(Axis) axes = {0};
    for (int ei = 0; ei < edges0.n; ei++) {
        P3 a = edges0.a[ei].a, b = edges0.a[ei].b; V2 n = edges0.a[ei].n;
        for (int ci = 0; ci < cand.n; ci++) {
            const Face *f = cand.a[ci];
            int near = 0;
            for (int k = 0; k < f->nv && !near; k++) near = seg_dist(f->p[k].x, f->p[k].z, a, b) <= FENCE_NEAR;
            if (!near) continue;
            int fp = 0, fq = 0; double best = -1;
            for (int p = 0; p < f->nv; p++) for (int q = 0; q < f->nv; q++) {
                double dx = f->p[p].x - f->p[q].x, dz = f->p[p].z - f->p[q].z, d = dx * dx + dz * dz;
                if (d > best) { best = d; fp = p; fq = q; }
            }
            V2 d = norm(v2(f->p[fp].x - f->p[fq].x, f->p[fp].z - f->p[fq].z));
            if (fabs(dot(d, n)) < 0.8) continue;           /* a panel along the fence (not a post's end) */
            V2 mid = v2((a.x + b.x) / 2.0, (a.z + b.z) / 2.0);
            double s0 = dot(v2(mid.x - f->cx, mid.z - f->cz), n);
            V2 c = v2(f->cx + n.x * s0, f->cz + n.z * s0);
            int all = 1;
            for (int k = 0; k < axes.n && all; k++) all = len2(c.x - axes.a[k].c.x, c.z - axes.a[k].c.z) > 120;
            if (all) { Axis ax = {c, n}; PUSH(axes, ax); }
        }
    }
    char *tk = ar((size_t)tops.n + 1);     /* tops already carried on with a fence */
    for (int ai = 0; ai < axes.n; ai++) {
        V2 c = axes.a[ai].c, n = axes.a[ai].n, t = v2(-n.z, n.x);
        LIST(KF) tube = {0};
        for (int i = 0; i < cand.n; i++) {
            const Face *f = cand.a[i];
            if (fabs(dot(v2(f->cx - c.x, f->cz - c.z), t)) <= FENCE_TUBE) { KF k = {dot(v2(c.x - f->cx, c.z - f->cz), n), f, i}; PUSH(tube, k); }
        }
        qsort(tube.a, (size_t)tube.n, sizeof *tube.a, kf_cmp);
        int first = 0;
        while (first < tube.n && tube.a[first].key < 0) first++;
        double reach = 0;
        for (int i = first; i < tube.n; i++) {
            if (tube.a[i].key - reach > FENCE_GAP || tube.a[i].key > FENCE_REACH) break;
            reach = tube.a[i].key;
        }
        LIST(const Face *) group = {0};
        for (int i = first; i < tube.n; i++) if (tube.a[i].key <= reach) { const Face *f = tube.a[i].f; PUSH(group, f); }
#define FAR(f, r) do { (r) = -1e30; for (int k_ = 0; k_ < (f)->nv; k_++) { double d_ = -dot(v2((f)->p[k_].x - c.x, (f)->p[k_].z - c.z), n); if (d_ > (r)) (r) = d_; } } while (0)
#define SPAN(f, r) do { double lo_ = 1e30, hi_ = -1e30; for (int k_ = 0; k_ < (f)->nv; k_++) { double d_ = dot(v2((f)->p[k_].x - c.x, (f)->p[k_].z - c.z), n); if (d_ < lo_) lo_ = d_; if (d_ > hi_) hi_ = d_; } (r) = hi_ - lo_; } while (0)
        /* the stretch is as long as its panels go (a post at its far end is the next stretch's first) */
        LIST(KF) panels = {0};
        for (int i = 0; i < group.n; i++) { double sp, fr; SPAN(group.a[i], sp); if (sp >= 200) { FAR(group.a[i], fr); KF k = {fr, group.a[i], i}; PUSH(panels, k); } }
        if (!panels.n) continue;                     /* only posts or short bits: nothing to repeat */
        qsort(panels.a, (size_t)panels.n, sizeof *panels.a, kf_cmp);
        /* ... and a whole number of the texture's periods (the panels often alternate: post, other post, ...) */
        int np = panels.n;
        Sig *sg = ar(sizeof(Sig) * (size_t)np);
        for (int i = 0; i < np; i++) sg[i] = sig_of(panels.a[i].f);
#define RUN_OF(m, r) do { (r) = np; for (int i_ = (m); i_ < np; i_++) if (!sig_eq(&sg[i_], &sg[i_ - (m)])) { (r) = i_; break; } } while (0)
        int per = np;
        for (int m = 1; m <= np; m++) { int r; RUN_OF(m, r); if (r >= (np < 2 * m ? np : 2 * m)) { per = m; break; } }
        { int r; RUN_OF(per, r); np = r; }
        /* one period moved out by its own length is the one that follows the edge's */
        double run = panels.a[per - 1].key;
        /* the fence's end piece (a panel of another width) is not part of the pattern: carried to the edge, it would stand there as a board of the wrong size */
        int odd = -1;
        for (int i = 0; i < np && odd < 0; i++) {
            int inpat = sig_eq(&sg[i], &sg[0]) || (np > 1 && sig_eq(&sg[i], &sg[1]));
            if (!inpat) odd = i;
        }
        if (odd > 0 && odd >= np - 2) { double fo = panels.a[odd - 1].key; if (fo < run) run = fo; }
        LIST(const Face *) g2 = {0};
        for (int i = 0; i < group.n; i++) {
            const Face *f = group.a[i]; double fr, sp; FAR(f, fr); SPAN(f, sp);
            if (fr <= run + 1 && (sp >= 200 || -dot(v2(f->cx - c.x, f->cz - c.z), n) < run)) PUSH(g2, f);
        }
        /* a hedge or a planter is more than its sides: the faces of the same object (its top, its back) over that stretch go on with it */
        for (int j = 0; j < tops.n; j++) {
            const Face *f = tops.a[j]; double fr; FAR(f, fr);
            int isobj = 0;
            for (int i = 0; i < g2.n && !isobj; i++) isobj = g2.a[i]->obj == f->obj;
            if (!isobj || tk[j] || !(0 < fr && fr <= run + 1) || fabs(dot(v2(f->cx - c.x, f->cz - c.z), t)) > FENCE_DEPTH) continue;
            int y0 = f->p[0].y, y1 = y0;
            for (int k = 1; k < f->nv; k++) { if (f->p[k].y < y0) y0 = f->p[k].y; if (f->p[k].y > y1) y1 = f->p[k].y; }
            if (y1 - y0 <= o->fence_h) { tk[j] = 1; PUSH(g2, f); }
        }
        /* the extension's ground at the edge: the fence rises or falls with it from there. Sampled 12 units beside the axis (the step of the ring's ground
         * drifts a few units): a kerb stands exactly on a step of the ground, and which side the lookup found would shift it by the step's height */
        double sx = t.x * 12, sz = t.z * 12, h0 = 0;
        int have0 = he_at(&he, c.x + n.x * 20 + sx, c.z + n.z * 20 + sz, &h0);
        int reps = (int)floor((double)FENCE_REACH / (run > 1 ? run : 1));
        for (int rep = 1; rep <= reps; rep++)
            for (int i = 0; i < g2.n; i++) {
                const Face *f = g2.a[i];
                Made mk; mk.nv = f->nv; mk.f = f;
                for (int k = 0; k < f->nv; k++) {
                    double qx = f->p[k].x + n.x * run * rep, qz = f->p[k].z + n.z * run * rep, h1;
                    int have1 = he_at(&he, qx + sx, qz + sz, &h1);
                    mk.p[k].x = rnd(qx); mk.p[k].z = rnd(qz);
                    mk.p[k].y = have0 && have1 ? rnd(f->p[k].y + (h1 - h0)) : f->p[k].y;
                }
                PUSH(made, mk);
            }
    }
}

/* a copy of the polygon at (x, z), moved by (dx, dz): fills a hole the original has (under a bridge, seen only from some angles) */
static void copies(const MgModel *m, const Opts *o) {
    for (int c = 0; c < o->ncopy; c++) {
        int best = -1; double bd = 1e30;
        for (int i = 0; i < m->npoly; i++) {
            const MgPoly *q = &m->poly[i];
            if (!q->tex) continue;
            double cx = 0, cz = 0;
            for (int k = 0; k < q->nv; k++) { cx += m->vert[q->vi[k]][0]; cz += m->vert[q->vi[k]][2]; }
            cx = cx / q->nv - o->copy[c][0]; cz = cz / q->nv - o->copy[c][1];
            double d = cx * cx + cz * cz;
            if (d < bd) { bd = d; best = i; }
        }
        if (best < 0 || bd > 25.0 * 25.0) continue;                 /* not in this variant of the area */
        const MgPoly *q = &m->poly[best];
        P3 pts[4];
        for (int k = 0; k < q->nv; k++) { pts[k].x = m->vert[q->vi[k]][0] + o->copy[c][2]; pts[k].y = m->vert[q->vi[k]][1]; pts[k].z = m->vert[q->vi[k]][2] + o->copy[c][3]; }
        static const int order4[4] = {0, 1, 3, 2}, order3[4] = {0, 1, 2, 0};
        const int *order = q->nv == 4 ? order4 : order3;
        static const int tr4[2][3] = {{0, 1, 2}, {0, 2, 3}};
        for (int t = 0; t < (q->nv == 4 ? 2 : 1); t++) {
            Tri f; memset(&f, 0, sizeof f);
            f.hdr = 0x35u << 24 | 1u << 16 | (q->hdr & 0xFFFFu) | ((q->hdr >> 24 & 2u) << 24);
            for (int k = 0; k < 3; k++) {
                int cc = order[tr4[t][k]];
                f.v[k] = vid(pts[cc]);
                f.uv[k][0] = q->uv[cc][0]; f.uv[k][1] = q->uv[cc][1];
                for (int a = 0; a < 3; a++) f.rgb[k][a] = q->col[q->ncol == 1 ? 0 : cc][a];
            }
            f.tsb = q->tsb; f.cba = q->cba;
            PUSH(outf, f);
        }
    }
}

/* the made fence faces (and the stretches carried on) as triangles */
static void add_made(void) {
    for (int i = 0; i < made.n; i++) {
        const Made *mk = &made.a[i];
        const Face *f = mk->f;
        P3 lp[4]; int luv[4][2], lrgb[4][3];
        for (int k = 0; k < f->nv; k++) { lp[k] = mk->p[f->loop[k]]; memcpy(luv[k], f->uv[f->loop[k]], 8); memcpy(lrgb[k], f->rgb[f->loop[k]], 12); }
        static const int tr4[2][3] = {{0, 1, 2}, {0, 2, 3}};
        for (int t = 0; t < (f->nv == 4 ? 2 : 1); t++) {
            Tri g; memset(&g, 0, sizeof g);
            g.hdr = 0x35u << 24 | 1u << 16 | (f->hdr & 0xFFFFu) | ((f->hdr >> 24 & 2u) << 24);
            for (int k = 0; k < 3; k++) { int s = tr4[t][k]; g.v[k] = vid(lp[s]); memcpy(g.uv[k], luv[s], 8); memcpy(g.rgb[k], lrgb[s], 12); }
            g.tsb = f->tsb; g.cba = f->cba;
            PUSH(outf, g);
        }
    }
}

/* a triangle whose texels (over its own uv area) are `limit` or more black or transparent gets the texture and colours of the
 * nearest triangle that is not (a cave-dark rock face: seen at the edge a black triangle) */
static void retexture_black(double limit) {
    if (!texfn || !outf.n) return;
    char *black = ar((size_t)outf.n);
    int nblack = 0;
    for (int i = 0; i < outf.n; i++) {
        const Tri *f = &outf.a[i];
        const uint16_t *im = texfn(f->tsb & 0x1FF, f->cba, texuser);
        double x0 = f->uv[0][0], y0 = f->uv[0][1], x1 = f->uv[1][0], y1 = f->uv[1][1], x2 = f->uv[2][0], y2 = f->uv[2][1];
        double den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2);
        if (!im || den == 0) continue;
        int xa = (int)fmin(x0, fmin(x1, x2)), xb = (int)fmax(x0, fmax(x1, x2)), ya = (int)fmin(y0, fmin(y1, y2)), yb = (int)fmax(y0, fmax(y1, y2));
        int n = 0, bl = 0;
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                double l0 = ((y1 - y2) * (x - x2) + (x2 - x1) * (y - y2)) / den, l1 = ((y2 - y0) * (x - x2) + (x0 - x2) * (y - y2)) / den;
                if (!(l0 >= -0.01 && l1 >= -0.01 && l0 + l1 <= 1.01 && x < 256 && y < 256)) continue;
                n++;
                if (!(im[y * 256 + x] & 0x7FFF)) bl++;           /* transparent, or no red, green, blue */
            }
        if (n && (double)bl / n >= limit) { black[i] = 1; nblack++; }
    }
    if (!nblack) return;
    double *cen = ar(sizeof(double) * 3 * (size_t)outf.n);
    for (int i = 0; i < outf.n; i++)
        for (int a = 0; a < 3; a++) {
            double s = 0;
            for (int k = 0; k < 3; k++) { const P3 *p = &verts.a[outf.a[i].v[k]]; s += a == 0 ? p->x : a == 1 ? p->y : p->z; }
            cen[3 * i + a] = s / 3;
        }
    for (int i = 0; i < outf.n; i++) {
        if (!black[i]) continue;
        int bi = -1; double bd = 0;
        for (int j = 0; j < outf.n; j++) {
            if (black[j]) continue;
            double d = 0;
            for (int a = 0; a < 3; a++) { double t = cen[3 * j + a] - cen[3 * i + a]; d += t * t; }
            if (bi < 0 || d < bd) { bi = j; bd = d; }
        }
        if (bi >= 0) {
            Tri *f = &outf.a[i]; const Tri *g = &outf.a[bi];
            f->tsb = g->tsb; f->cba = g->cba; memcpy(f->uv, g->uv, sizeof f->uv); memcpy(f->rgb, g->rgb, sizeof f->rgb);
        }
    }
}

/* ---- the summit's far hills: a straight, tiling backdrop wall (the polygons of one texture page in the model's first parts) that
 * the original ends too soon for a wide view. Each end is repeated once, the last `period` columns again beyond it, which continues
 * the picture seamlessly; `sink` rows more under the lowest row (its last row of texels, darker each) fill what a wide view sees under it. */
static int dcmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static int icmp(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return x < y ? -1 : x > y; }

static void bd_add(const XPoly *p, int dx, int dy, int sink) {
    P3 pts[4]; int uv[4][2], rgb[4][3];
    for (int k = 0; k < p->p.nv; k++) {
        pts[k] = p->pt[k]; pts[k].x += dx; pts[k].y += dy; pts[k].z += dx;
        uv[k][0] = p->p.uv[k][0]; uv[k][1] = sink ? 127 : p->p.uv[k][1];
        double f = 1.0; for (int s = 0; s < sink; s++) f *= 0.7;
        for (int a = 0; a < 3; a++) rgb[k][a] = (int)(p->p.col[p->p.ncol == 1 ? 0 : k][a] * f);
    }
    static const int order4[4] = {0, 1, 3, 2}, order3[4] = {0, 1, 2, 0}, tr4[2][3] = {{0, 1, 2}, {0, 2, 3}};
    const int *order = p->p.nv == 4 ? order4 : order3;
    for (int t = 0; t < (p->p.nv == 4 ? 2 : 1); t++) {
        Tri f; memset(&f, 0, sizeof f);
        f.hdr = 0x35u << 24 | 1u << 16 | (p->p.hdr & 0xFFFFu) | ((p->p.hdr >> 24 & 2u) << 24);
        for (int k = 0; k < 3; k++) { int c = order[tr4[t][k]]; f.v[k] = vid(pts[c]); memcpy(f.uv[k], uv[c], 8); memcpy(f.rgb[k], rgb[c], 12); }
        f.tsb = p->p.tsb; f.cba = p->p.cba;
        PUSH(outf, f);
    }
}

static int backdrop(const Opts *o) {
    const int period = 10, sink = 2;
    LIST(int) wall = {0};
    for (int i = 0; i < xp.n; i++) if (xp.a[i].p.tsb == o->bd_tsb && xp.a[i].obj < o->bd_obj_max) PUSH(wall, i);
    if (wall.n < 2) return 0;
    double *mid = ar(sizeof(double) * (size_t)wall.n), *mids = ar(sizeof(double) * (size_t)wall.n);
    for (int i = 0; i < wall.n; i++) {
        const XPoly *p = &xp.a[wall.a[i]];
        double s = 0; for (int k = 0; k < p->p.nv; k++) s += p->pt[k].x + p->pt[k].z;
        mid[i] = s / p->p.nv; mids[i] = mid[i];
    }
    qsort(mids, (size_t)wall.n, sizeof(double), dcmp);
    double *gaps = ar(sizeof(double) * (size_t)wall.n); int ng = 0;
    for (int i = 0; i + 1 < wall.n; i++) if (mids[i + 1] - mids[i] > 300) gaps[ng++] = mids[i + 1] - mids[i];
    if (!ng) return 0;
    qsort(gaps, (size_t)ng, sizeof(double), dcmp);
    double span = period * gaps[ng / 2] - 300;
    /* along x + z by the period's length, less a hair: the copy overlaps the wall instead of leaving a gap */
    typedef struct { int y; LIST(int) xz; } Row;
    LIST(Row) rows = {0};
    for (int i = 0; i < wall.n; i++) {
        const XPoly *p = &xp.a[wall.a[i]];
        double sy = 0; int mx = -(1 << 30);
        for (int k = 0; k < p->p.nv; k++) { sy += p->pt[k].y; if (p->pt[k].x + p->pt[k].z > mx) mx = p->pt[k].x + p->pt[k].z; }
        int y = rnd(sy / p->p.nv), r = 0;
        while (r < rows.n && rows.a[r].y != y) r++;
        if (r == rows.n) { Row nr; memset(&nr, 0, sizeof nr); nr.y = y; PUSH(rows, nr); }
        PUSH(rows.a[r].xz, mx);
    }
    int shift = 1 << 30;
    for (int r = 0; r < rows.n; r++) {
        if (rows.a[r].xz.n <= period) return 0;
        qsort(rows.a[r].xz.a, (size_t)rows.a[r].xz.n, sizeof(int), icmp);
        int d = rows.a[r].xz.a[rows.a[r].xz.n - 1] - rows.a[r].xz.a[rows.a[r].xz.n - 1 - period];
        if (d < shift) shift = d;
    }
    shift = floor_div(shift - 2, 2);
    int low = -(1 << 30), high = -(1 << 30);
    for (int i = 0; i < wall.n; i++) {
        const XPoly *p = &xp.a[wall.a[i]];
        int y0 = p->pt[0].y, y1 = y0;
        for (int k = 1; k < p->p.nv; k++) { if (p->pt[k].y < y0) y0 = p->pt[k].y; if (p->pt[k].y > y1) y1 = p->pt[k].y; }
        if (y0 > low) low = y0;
        if (y1 > high) high = y1;
    }
    int row_h = high - low;
    LIST(int) beyond = {0}, bdx = {0};
    for (int i = 0; i < wall.n; i++) if (mids[wall.n - 1] - mid[i] < span) { PUSH(beyond, wall.a[i]); PUSH(bdx, shift); }
    for (int i = 0; i < wall.n; i++) if (mid[i] - mids[0] < span) { PUSH(beyond, wall.a[i]); PUSH(bdx, -shift); }
    for (int i = 0; i < beyond.n; i++) bd_add(&xp.a[beyond.a[i]], bdx.a[i], 0, 0);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < (pass ? beyond.n : wall.n); i++) {
            const XPoly *p = &xp.a[pass ? beyond.a[i] : wall.a[i]];
            int dx = pass ? bdx.a[i] : 0, y0 = p->pt[0].y;
            for (int k = 1; k < p->p.nv; k++) if (p->pt[k].y < y0) y0 = p->pt[k].y;
            if (y0 == low) for (int r = 1; r <= sink; r++) bd_add(p, dx, row_h * r, r);
        }
    return 1;
}

/* ---- the whole: the model in, the extension out ---- */
void mg_free(Ext *e) { free(e->vert); free(e->poly); memset(e, 0, sizeof *e); }

void mg_box(ExtPoly *q, const int16_t (*vert)[3]) {
    q->box[0] = q->box[2] = q->box[4] = 99999;
    q->box[1] = q->box[3] = q->box[5] = -99999;
    for (int k = 0; k < q->nv; k++)
        for (int a = 0; a < 3; a++) {
            int c = vert[q->v[k]][a];
            if (c < q->box[2 * a]) q->box[2 * a] = c;
            if (c > q->box[2 * a + 1]) q->box[2 * a + 1] = c;
        }
}

static void reset(void) {
    memset(&xp, 0, sizeof xp); memset(&faces, 0, sizeof faces); memset(&steep, 0, sizeof steep); memset(&gnd, 0, sizeof gnd);
    memset(&outf, 0, sizeof outf); memset(&verts, 0, sizeof verts); memset(&edges0, 0, sizeof edges0); memset(&made, 0, sizeof made);
    vmap = NULL;
}

int mg_generate(const MgModel *m, int kind, uint32_t hash, MgTexFn tex, void *user, Ext *res) {
    (void)hash;
    memset(res, 0, sizeof *res);
    int rc = 0, jr;
    reset();
    texfn = tex; texuser = user;
    if ((jr = setjmp(bail)) != 0) { ar_free(); reset(); return 0; }
    Opts o; opts_for(kind, &o);
    vcap = 1 << 18;
    vmap = ar(sizeof(int) * (size_t)vcap);
    load(m, &o);
    if (o.bd_tsb) {
        rc = backdrop(&o);
    } else {
        classify(&o);
        drop_covered();
        rc = build(&o);
        if (rc) {
            copies(m, &o);
            fences(&o);
            for (int i = 0; i < faces.n; i++) if (faces.a[i].xcopy) { Made mk; mk.nv = faces.a[i].nv; mk.f = &faces.a[i]; memcpy(mk.p, faces.a[i].p, sizeof mk.p); PUSH(made, mk); }
            for (int i = 0; i < steep.n; i++) if (steep.a[i].xcopy) { Made mk; mk.nv = steep.a[i].nv; mk.f = &steep.a[i]; memcpy(mk.p, steep.a[i].p, sizeof mk.p); PUSH(made, mk); }
            add_made();
            if (o.black_max > 0) retexture_black(o.black_max);
        }
    }
    if (rc && outf.n > 0 && outf.n <= MG_MAX_POLYS) {
        res->vert = malloc(sizeof *res->vert * (size_t)(verts.n + 1));
        res->poly = malloc(sizeof *res->poly * (size_t)(outf.n + 1));
        if (res->vert && res->poly) {
            for (int i = 0; i < verts.n; i++) { res->vert[i][0] = (int16_t)clampi(verts.a[i].x, -32768, 32767); res->vert[i][1] = (int16_t)clampi(verts.a[i].y, -32768, 32767); res->vert[i][2] = (int16_t)clampi(verts.a[i].z, -32768, 32767); }
            for (int i = 0; i < outf.n; i++) {
                const Tri *f = &outf.a[i];
                ExtPoly *q = &res->poly[i];
                memset(q, 0, sizeof *q);
                q->hdr = f->hdr; q->nv = 3; q->tsb = (uint16_t)f->tsb; q->cba = (uint16_t)f->cba;
                for (int k = 0; k < 3; k++) {
                    q->v[k] = (uint16_t)f->v[k];
                    q->uv[k][0] = (uint8_t)clampi(f->uv[k][0], 0, 255); q->uv[k][1] = (uint8_t)clampi(f->uv[k][1], 0, 255);
                    for (int a = 0; a < 3; a++) q->rgb[k][a] = (uint8_t)clampi(f->rgb[k][a], 0, 255);
                }
                mg_box(q, res->vert);
            }
            res->nverts = verts.n; res->npolys = outf.n;
        } else { mg_free(res); rc = 0; }
    } else rc = 0;
    ar_free();
    reset();
    return rc;
}

/* ---- the .hmx file: "HMX1", u32 hash, u32 nverts, u32 npolys, nverts x {i16 x, y, z, 0}, npolys x 40 bytes (u32 header, u16 v[4],
 * u8 uv[4][2], u16 tsb, u16 cba, u8 rgb[4][3], u8 nv, 3 pad), little endian ---- */
static void w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *p, uint32_t v) { w16(p, v & 0xFFFF); w16(p + 2, v >> 16); }
static unsigned r16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return r16(p) | (uint32_t)r16(p + 2) << 16; }

int mg_pack(const Ext *e, uint32_t hash, uint8_t **bytes, size_t *size) {
    size_t n = 16 + 8 * (size_t)e->nverts + 40 * (size_t)e->npolys;
    uint8_t *b = calloc(1, n);
    if (!b) return 0;
    memcpy(b, "HMX1", 4); w32(b + 4, hash); w32(b + 8, (uint32_t)e->nverts); w32(b + 12, (uint32_t)e->npolys);
    for (int i = 0; i < e->nverts; i++) for (int a = 0; a < 3; a++) w16(b + 16 + 8 * i + 2 * a, (uint16_t)e->vert[i][a]);
    for (int i = 0; i < e->npolys; i++) {
        const ExtPoly *q = &e->poly[i];
        uint8_t *p = b + 16 + 8 * (size_t)e->nverts + 40 * (size_t)i;
        w32(p, q->hdr);
        for (int k = 0; k < 4; k++) { w16(p + 4 + 2 * k, q->v[k]); p[12 + 2 * k] = q->uv[k][0]; p[13 + 2 * k] = q->uv[k][1]; }
        w16(p + 20, q->tsb); w16(p + 22, q->cba);
        memcpy(p + 24, q->rgb, 12);
        p[36] = q->nv;
    }
    *bytes = b; *size = n;
    return 1;
}

int mg_unpack(const uint8_t *b, size_t size, uint32_t hash, Ext *e) {
    memset(e, 0, sizeof *e);
    if (size < 16 || memcmp(b, "HMX1", 4) || r32(b + 4) != hash) return 0;
    uint32_t nv = r32(b + 8), np = r32(b + 12);
    if (nv > 65536 || np > 65536 || size < 16 + 8 * (size_t)nv + 40 * (size_t)np) return 0;
    e->vert = malloc(sizeof *e->vert * (size_t)(nv + 1));
    e->poly = malloc(sizeof *e->poly * (size_t)(np + 1));
    int ok = e->vert && e->poly;
    for (uint32_t i = 0; ok && i < nv; i++) for (int a = 0; a < 3; a++) e->vert[i][a] = (int16_t)r16(b + 16 + 8 * i + 2 * a);
    for (uint32_t i = 0; ok && i < np; i++) {
        const uint8_t *p = b + 16 + 8 * (size_t)nv + 40 * (size_t)i;
        ExtPoly *q = &e->poly[i];
        memset(q, 0, sizeof *q);
        q->hdr = r32(p);
        for (int k = 0; k < 4; k++) { q->v[k] = (uint16_t)r16(p + 4 + 2 * k); q->uv[k][0] = p[12 + 2 * k]; q->uv[k][1] = p[13 + 2 * k]; }
        q->tsb = (uint16_t)r16(p + 20); q->cba = (uint16_t)r16(p + 22);
        memcpy(q->rgb, p + 24, 12);
        q->nv = p[36];
        if (q->nv != 3 && q->nv != 4) { ok = 0; break; }
        for (int k = 0; k < q->nv; k++) if (q->v[k] >= nv) ok = 0;
        if (ok) mg_box(q, e->vert);
    }
    if (!ok) { mg_free(e); return 0; }
    e->nverts = (int)nv; e->npolys = (int)np;
    return 1;
}

/* ---- patches: <hash>.hmxp, the hand-made fixes to a generated extension, as deltas only (no polygon or texture of the
 * game is in one). Text, one record a line, '#' starts a comment:
 *   HMXP1 <hash, 8 hex digits>                                  first line
 *   M x y z  X Y Z          the vertex at (x, y, z) goes to (X, Y, Z) (every vertex of the generated extension there)
 *   U cx cy cz  vx vy vz  u v   the polygon whose middle is at (cx, cy, cz): its corner at (vx, vy, vz) reads (u, v)
 *   R cx cy cz  nv          the polygon with nv corners whose middle is at (cx, cy, cz) is left out
 *   A hdr tsb cba nv  x y z u v r g b  (nv times)   a polygon is added (hdr, tsb, cba in hex or decimal)
 * Places are where the generated extension has them, not numbers in its lists, so a patch still fits when the order of
 * the generator's polygons changes; a place with nothing within PATCH_NEAR of it is skipped (and counted off). Records are
 * found against the extension as generated, then applied: moves, UVs, removals, additions. A file that is not a patch for
 * this area, or has a line that does not parse, changes nothing. */
#define PATCH_NEAR 24
#define PATCH_MAX 100000

typedef struct { char op; int a[8]; uint32_t hdr; int tsb, cba, nv; int p[4][5]; int rgb[4][3]; } PRec;

static int parse_ints(char **s, int *v, int n) {
    for (int i = 0; i < n; i++) {
        char *e;
        long x = strtol(*s, &e, 10);
        if (e == *s) return 0;
        v[i] = (int)x; *s = e;
    }
    return 1;
}

static int parse_rec(char *line, PRec *r) {
    while (*line == ' ' || *line == '\t') line++;
    memset(r, 0, sizeof *r);
    r->op = *line;
    char *s = line + 1;
    switch (r->op) {
    case 'M': return parse_ints(&s, r->a, 6);
    case 'U': return parse_ints(&s, r->a, 8) && r->a[6] >= 0 && r->a[6] < 256 && r->a[7] >= 0 && r->a[7] < 256;
    case 'R': return parse_ints(&s, r->a, 4) && (r->a[3] == 3 || r->a[3] == 4);
    case 'A': {
        char *e;
        r->hdr = (uint32_t)strtoul(s, &e, 0); if (e == s) return 0; s = e;
        long t = strtol(s, &e, 0); if (e == s) return 0; r->tsb = (int)t; s = e;
        t = strtol(s, &e, 0); if (e == s) return 0; r->cba = (int)t; s = e;
        if (!parse_ints(&s, &r->nv, 1) || (r->nv != 3 && r->nv != 4)) return 0;
        for (int k = 0; k < r->nv; k++) {
            if (!parse_ints(&s, r->p[k], 5) || !parse_ints(&s, r->rgb[k], 3)) return 0;
            if (r->p[k][3] < 0 || r->p[k][3] > 255 || r->p[k][4] < 0 || r->p[k][4] > 255) return 0;
            for (int a = 0; a < 3; a++) if (r->rgb[k][a] < 0 || r->rgb[k][a] > 255) return 0;
            for (int a = 0; a < 3; a++) if (r->p[k][a] < -32768 || r->p[k][a] > 32767) return 0;
        }
        return 1;
    }
    }
    return 0;
}

static int64_t d2(const int16_t *p, int x, int y, int z) {
    int64_t dx = p[0] - x, dy = p[1] - y, dz = p[2] - z;
    return dx * dx + dy * dy + dz * dz;
}

static void centre(const Ext *e, const ExtPoly *q, int c[3]) {
    for (int a = 0; a < 3; a++) {
        int s = 0;
        for (int k = 0; k < q->nv; k++) s += e->vert[q->v[k]][a];
        c[a] = (int)lrint((double)s / q->nv);
    }
}

/* the polygon whose middle is nearest (cx, cy, cz) within PATCH_NEAR (nv 0: of any size), lowest number on a tie; -1 if none */
static int near_poly(const Ext *e, int cx, int cy, int cz, int nv) {
    int best = -1;
    int64_t bd = (int64_t)PATCH_NEAR * PATCH_NEAR + 1;
    for (int i = 0; i < e->npolys; i++) {
        const ExtPoly *q = &e->poly[i];
        if (nv && q->nv != nv) continue;
        int c[3];
        centre(e, q, c);
        int16_t p[3] = {(int16_t)c[0], (int16_t)c[1], (int16_t)c[2]};
        int64_t d = d2(p, cx, cy, cz);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

int mg_patch_apply(Ext *e, const uint8_t *bytes, size_t size, uint32_t hash, MgPatchStats *st) {
    MgPatchStats z = {0, 0, 0, 0, 0}, *s = st ? st : &z;
    *s = z;
    if (!e || !bytes || size < 15 || size > (16u << 20)) return 0;
    char *text = malloc(size + 1);
    PRec *rec = malloc(sizeof *rec * PATCH_MAX);
    if (!text || !rec) { free(text); free(rec); return 0; }
    memcpy(text, bytes, size); text[size] = 0;
    int nr = 0, ok = 1, head = 0;
    char *save = NULL;
    for (char *line = strtok_r(text, "\r\n", &save); line && ok; line = strtok_r(NULL, "\r\n", &save)) {
        char *h = strchr(line, '#');
        if (h) *h = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (!*line) continue;
        if (!head) {
            unsigned long hv;
            ok = !strncmp(line, "HMXP1", 5) && sscanf(line + 5, " %lx", &hv) == 1 && (uint32_t)hv == hash;
            head = 1;
            continue;
        }
        if (nr >= PATCH_MAX || !parse_rec(line, &rec[nr])) { ok = 0; break; }
        nr++;
    }
    free(text);
    if (!ok || !head) { free(rec); return 0; }

    /* found against the extension as generated */
    int *poly_of = malloc(sizeof(int) * (size_t)(nr + 1)), *corner_of = malloc(sizeof(int) * (size_t)(nr + 1));
    char *removed = calloc((size_t)e->npolys + 1, 1);
    if (!poly_of || !corner_of || !removed) { free(poly_of); free(corner_of); free(removed); free(rec); return 0; }
    for (int i = 0; i < nr; i++) {
        PRec *r = &rec[i];
        poly_of[i] = corner_of[i] = -1;
        if (r->op == 'U' || r->op == 'R') {
            int pi = near_poly(e, r->a[0], r->a[1], r->a[2], r->op == 'R' ? r->a[3] : 0);
            poly_of[i] = pi;
            if (pi >= 0 && r->op == 'U') {
                const ExtPoly *q = &e->poly[pi];
                int64_t bd = (int64_t)PATCH_NEAR * PATCH_NEAR + 1;
                for (int k = 0; k < q->nv; k++) { int64_t d = d2(e->vert[q->v[k]], r->a[3], r->a[4], r->a[5]); if (d < bd) { bd = d; corner_of[i] = k; } }
                if (corner_of[i] < 0) poly_of[i] = -1;
            }
        }
    }
    /* moves: every vertex at the place of the nearest one */
    int16_t (*oldv)[3] = malloc(sizeof *oldv * (size_t)(e->nverts + 1));
    if (!oldv) { free(poly_of); free(corner_of); free(removed); free(rec); return 0; }
    memcpy(oldv, e->vert, sizeof *oldv * (size_t)e->nverts);
    for (int i = 0; i < nr; i++) {
        if (rec[i].op != 'M') continue;
        int best = -1;
        int64_t bd = (int64_t)PATCH_NEAR * PATCH_NEAR + 1;
        for (int v = 0; v < e->nverts; v++) { int64_t d = d2(oldv[v], rec[i].a[0], rec[i].a[1], rec[i].a[2]); if (d < bd) { bd = d; best = v; } }
        if (best < 0) continue;
        int16_t at[3] = {oldv[best][0], oldv[best][1], oldv[best][2]};
        for (int v = 0; v < e->nverts; v++)
            if (oldv[v][0] == at[0] && oldv[v][1] == at[1] && oldv[v][2] == at[2])
                for (int a = 0; a < 3; a++) e->vert[v][a] = (int16_t)clampi(rec[i].a[3 + a], -32768, 32767);
        s->moved++;
    }
    free(oldv);
    for (int i = 0; i < nr; i++) {
        if (poly_of[i] < 0) continue;
        if (rec[i].op == 'U') { ExtPoly *q = &e->poly[poly_of[i]]; q->uv[corner_of[i]][0] = (uint8_t)rec[i].a[6]; q->uv[corner_of[i]][1] = (uint8_t)rec[i].a[7]; s->uvs++; }
        else if (rec[i].op == 'R' && !removed[poly_of[i]]) { removed[poly_of[i]] = 1; s->removed++; }
    }
    /* additions: vertices at a place the extension has are reused */
    int nadd = 0, orig = e->npolys;
    for (int i = 0; i < nr; i++) nadd += rec[i].op == 'A';
    if (nadd) {
        int16_t (*nv)[3] = realloc(e->vert, sizeof *nv * (size_t)(e->nverts + 4 * nadd + 1));
        ExtPoly *np = realloc(e->poly, sizeof *np * (size_t)(e->npolys + nadd + 1));
        if (nv) e->vert = nv;
        if (np) e->poly = np;
        if (nv && np) {
            for (int i = 0; i < nr; i++) {
                const PRec *r = &rec[i];
                if (r->op != 'A' || e->npolys - s->removed + 1 > MG_MAX_POLYS || e->nverts + r->nv > 65535) continue;
                ExtPoly *q = &e->poly[e->npolys];
                memset(q, 0, sizeof *q);
                q->hdr = r->hdr; q->tsb = (uint16_t)r->tsb; q->cba = (uint16_t)r->cba; q->nv = (uint8_t)r->nv;
                for (int k = 0; k < r->nv; k++) {
                    int v = 0;
                    while (v < e->nverts && !(e->vert[v][0] == r->p[k][0] && e->vert[v][1] == r->p[k][1] && e->vert[v][2] == r->p[k][2])) v++;
                    if (v == e->nverts) { e->vert[v][0] = (int16_t)r->p[k][0]; e->vert[v][1] = (int16_t)r->p[k][1]; e->vert[v][2] = (int16_t)r->p[k][2]; e->nverts++; }
                    q->v[k] = (uint16_t)v;
                    q->uv[k][0] = (uint8_t)r->p[k][3]; q->uv[k][1] = (uint8_t)r->p[k][4];
                    for (int a = 0; a < 3; a++) q->rgb[k][a] = (uint8_t)r->rgb[k][a];
                }
                e->npolys++;
                s->added++;
            }
        }
    }
    /* left-out polygons go, the rest keep their order; every box from the (moved) vertices */
    int n = 0;
    for (int i = 0; i < e->npolys; i++) {
        if (i < orig && removed[i]) continue;
        if (n != i) e->poly[n] = e->poly[i];
        mg_box(&e->poly[n], e->vert);
        n++;
    }
    e->npolys = n;
    s->ok = 1;
    free(poly_of); free(corner_of); free(removed); free(rec);
    return 1;
}

/* ---- the check: a made-up extension (a 3 x 3 grid of vertices, 4 quads), no game data ---- */
static int fixture(Ext *e) {
    memset(e, 0, sizeof *e);
    e->vert = malloc(sizeof *e->vert * 9); e->poly = malloc(sizeof *e->poly * 4);
    if (!e->vert || !e->poly) return 0;
    for (int i = 0; i < 9; i++) { e->vert[i][0] = (int16_t)(i % 3 * 100); e->vert[i][1] = 0; e->vert[i][2] = (int16_t)(i / 3 * 100); }
    for (int i = 0; i < 4; i++) {
        int r = i / 2, c = i % 2;
        ExtPoly *q = &e->poly[i];
        memset(q, 0, sizeof *q);
        q->hdr = 0x3D010000u; q->nv = 4; q->tsb = 5; q->cba = 100;
        q->v[0] = (uint16_t)(r * 3 + c); q->v[1] = (uint16_t)(r * 3 + c + 1); q->v[2] = (uint16_t)((r + 1) * 3 + c); q->v[3] = (uint16_t)((r + 1) * 3 + c + 1);
        for (int k = 0; k < 4; k++) { q->uv[k][0] = (uint8_t)(c * 10 + k); q->uv[k][1] = (uint8_t)(r * 10 + k); memset(q->rgb[k], 128, 3); }
    }
    e->nverts = 9; e->npolys = 4;
    mg_box(&e->poly[0], e->vert); mg_box(&e->poly[1], e->vert); mg_box(&e->poly[2], e->vert); mg_box(&e->poly[3], e->vert);
    return 1;
}

static int same(const Ext *a, const Ext *b) {
    uint8_t *x = NULL, *y = NULL;
    size_t nx, ny;
    int eq = mg_pack(a, 1, &x, &nx) && mg_pack(b, 1, &y, &ny) && nx == ny && !memcmp(x, y, nx);
    free(x); free(y);
    return eq;
}

static int try_patch(Ext *e, const char *text, uint32_t hash, MgPatchStats *st) {
    return mg_patch_apply(e, (const uint8_t *)text, strlen(text), hash, st);
}

int mg_selfcheck(void) {
    Ext base, e;
    MgPatchStats st;
    int ok = fixture(&base);
    /* a patch of nothing changes nothing; so do one for another area, a damaged one, one with places the area lacks */
    ok = ok && fixture(&e) && try_patch(&e, "HMXP1 000000ab\n# nothing\n", 0xab, &st) && st.ok && same(&e, &base);
    ok = ok && !try_patch(&e, "HMXP1 000000ac\nM 100 0 100 1 2 3\n", 0xab, &st) && same(&e, &base);
    ok = ok && !try_patch(&e, "HMXP1 000000ab\nM 100 0 100 1 2 3\nM 1 2\n", 0xab, &st) && same(&e, &base);
    ok = ok && !try_patch(&e, "garbage\nM 100 0 100 1 2 3\n", 0xab, &st) && !try_patch(&e, "", 0xab, &st) && same(&e, &base);
    ok = ok && try_patch(&e, "HMXP1 000000ab\nM 9000 9000 9000 1 1 1\nU 9000 9000 9000 0 0 0 1 1\nR 9000 9000 9000 4\n", 0xab, &st) && st.moved == 0 && st.uvs == 0 && st.removed == 0 && same(&e, &base);
    /* a moved vertex (the polygons that share it follow, their boxes too), a UV, a polygon left out, one added */
    mg_free(&e);
    ok = ok && fixture(&e) && try_patch(&e, "HMXP1 000000ab\nM 101 1 99 100 -50 100\n", 0xab, &st) && st.moved == 1 && e.npolys == 4
        && e.vert[4][1] == -50 && e.poly[0].box[2] == -50 && e.poly[3].box[2] == -50 && e.poly[0].box[3] == 0 && e.vert[0][1] == 0;
    mg_free(&e);
    ok = ok && fixture(&e) && try_patch(&e, "HMXP1 000000ab\nU 50 0 50  100 0 100  7 9\nR 150 0 150 4\nA 0x3D010000 5 100 3  0 0 0 1 2 10 20 30  100 0 0 3 4 10 20 30  0 0 100 5 6 10 20 30\n", 0xab, &st)
        && st.uvs == 1 && st.removed == 1 && st.added == 1 && e.npolys == 4 && e.nverts == 9
        && e.poly[0].uv[3][0] == 7 && e.poly[0].uv[3][1] == 9 && e.poly[0].uv[0][0] == 0
        && e.poly[3].nv == 3 && e.poly[3].v[0] == 0 && e.poly[3].v[1] == 1 && e.poly[3].v[2] == 3 && e.poly[3].uv[2][0] == 5 && e.poly[3].rgb[1][2] == 30;
    /* the same patch twice gives the same result */
    {
        Ext f;
        const char *p = "HMXP1 000000ab\nM 200 0 200 250 -10 250\nA 0x3D010000 5 100 3  0 0 0 1 2 1 1 1  250 -10 250 3 4 1 1 1  0 0 100 5 6 1 1 1\n";
        mg_free(&e);
        ok = ok && fixture(&e) && fixture(&f) && try_patch(&e, p, 0xab, &st) && try_patch(&f, p, 0xab, &st) && same(&e, &f) && !same(&e, &base);
        mg_free(&f);
    }
    mg_free(&e); mg_free(&base);
    return ok;
}
