/* The extension of an area's ground past its edge, made at run time from the area's own model (mapgen.c),
 * and the patch layer for hand-made fixes (<hash>.hmxp). Nothing here reads game memory: the model comes in
 * as arrays, the extension goes out as the arrays edgefill.c draws, so it can be tested by itself. */
#ifndef MAPGEN_H
#define MAPGEN_H
#include <stddef.h>
#include <stdint.h>

/* a polygon of the area, as the exporter (EF_EXPORT) writes it: vertices by number, UVs, texture page and CLUT,
 * colours (ncol 1: flat, nv: one a corner), the game's header (mode << 24 | flag << 16 | low) */
typedef struct { int obj, nv, tex, ncol, tsb, cba, vi[4], uv[4][2]; uint32_t hdr; uint8_t col[4][3]; } MgPoly;
typedef struct { int16_t (*vert)[3]; int nvert; MgPoly *poly; int npoly; } MgModel;

/* a polygon of the extension (the .hmx file's, plus its box): a gouraud textured triangle or quad */
typedef struct { uint32_t hdr; uint16_t v[4]; uint8_t uv[4][2]; uint16_t tsb, cba; uint8_t rgb[4][3]; uint8_t nv; int box[6]; } ExtPoly;
typedef struct { int16_t (*vert)[3]; ExtPoly *poly; int nverts, npolys; } Ext;

/* the 256 x 256 texels (15-bit, 0 transparent) a texture page + CLUT shows, or NULL: lets two passes look at the
 * pictures (a green strip takes the usual grass, a black triangle a neighbour's texture); skipped without it */
typedef const uint16_t *(*MgTexFn)(int tsb, int cba, void *user);

#define MG_MAX_POLYS 20000     /* more than this and the generator gives up (the caller keeps the procedural copies) */

void mg_free(Ext *e);
void mg_box(ExtPoly *q, const int16_t (*vert)[3]);                       /* its box from its vertices (their numbers must be in range) */
int mg_generate(const MgModel *m, int kind, uint32_t hash, MgTexFn tex, void *user, Ext *out);   /* 1 made; 0 failed (out empty) */

/* the .hmx file's bytes, and back (the format of tools/blender/hmbtn_area.py) */
int mg_pack(const Ext *e, uint32_t hash, uint8_t **bytes, size_t *size);
int mg_unpack(const uint8_t *bytes, size_t size, uint32_t hash, Ext *out);

/* patches (<hash>.hmxp): see mapgen.c. Applied to a generated extension; a patch that does not fit is ignored */
typedef struct { int ok, moved, uvs, removed, added; } MgPatchStats;
int mg_patch_apply(Ext *e, const uint8_t *bytes, size_t size, uint32_t hash, MgPatchStats *st);   /* 1 applied; 0 not (the extension is unchanged) */
int mg_selfcheck(void);                                                  /* 1 if patches apply as written, and a patch of nothing or for another area changes nothing (made-up data only) */
#endif
