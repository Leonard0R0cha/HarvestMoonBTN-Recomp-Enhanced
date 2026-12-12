#!/usr/bin/env python3
"""Builds an area's extension (.hmx) from its EF_EXPORT json: rings of strips carried outward from the ground's
real outer edge, each strip sharing its inner edge's vertices exactly (no seams), with the source face's texture
page, CLUT, colours and mirrored UVs, so roads and banks go on. Needs no Blender (tools/blender/hmbtn_area.py has
the file format), and the result can be imported by hand-editing too: it is only a starting point.

  python tools/blender/gen_extension.py <folder>/<hash>.json <game folder>/textures/maps/<hash>.hmx [--preview p.png]
      [--reach 7000] [--budget 1500]

How: the ground (faces at most 45 degrees steep, nothing lower under their middle) is rasterised into a bucket grid;
an edge used by one ground face is an outer edge when a ray from its middle, outward, leaves the area's box without
meeting ground (holes: houses, ponds, are not). Per ring each outer-edge vertex moves outward along the mean of
its edges' normals (mitred, clamped), by the width the strip has (the source face's depth the first ring, then
growing), so neighbouring strips share their outer vertices and corners close by themselves. The height goes on with
the slope across the edge (clamped, fading ring by ring). The next ring is built on the strips' outer edges."""
import argparse
import json
import math
import os
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hmbtn_area as hm  # noqa: E402

BUCKET = 400
RISE_MAX = 100         # carried ground rises at most this far above y=0 (y is down), unless its source already does: a slope that goes on would stick up
SLOPE_MAX = 0.3        # |dy / dxz| the height may go on at
MITER_MAX = 1.8
W_MIN, W_MAX = 160, 800
GROW = 1.3
KEEP_RINGS = 4         # the first rings keep the source face's width: the texture keeps its scale where it is seen close
SMOOTH = 2


def sub(a, b): return (a[0] - b[0], a[1] - b[1])
def dot(a, b): return a[0] * b[0] + a[1] * b[1]
def norm(a):
    n = math.hypot(a[0], a[1])
    return (a[0] / n, a[1] / n) if n > 1e-9 else (0.0, 0.0)


def tri_area(uv):
    (ax, ay), (bx, by), (cx, cy) = uv
    return abs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay))


def affine(pts, uv):
    """the map (x, z) -> (u, v) through three corners, or None"""
    (x0, _, z0), (x1, _, z1), (x2, _, z2) = pts
    det = (x1 - x0) * (z2 - z0) - (x2 - x0) * (z1 - z0)
    if det == 0:
        return None
    def solve(f0, f1, f2):
        a = ((f1 - f0) * (z2 - z0) - (f2 - f0) * (z1 - z0)) / det
        b = ((x1 - x0) * (f2 - f0) - (x2 - x0) * (f1 - f0)) / det
        return a, b, f0 - a * x0 - b * z0
    return solve(uv[0][0], uv[1][0], uv[2][0]), solve(uv[0][1], uv[1][1], uv[2][1])


def repair_quad(corner):
    """corner: [(xyz, uv, rgb)] x4 in loop order (split 0 1 2 / 0 2 3). A triangle with no UV area gets its free corner's
    UV from the map of the other triangle (the texture goes on over it); the pair's shared corners stay"""
    cs = [list(c) for c in corner]
    for bad, good, free in (((0, 1, 2), (0, 2, 3), 1), ((0, 2, 3), (0, 1, 2), 3)):
        if tri_area([cs[k][1] for k in bad]) < 40 and tri_area([cs[k][1] for k in good]) >= 40:
            m = affine([cs[k][0] for k in good], [cs[k][1] for k in good])
            if m:
                x, _, z = cs[free][0]
                cs[free][1] = tuple(max(0, min(255, round(a * x + b * z + c))) for a, b, c in m)
    return [tuple(c) for c in cs]


def fix_uvs(uv):
    """UVs of one triangle (game order). Corners whose UVs are in a line (a source face with two equal UVs along the
    edge) would draw nothing, or a streak of one texel row: such a triangle gets a small square of the texture where
    its UVs were (its colour, no pattern)"""
    (ax, ay), (bx, by), (cx, cy) = uv[:3]
    if abs((bx - ax) * (cy - ay) - (cx - ax) * (by - ay)) >= 40:
        return [tuple(u) for u in uv]
    mx, my = (ax + bx + cx) // 3, (ay + by + cy) // 3
    mx, my = max(8, min(247, mx)), max(8, min(247, my))
    return [(mx - 6, my - 6), (mx + 6, my - 6), (mx, my + 6)][:len(uv)]


def area2(pts):
    return sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1] for i in range(len(pts)))


def point_in(pt, poly):
    x, y = pt
    inside = False
    for i in range(len(poly)):
        (x1, y1), (x2, y2) = poly[i], poly[(i + 1) % len(poly)]
        if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
            inside = not inside
    return inside


class Grid:
    """polygons (lists of xz points) in buckets, for 'is this point on ground'"""
    def __init__(self):
        self.b = defaultdict(list)

    def add(self, poly):
        xs = [p[0] for p in poly]; zs = [p[1] for p in poly]
        for i in range(int(min(xs)) // BUCKET, int(max(xs)) // BUCKET + 1):
            for j in range(int(min(zs)) // BUCKET, int(max(zs)) // BUCKET + 1):
                self.b[(i, j)].append(poly)

    def hit(self, pt):
        for poly in self.b.get((int(pt[0] // BUCKET), int(pt[1] // BUCKET)), ()):
            if point_in(pt, poly):
                return True
        return False


GROUND_SLOPE = 0.7     # a face is ground when its normal's y is at least this share of its length (0.7: up to 45 degrees);
                       # lower: a face of that steepness still counts when its texture is one the flat ground uses (a rock face does not)
GROUND_SHARE = 0.7
TEX_RULE = False       # --ground-tex: the lower threshold only for faces whose texture the flat ground uses
SLIVER = 0            # --sliver K: a ring face whose longest edge squared is over K times its area is dropped (a spike over a rock face)
EXTRUDE = []           # --extrude: [(x0, x1, z0, z1, dx, dz, n)]
SKIP_TEX = set()       # --skip-tex: {(tsb, cba)} whose polygons the carried ground leaves out
FOLD_WALLS = False     # --fold-walls: a ring face over a steep face's footprint (a rock slope) is dropped too
WALL_NEAR = 0          # --wall-skip N: no ground carried outward from an edge with a steep face this near (xz) outside


def load(path):
    d = json.load(open(path))
    V = [tuple(v) for v in d["vertices"]]
    # a stretch the original cuts off (a cliff stair that just stops at the map's edge): the polygons in a box, again and
    # again shifted, as one more stretch of the same
    for x0, x1, z0, z1, dx, dz, n in EXTRUDE:
        src = [q for q in d["polys"] if "uv" in q and x0 <= sum(V[i][0] for i in q["v"]) / len(q["v"]) < x1
               and z0 <= sum(V[i][2] for i in q["v"]) / len(q["v"]) < z1]
        for k in range(1, n + 1):
            for q in src:
                c = dict(q)
                c["xcopy"] = True
                c["v"] = []
                for i in q["v"]:
                    V.append((V[i][0] + dx * k, V[i][1], V[i][2] + dz * k))
                    c["v"].append(len(V) - 1)
                d["polys"].append(c)
    faces, steep, rows = [], [], []
    for p in d["polys"]:
        if "uv" not in p or (p["tsb"], p["cba"]) in SKIP_TEX:
            continue
        pts = [V[i] for i in p["v"]]
        loop = [0, 1, 3, 2] if len(pts) == 4 else [0, 1, 2]
        l3 = [pts[k] for k in loop]
        # normal of the loop (first three corners): steepness
        a, b, c = l3[0], l3[1], l3[2]
        u = (b[0] - a[0], b[1] - a[1], b[2] - a[2]); w = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        n = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
        nl = math.sqrt(sum(x * x for x in n))
        if nl < 1:
            continue
        rgb = [tuple(c) for c in p["rgb"]]
        if len(rgb) < len(pts):
            rgb = rgb * len(pts)
        rows.append((abs(n[1]) / nl, {"v": p["v"], "pts": pts, "uv": [tuple(u) for u in p["uv"]], "rgb": rgb, "tsb": p["tsb"], "cba": p["cba"],
                      "hdr": (p["mode"] << 24) | (p["flag"] << 16) | p.get("lo", 0), "loop": loop, "obj": p.get("obj"), "xcopy": p.get("xcopy")}))
    # the textures the flat ground uses (most of their faces up to 45 degrees)
    cnt = defaultdict(lambda: [0, 0])
    for share, f in rows:
        c = cnt[(f["tsb"], f["cba"])]
        c[0] += 1; c[1] += share >= GROUND_SHARE
    flat = {k for k, c in cnt.items() if c[1] * 2 >= c[0]}
    for share, f in rows:
        low = share >= GROUND_SLOPE and (not TEX_RULE or (f["tsb"], f["cba"]) in flat)
        (faces if share >= GROUND_SHARE or low else steep).append(f)
    return d, V, faces, steep


def drop_covered(faces):
    """ground only: not a roof or ledge with ground lower (larger y) under its middle"""
    g = defaultdict(list)
    for i, f in enumerate(faces):
        xs = [p[0] for p in f["pts"]]; zs = [p[2] for p in f["pts"]]
        for a in range(min(xs) // BUCKET, max(xs) // BUCKET + 1):
            for b in range(min(zs) // BUCKET, max(zs) // BUCKET + 1):
                g[(a, b)].append(i)
    keep = []
    for i, f in enumerate(faces):
        cx = sum(p[0] for p in f["pts"]) / len(f["pts"]); cz = sum(p[2] for p in f["pts"]) / len(f["pts"])
        ymax = max(p[1] for p in f["pts"])
        covered = False
        for j in g[(int(cx // BUCKET), int(cz // BUCKET))]:
            if j == i:
                continue
            o = faces[j]
            if min(p[1] for p in o["pts"]) > ymax + 40 and point_in((cx, cz), [(p[0], p[2]) for p in [o["pts"][k] for k in o["loop"]]]):
                covered = True
                break
        if not covered:
            keep.append(f)
    return keep


def unify_grass(strips, folder, hash_hex, log=print):
    """a strip of a texture few others have (a grass tile the game blends into the ground, a patch of earth, a bank) looks
    like a stray patch, or a shard once its slope is carried too, when it is carried outward: it takes the texture and UVs
    of the nearest common green strip facing the same way"""
    try:
        from PIL import Image
    except ImportError:
        return
    count = defaultdict(int)
    for s in strips:
        count[(s["tsb"] & 0x1FF, s["cba"])] += 1
    common = 6                     # a texture of at least this many edge strips is the usual ground
    imgs = {}

    def green(s):
        key = (s["tsb"] & 0x1FF, s["cba"])
        if key not in imgs:
            path = os.path.join(folder, "%s_t%03x_c%04x.png" % (hash_hex, key[0], key[1]))
            imgs[key] = Image.open(path).convert("RGB") if os.path.exists(path) else None
        im = imgs[key]
        if im is None:
            return False
        us = [s[k][0] for k in ("uva", "uvb", "uvia", "uvib")]; vs = [s[k][1] for k in ("uva", "uvb", "uvia", "uvib")]
        box = im.crop((min(us), min(vs), max(us) + 1, max(vs) + 1))
        px = list(box.getdata())
        r, g, b = (sum(c[i] for c in px) / len(px) for i in range(3))
        return g > r + 10 and g > b + 25

    def mid(s):
        return ((s["a"][0] + s["b"][0]) / 2, (s["a"][2] + s["b"][2]) / 2)

    key_of = lambda s: (s["tsb"] & 0x1FF, s["cba"])
    good = [s for s in strips if count[key_of(s)] >= common and green(s)]
    n = 0
    for s in strips:
        if count[key_of(s)] >= common or not green(s):
            continue
        m = mid(s)
        near = min((g for g in good if dot(g["n"], s["n"]) > 0.5), key=lambda g: (mid(g)[0] - m[0]) ** 2 + (mid(g)[1] - m[1]) ** 2, default=None)
        if near:
            for k in ("tsb", "cba", "uva", "uvb", "uvia", "uvib", "rgba", "rgbb", "rgbia", "rgbib", "hdr"):
                s[k] = near[k]
            n += 1
    log("grass strips unified: %d" % n)


def build(faces, reach, budget, log=print, folder=None, hash_hex=None, steep=()):
    verts, vkey = [], {}

    def vid(p):
        if p not in vkey:
            vkey[p] = len(verts)
            verts.append(p)
        return vkey[p]

    # the ground as it is: edge (by its xz ends) -> faces
    ground = Grid()
    edges = defaultdict(list)
    for fi, f in enumerate(faces):
        loop = [f["pts"][k] for k in f["loop"]]
        ground.add([(p[0], p[2]) for p in loop])
        for i in range(len(loop)):
            a, b = loop[i], loop[(i + 1) % len(loop)]
            edges[frozenset(((a[0], a[2]), (b[0], b[2])))].append((fi, i))
    walls = Grid()
    wall_polys = []
    for f in steep:
        loop = [(f["pts"][k][0], f["pts"][k][2]) for k in f["loop"]]
        if abs(area2(loop)) > 2000:
            walls.add(loop)
            wall_polys.append(loop)
    xs = [p[0] for f in faces for p in f["pts"]]; zs = [p[2] for f in faces for p in f["pts"]]
    box = (min(xs) - 1, max(xs) + 1, min(zs) - 1, max(zs) + 1)

    def open_outside(mid, n):
        """a ray from mid along n leaves the box meeting no ground"""
        t = 12.0
        while True:
            p = (mid[0] + n[0] * t, mid[1] + n[1] * t)
            if not (box[0] <= p[0] <= box[1] and box[2] <= p[1] <= box[3]):
                return True
            if ground.hit(p):
                return False
            t += 40.0 if t < 200 else 100.0

    # the strips: source = (a, b, inner corners, source face info)
    strips = []   # each: dict(a, b (xyz), ina, inb (xyz of the source's inner neighbours of a and b), uv.., face attrs, width)
    n_out = 0
    for key, uses in edges.items():
        fi, i = uses[0]            # an edge used by several faces too: a face stacked on another has the same outer edge
        f = faces[fi]
        loop = [f["pts"][k] for k in f["loop"]]
        luv = [f["uv"][k] for k in f["loop"]]
        lrgb = [f["rgb"][k] for k in f["loop"]]
        m = len(loop)
        a, b = loop[i], loop[(i + 1) % m]
        e = (b[0] - a[0], b[2] - a[2])
        if math.hypot(*e) < 8:
            continue
        # the outward normal: away from the face's middle
        cx = sum(p[0] for p in loop) / m; cz = sum(p[2] for p in loop) / m
        n = norm((-e[1], e[0]))
        mid = ((a[0] + b[0]) / 2, (a[2] + b[2]) / 2)
        if dot(n, (mid[0] - cx, mid[1] - cz)) < 0:
            n = (-n[0], -n[1])
        if not open_outside(mid, n):
            continue
        if WALL_NEAR and any(walls.hit((mid[0] + n[0] * t, mid[1] + n[1] * t)) for t in (12, WALL_NEAR / 2, WALL_NEAR)):
            continue
        # inner neighbours: the loop corner before a and after b (a triangle: its one other corner)
        if m == 4:
            ia, ib = (i - 1) % m, (i + 2) % m
        else:
            ia = ib = (i + 2) % m
        depth = max(abs(dot((loop[ia][0] - a[0], loop[ia][2] - a[2]), n)), abs(dot((loop[ib][0] - b[0], loop[ib][2] - b[2]), n)))
        strips.append({"a": a, "b": b, "ina": loop[ia], "inb": loop[ib], "uva": luv[i], "uvb": luv[(i + 1) % m],
                       "uvia": luv[ia], "uvib": luv[ib], "rgba": lrgb[i], "rgbb": lrgb[(i + 1) % m], "rgbia": lrgb[ia], "rgbib": lrgb[ib],
                       "tsb": f["tsb"], "cba": f["cba"], "hdr": f["hdr"], "n": n,
                       "orient": 1 if area2([(p[0], p[2]) for p in loop]) > 0 else -1,
                       "w": min(max(depth, W_MIN), W_MAX), "fade": 1.0})
        n_out += 1
    log("outer edges: %d" % n_out)
    if folder:
        unify_grass(strips, folder, hash_hex)

    edges0 = [(s["a"], s["b"], s["n"]) for s in strips]
    out_faces = []
    covered = 0
    ring = 0
    while strips and covered < reach and len(out_faces) < budget:
        ring += 1
        # per vertex: mean of the incident strips' normals, widths, slopes
        inc = defaultdict(list)
        for s in strips:
            inc[s["a"]].append(s); inc[s["b"]].append(s)
        newv = {}
        dirs = {}
        for v, ss in inc.items():     # the mean of the edges' normals, longer edges counting more
            wn = [(math.hypot(s["b"][0] - s["a"][0], s["b"][2] - s["a"][2]), s["n"]) for s in ss]
            dirs[v] = norm((sum(l * n[0] for l, n in wn), sum(l * n[1] for l, n in wn))) or ss[0]["n"]
        nbr = defaultdict(list)
        for s in strips:
            nbr[s["a"]].append(s["b"]); nbr[s["b"]].append(s["a"])
        for _ in range(SMOOTH):       # ragged edges (a bank) would turn their strips every way: smooth along the edge
            dirs = {v: norm((2 * d[0] + sum(dirs[q][0] for q in nbr[v]), 2 * d[1] + sum(dirs[q][1] for q in nbr[v]))) for v, d in dirs.items()}
        for v, ss in inc.items():
            dirv = dirs[v]
            if dirv == (0.0, 0.0):
                dirv = ss[0]["n"]
            cos = min(dot(dirv, s["n"]) for s in ss)
            miter = min(1.0 / max(cos, 0.3), MITER_MAX)
            w = sum(s["w"] for s in ss) / len(ss)
            # slope of the ground across the edge at this vertex (height - the inner neighbour's, per unit of depth)
            sl = 0.0
            for s in ss:
                inner = s["ina"] if v == s["a"] else s["inb"]
                dist = max(abs(dot((inner[0] - v[0], inner[2] - v[2]), s["n"])), 1.0)
                sl += (v[1] - inner[1]) / dist * s["fade"]
            sl = max(-SLOPE_MAX, min(SLOPE_MAX, sl / len(ss)))
            newv[v] = (round(v[0] + dirv[0] * w * miter), round(max(v[1] + sl * w, min(v[1], -RISE_MAX))), round(v[2] + dirv[1] * w * miter))
        nxt = []
        for s in strips:
            a, b = s["a"], s["b"]
            a2, b2 = newv[a], newv[b]
            # corners of the strip in loop order a, b, b2, a2 with the source's mirrored UVs / colours
            corner = [(a, s["uva"], s["rgba"]), (b, s["uvb"], s["rgbb"]), (b2, s["uvib"], s["rgbib"]), (a2, s["uvia"], s["rgbia"])]
            if area2([(c[0][0], c[0][2]) for c in corner]) * s["orient"] < 0:
                corner = corner[::-1]
            # two triangles, not a quad: the game draws a warped quad's second triangle wrongly now and then (a hole)
            corner = repair_quad(corner)
            for tri in ((0, 1, 2), (0, 2, 3)):
                cs = [corner[k] for k in tri]
                mode = 0x35 << 24 | (1 << 16) | (s["hdr"] & 0xFFFF)
                mode |= (s["hdr"] >> 24 & 2) << 24
                out_faces.append({"hdr": mode, "v": [vid(c[0]) for c in cs], "uv": fix_uvs([c[1] for c in cs]),
                                  "rgb": [c[2] for c in cs], "tsb": s["tsb"], "cba": s["cba"], "ring": ring, "orient": s["orient"]})
            e = (b2[0] - a2[0], b2[2] - a2[2])
            if math.hypot(*e) < 8:
                continue
            n = norm((-e[1], e[0]))
            mida = ((a[0] + b[0]) / 2 - (a2[0] + b2[0]) / 2, (a[2] + b[2]) / 2 - (a2[2] + b2[2]) / 2)
            if dot(n, mida) > 0:
                n = (-n[0], -n[1])
            w = min(max(s["w"] * (GROW if ring > KEEP_RINGS else 1.0), W_MIN), W_MAX)
            nxt.append({"a": a2, "b": b2, "ina": a, "inb": b, "uva": s["uvia"], "uvb": s["uvib"], "uvia": s["uva"], "uvib": s["uvb"],
                        "rgba": s["rgbia"], "rgbb": s["rgbib"], "rgbia": s["rgba"], "rgbib": s["rgbb"],                         "tsb": s["tsb"], "cba": s["cba"], "hdr": s["hdr"], "n": n, "orient": s["orient"], "w": w, "fade": s["fade"] * 0.6})
        covered += sum(s["w"] for s in strips) / len(strips)
        log("ring %d: %d strips, %d total, reach about %d" % (ring, len(strips), len(out_faces), covered))
        strips = nxt
    # a far ring of a concave edge can turn back over the ground or the rings it grew from: that would stand out of it
    # as a shard. Ring by ring, a face whose middle is on what is already there is dropped.
    seen = ground
    if FOLD_WALLS:
        for loop in wall_polys:
            seen.add(loop)
    kept = []
    for r in sorted({f["ring"] for f in out_faces}):
        mine = [f for f in out_faces if f["ring"] == r]
        ok = []
        for f in mine:
            c = [verts[i] for i in f["v"]]
            if not seen.hit((sum(p[0] for p in c) / 3, sum(p[2] for p in c) / 3)):
                ok.append(f)
        for f in ok:
            seen.add([(verts[i][0], verts[i][2]) for i in f["v"]])
        kept += ok
    if len(kept) != len(out_faces):
        log("folded back over what is there, dropped: %d" % (len(out_faces) - len(kept)))
    out_faces = kept
    # a ring turned inside out at a sharp corner leaves faces wound the wrong way round: the game culls those by their screen
    # winding and the ground under them shows black. Flipped, they cover what is left bare there.
    flipped = 0
    for f in kept:
        if area2([(verts[i][0], verts[i][2]) for i in f["v"]]) * f["orient"] < 0:
            f["v"] = f["v"][::-1]; f["uv"] = f["uv"][::-1]; f["rgb"] = f["rgb"][::-1]
            flipped += 1
    if flipped:
        log("faces wound the wrong way, flipped: %d" % flipped)
    if SLIVER:
        def thin(f):
            q = [verts[i] for i in f["v"]]
            e = [tuple(q[(k + 1) % 3][j] - q[k][j] for j in range(3)) for k in range(3)]
            cr = (e[0][1] * e[1][2] - e[0][2] * e[1][1], e[0][2] * e[1][0] - e[0][0] * e[1][2], e[0][0] * e[1][1] - e[0][1] * e[1][0])
            area = math.sqrt(sum(c * c for c in cr)) / 2
            longest = max(sum(c * c for c in v) for v in e)
            return longest > SLIVER * max(area, 1.0)
        n0 = len(kept)
        kept = [f for f in kept if not thin(f)]
        if len(kept) != n0:
            log("slivers dropped: %d" % (n0 - len(kept)))
        out_faces = kept
    return verts, out_faces, edges0


FENCE_H = 450          # steep faces at most this tall (a fence, a low wall, a hedge) may go on; a house or a cliff not
FENCE_NEAR = 150       # ... when they come this near the ground's outer edge
FENCE_TUBE = 130       # a fence's faces: this near its axis (the posts, rails and panels of one fence)
FENCE_REACH = 5500
FENCE_DEPTH = 450      # an object's other faces (a hedge's top and back) this far from the axis go on with the fence
FENCE_GAP = 500        # ... and so far along it, until there is a gap this wide


class Heights:
    """triangles (xyz) in buckets: the y at an (x, z), or None"""
    def __init__(self):
        self.b = defaultdict(list)

    def add(self, t):
        xs = [p[0] for p in t]; zs = [p[2] for p in t]
        for i in range(int(min(xs)) // BUCKET, int(max(xs)) // BUCKET + 1):
            for j in range(int(min(zs)) // BUCKET, int(max(zs)) // BUCKET + 1):
                self.b[(i, j)].append(t)

    def at(self, x, z):
        for (a, b, c) in self.b.get((int(x // BUCKET), int(z // BUCKET)), ()):
            det = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
            if det == 0:
                continue
            u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / det
            v = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / det
            if u >= -0.01 and v >= -0.01 and u + v <= 1.01:
                return u * a[1] + v * b[1] + (1 - u - v) * c[1]
        return None


def seg_dist(p, a, b):
    ex, ez = b[0] - a[0], b[2] - a[2]
    t = max(0.0, min(1.0, ((p[0] - a[0]) * ex + (p[2] - a[2]) * ez) / (ex * ex + ez * ez or 1)))
    return math.hypot(p[0] - a[0] - t * ex, p[2] - a[2] - t * ez)


def fences(steep, verts, out, edges0, tops=(), log=print):
    """Fences, walls and hedges that run into the ground's outer edge go on past it: the stretch inside, repeated
    outward end to end (shifted by its own length, so the panels and posts keep their pattern and spacing, and
    the faces their sides), with the height of the extension's ground. Houses, lamp posts and trees do not touch the edge, or
    are not low: they are left. Returns [(corners xyz, source face)]."""
    he = Heights()
    taken = set()
    for f in out:
        he.add(tuple(verts[i] for i in f["v"]))
    cand = []
    for f in steep:
        ys = [p[1] for p in f["pts"]]
        if max(ys) - min(ys) > FENCE_H:
            continue
        f["c"] = (sum(p[0] for p in f["pts"]) / len(f["pts"]), sum(p[2] for p in f["pts"]) / len(f["pts"]))
        cand.append(f)
    for f in tops:
        f["c"] = (sum(p[0] for p in f["pts"]) / len(f["pts"]), sum(p[2] for p in f["pts"]) / len(f["pts"]))
    axes = []                                      # (crossing point c, outward n)
    for a, b, n in edges0:
        for f in cand:
            if not any(seg_dist(p, a, b) <= FENCE_NEAR for p in f["pts"]):
                continue
            far = max(((p, q) for p in f["pts"] for q in f["pts"]), key=lambda pq: (pq[0][0] - pq[1][0]) ** 2 + (pq[0][2] - pq[1][2]) ** 2)
            d = norm((far[0][0] - far[1][0], far[0][2] - far[1][2]))
            if abs(dot(d, n)) < 0.8:               # a panel along the fence (not a post's end)
                continue
            mid = ((a[0] + b[0]) / 2, (a[2] + b[2]) / 2)
            s0 = dot((mid[0] - f["c"][0], mid[1] - f["c"][1]), n)
            c = (f["c"][0] + n[0] * s0, f["c"][1] + n[1] * s0)
            if all(math.hypot(c[0] - q[0][0], c[1] - q[0][1]) > 120 for q in axes):
                axes.append((c, n))
    made = []
    for c, n in axes:
        t = (-n[1], n[0])
        tube = sorted(((dot((c[0] - f["c"][0], c[1] - f["c"][1]), n), f) for f in cand
                       if abs(dot((f["c"][0] - c[0], f["c"][1] - c[1]), t)) <= FENCE_TUBE), key=lambda sf: sf[0])
        tube = [sf for sf in tube if sf[0] >= 0]
        reach = 0.0
        for sd, f in tube:
            if sd - reach > FENCE_GAP or sd > FENCE_REACH:
                break
            reach = sd
        group = [f for sd, f in tube if sd <= reach]
        def far(f):      # how far in a face reaches
            return max(-dot((p[0] - c[0], p[2] - c[1]), n) for p in f["pts"])
        def span(f):
            a = [dot((p[0] - c[0], p[2] - c[1]), n) for p in f["pts"]]
            return max(a) - min(a)
        # the stretch is as long as its panels go (a post at its far end is the next stretch's first)
        panels = sorted((f for f in group if span(f) >= 200), key=far)
        # ... and a whole number of the texture's periods (the panels often alternate: post, other post, ...)
        if not panels:
            continue        # only posts or short bits: nothing to repeat
        # the texture's u range, not its direction: faces are often turned about
        sig = [tuple(sorted({u for u, _ in f["uv"]})) for f in panels]
        def run_of(m):      # how many panels, from the edge in, follow the pattern of period m
            return next((i for i in range(m, len(sig)) if sig[i] != sig[i - m]), len(sig))
        per = next((m for m in range(1, len(sig) + 1) if run_of(m) >= min(len(sig), 2 * m)), len(sig))
        panels = panels[:run_of(per)]
        # one period moved out by its own length is the one that follows the edge's (several would only be more of the same;
        # a fence that does not repeat is moved out whole)
        run = far(panels[per - 1])
        # the fence's end piece (a panel of another width) is not part of the pattern: carried to the edge, it would
        # stand there as a board of the wrong size. The stretch ends with the last panel of the pattern.
        pat = {tuple(sorted({u for u, _ in f["uv"]})) for f in panels[:2]}
        odd = next((i for i, f in enumerate(panels) if tuple(sorted({u for u, _ in f["uv"]})) not in pat), None)
        if odd and odd >= len(panels) - 2:      # only at the far end: a wall of many textures is not a fence with an end piece
            run = min(run, far(panels[odd - 1]))
        group = [f for f in group if far(f) <= run + 1 and (span(f) >= 200 or -dot((f["c"][0] - c[0], f["c"][1] - c[1]), n) < run)]
        # a hedge or a planter is more than its sides: the faces of the same object (its top, its back) over that stretch
        # go on with it. They are the ones the ground filter dropped (they have ground lower under them).
        objs = {f["obj"] for f in group if f.get("obj") is not None}
        for f in tops:
            if f["obj"] in objs and id(f) not in taken and 0 < far(f) <= run + 1 and abs(dot((f["c"][0] - c[0], f["c"][1] - c[1]), t)) <= FENCE_DEPTH \
                    and max(p[1] for p in f["pts"]) - min(p[1] for p in f["pts"]) <= FENCE_H:
                taken.add(id(f)); group.append(f)
        log("fence at (%d, %d) outward (%.2f, %.2f): %d faces over %d units" % (c[0], c[1], n[0], n[1], len(group), reach))
        # the extension's ground at the edge: the fence rises or falls with it from there. Sampled 12 units beside the axis (the step of the ring's ground drifts a few units): a
        # kerb stands exactly on a step of the ground, and which side the lookup found would shift it by the step's height
        sx, sz = t[0] * 12, t[1] * 12
        h0 = he.at(c[0] + n[0] * 20 + sx, c[1] + n[1] * 20 + sz)
        for rep in range(1, int(FENCE_REACH // max(run, 1)) + 1):
            for f in group:
                pts = []
                for p in f["pts"]:
                    q = (p[0] + n[0] * run * rep, p[2] + n[1] * run * rep)
                    h1 = he.at(q[0] + sx, q[1] + sz)
                    pts.append((round(q[0]), round(p[1] + (h1 - h0)) if h0 is not None and h1 is not None else p[1], round(q[1])))
                made.append((pts, f))
    return made


def main():
    global GROUND_SLOPE, FENCE_H, SLOPE_MAX, TEX_RULE, WALL_NEAR, SLIVER, FOLD_WALLS, EXTRUDE, SKIP_TEX
    ap = argparse.ArgumentParser()
    ap.add_argument("json")
    ap.add_argument("hmx")
    ap.add_argument("--reach", type=int, default=7000)
    ap.add_argument("--ground-slope", type=float, default=GROUND_SLOPE, help="the share of a face's normal that must point up for it to count as ground (0.7: up to 45 degrees; lower for a hillside)")
    ap.add_argument("--fence-h", type=int, default=FENCE_H, help="steep faces at most this tall are carried outward as fences (a hillside's step needs more)")
    ap.add_argument("--slope-max", type=float, default=SLOPE_MAX, help="the steepest the carried ground may go on falling or rising (0.3; less where the edge is a cliff)")
    ap.add_argument("--ground-tex", action="store_true", help="the lower --ground-slope only for faces whose texture the flat ground uses")
    ap.add_argument("--wall-skip", type=int, default=0, metavar="UNITS", help="carry no ground out from an edge with a steep face (rock) this near outside it")
    ap.add_argument("--sliver", type=float, default=0, help="drop ring faces whose longest edge squared is over this many times their area (a spike; try 12)")
    ap.add_argument("--fold-walls", action="store_true", help="drop ring faces lying over a steep face's footprint (a rock slope), as over ground")
    ap.add_argument("--extrude", action="append", default=[], metavar="X0:X1:Z0:Z1:DX:DZ:N", help="the polygons whose middle is in this box, copied N times, each shifted by DX, DZ more: goes on a stretch the original cuts off (a cliff stair)")
    ap.add_argument("--skip-tex", action="append", default=[], metavar="TSB:CBA", help="leave out the polygons with this texture page and CLUT (tree leaves: flat, so they count as ground, but far above it, and carried out they float); e.g. 134:15828 in the lumberjack's wood")
    ap.add_argument("--black-max", type=float, default=0, metavar="F", help="the triangles whose texture is this share (0..1; try 0.5) or more black or transparent (a cave-dark rock face: seen at the edge a black triangle) take the texture of the nearest other triangle instead")
    ap.add_argument("--budget", type=int, default=9000)
    ap.add_argument("--preview")
    ap.add_argument("--no-fences", action="store_true", help="do not carry fences, walls and hedges at the edge outward")
    ap.add_argument("--copy", action="append", default=[], metavar="POLY:DX:DZ",
                    help="also a copy of the original polygon number POLY (its index in the json) moved by DX, DZ: fills a hole the "
                         "original has (under a bridge, seen only from some angles); e.g. --copy 474:-800:0")
    a = ap.parse_args()
    GROUND_SLOPE = a.ground_slope
    FENCE_H = a.fence_h
    SLOPE_MAX = a.slope_max
    TEX_RULE = a.ground_tex
    WALL_NEAR = a.wall_skip
    SLIVER = a.sliver
    FOLD_WALLS = a.fold_walls
    EXTRUDE = [tuple(int(x) for x in e.split(":")) for e in a.extrude]
    SKIP_TEX = {tuple(int(x) for x in e.split(":")) for e in a.skip_tex}
    d, V, faces, steep = load(a.json)
    ground = drop_covered(faces)
    print("ground faces: %d of %d textured" % (len(ground), len(faces)))
    verts, out, edges0 = build(ground, a.reach, a.budget, folder=os.path.dirname(os.path.abspath(a.json)), hash_hex=d["hash"], steep=steep)
    vkey = {v: i for i, v in enumerate(verts)}
    for spec in a.copy:
        n, dx, dz = (int(x) for x in spec.split(":"))
        q = d["polys"][n]
        pts = [(V[i][0] + dx, V[i][1], V[i][2] + dz) for i in q["v"]]
        order = [0, 1, 3, 2] if len(pts) == 4 else [0, 1, 2]
        rgb = [tuple(c) for c in q["rgb"]] * (len(pts) if len(q["rgb"]) == 1 else 1)
        for tri in ((0, 1, 2), (0, 2, 3)) if len(pts) == 4 else ((0, 1, 2),):
            cs = [order[k] for k in tri]
            for c in cs:
                vkey.setdefault(pts[c], len(verts)) == len(verts) and verts.append(pts[c])
            out.append({"hdr": 0x35 << 24 | (1 << 16) | (q["lo"] if "lo" in q else 0) | (q["mode"] & 2) << 24, "v": [vkey[pts[c]] for c in cs],
                        "uv": [tuple(q["uv"][c]) for c in cs], "rgb": [rgb[c] for c in cs], "tsb": q["tsb"], "cba": q["cba"], "ring": 0})
    if not a.no_fences or EXTRUDE:
        gid = {id(f) for f in ground}
        made = [] if a.no_fences else fences(steep, verts, out, edges0, [f for f in faces if id(f) not in gid])
        made += [(f["pts"], f) for f in faces + steep if f.get("xcopy")]
        for pts, f in made:
            loop = f["loop"]
            lp = [pts[k] for k in loop]; luv = [f["uv"][k] for k in loop]; lrgb = [f["rgb"][k] for k in loop]
            hdr = 0x35 << 24 | (1 << 16) | (f["hdr"] & 0xFFFF) | (f["hdr"] >> 24 & 2) << 24
            for tri in ((0, 1, 2), (0, 2, 3)) if len(lp) == 4 else ((0, 1, 2),):
                for k in tri:
                    vkey.setdefault(lp[k], len(verts)) == len(verts) and verts.append(lp[k])
                out.append({"hdr": hdr, "v": [vkey[lp[k]] for k in tri], "uv": [luv[k] for k in tri], "rgb": [lrgb[k] for k in tri],
                            "tsb": f["tsb"], "cba": f["cba"], "ring": 0})
    if a.black_max:
        out = retexture_black(out, verts, os.path.dirname(os.path.abspath(a.json)), d["hash"], a.black_max)
    os.makedirs(os.path.dirname(os.path.abspath(a.hmx)), exist_ok=True)
    open(a.hmx, "wb").write(hm.pack_hmx(int(d["hash"], 16), verts, out))
    print("wrote %d polygons, %d vertices to %s" % (len(out), len(verts), a.hmx))
    if a.preview:
        preview(a.preview, d, ground, verts, out)


def retexture_black(out, verts, folder, hash_hex, limit):
    """--black-max: a triangle whose texels (over its own uv area) are `limit` or more black or transparent gets the texture and colours of the nearest triangle that is not."""
    from PIL import Image
    import numpy as np
    imgs, black = {}, []
    for f in out:
        key = (f["tsb"], f["cba"])
        if key not in imgs:
            path = os.path.join(folder, "%s_t%03x_c%04x.png" % (hash_hex, key[0], key[1]))
            imgs[key] = np.array(Image.open(path).convert("RGBA")) if os.path.exists(path) else None
        a = imgs[key]
        (x0, y0), (x1, y1), (x2, y2) = f["uv"][:3]
        den = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if a is None or den == 0:
            black.append(False); continue
        xs, ys = np.meshgrid(np.arange(min(x0, x1, x2), max(x0, x1, x2) + 1), np.arange(min(y0, y1, y2), max(y0, y1, y2) + 1))
        l0 = ((y1 - y2) * (xs - x2) + (x2 - x1) * (ys - y2)) / den
        l1 = ((y2 - y0) * (xs - x2) + (x0 - x2) * (ys - y2)) / den
        m = (l0 >= -0.01) & (l1 >= -0.01) & (l0 + l1 <= 1.01) & (xs < a.shape[1]) & (ys < a.shape[0])
        px = a[ys[m].astype(int), xs[m].astype(int)]
        black.append(bool(len(px)) and ((px[:, 3] == 0) | (px[:, :3].max(axis=1) == 0)).mean() >= limit)
    cen = np.array([np.mean([verts[i] for i in f["v"]], axis=0) for f in out])
    good = [i for i, b in enumerate(black) if not b]
    for i, b in enumerate(black):
        if b and good:
            g = out[good[int(np.argmin(((cen[good] - cen[i]) ** 2).sum(axis=1)))]]
            out[i].update(tsb=g["tsb"], cba=g["cba"], uv=list(g["uv"]), rgb=list(g["rgb"]))
    print("--black-max: %d of %d triangles retextured" % (sum(black), len(out)))
    return out


def preview(path, d, ground, verts, out):
    from PIL import Image, ImageDraw
    S = 0.04
    x0, z0 = -22000, -22000
    img = Image.new("RGB", (int(48000 * S), int(44000 * S)), (20, 20, 40))
    dr = ImageDraw.Draw(img)
    P = lambda p: ((p[0] - x0) * S, (p[2] - z0) * S)
    for f in ground:
        dr.polygon([P(f["pts"][k]) for k in f["loop"]], fill=(90, 130, 60), outline=(60, 90, 40))
    cols = [(200, 80, 80), (200, 160, 60), (80, 160, 200), (160, 80, 200), (80, 200, 120), (200, 200, 200)]
    for f in out:
        pts = [verts[i] for i in f["v"]]
        loop = [pts[k] for k in ([0, 1, 3, 2] if len(pts) == 4 else [0, 1, 2])]
        dr.polygon([P(p) for p in loop], fill=cols[(f["ring"] - 1) % 6])
    img.save(path)


if __name__ == "__main__":
    main()
