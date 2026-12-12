"""Goes on a straight, tiling backdrop wall that the original ends too soon for a wide view (the summit's far hills).

The wall is the polygons of one texture (--tsb) in the model's first parts (below --obj-max): rows of columns along x + z that
repeat every --period columns. Each end is repeated once, the last --period columns again beyond it, which continues the
picture seamlessly; --sink rows more under the lowest row (its last row of texels, darker each) fill what a wide view
sees under the wall. Writes an .hmx (see hmbtn_area.py) for the area's JSON from the exporter.

    python gen_backdrop.py <area.json> <out.hmx> --tsb 134 --obj-max 85 [--period 10] [--sink 2]
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hmbtn_area as hm


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("json"); ap.add_argument("hmx")
    ap.add_argument("--tsb", type=int, required=True, help="texture page of the wall")
    ap.add_argument("--obj-max", type=int, required=True, help="the wall is in the parts below this")
    ap.add_argument("--period", type=int, default=10, help="columns after which the picture repeats (and a row has no hole)")
    ap.add_argument("--sink", type=int, default=2, help="rows of the last texels added under the lowest row")
    ap.add_argument("--last-v", type=int, default=127, help="the texture's last row of texels (v)")
    a = ap.parse_args()
    d = json.load(open(a.json)); V = d["vertices"]
    wall = [p for p in d["polys"] if p.get("tsb") == a.tsb and p["obj"] < a.obj_max and "uv" in p]
    xz = lambda p: [V[i][0] + V[i][2] for i in p["v"]]
    mid = lambda p: sum(xz(p)) / len(p["v"])
    mids = sorted(mid(p) for p in wall)
    gaps = sorted(b - c for c, b in zip(mids, mids[1:]) if b - c > 300)          # between columns
    span = a.period * gaps[len(gaps) // 2] - 300                                    # the period's length, nearly
    right = [p for p in wall if mids[-1] - mid(p) < span]
    left = [p for p in wall if mid(p) - mids[0] < span]
    # along x + z by the period's length, less a hair: the copy overlaps the wall instead of leaving a gap
    rows = {}
    for p in wall:
        rows.setdefault(round(sum(V[i][1] for i in p["v"]) / len(p["v"])), []).append(sorted(xz(p))[-1])
    shift = (min(sorted(r)[-1] - sorted(r)[-1 - a.period] for r in rows.values()) - 2) // 2   # in x and in z each
    low = max(min(V[i][1] for i in p["v"]) for p in wall)
    high = max(max(V[i][1] for i in p["v"]) for p in wall)
    row_h = high - low
    verts, key, out = [], {}, []

    def add(p, dx, dy=0, sink=0):
        pts = [(V[i][0] + dx, V[i][1] + dy, V[i][2] + dx) for i in p["v"]]
        uv = [(u, a.last_v if sink else v) for u, v in p["uv"]]
        rgb = [tuple(c) for c in p["rgb"]]
        rgb = [tuple(int(c * 0.7 ** sink) for c in q) for q in rgb * (len(pts) if len(rgb) == 1 else 1)]
        order = [0, 1, 3, 2] if len(pts) == 4 else [0, 1, 2]
        for tri in ((0, 1, 2), (0, 2, 3)) if len(pts) == 4 else ((0, 1, 2),):
            cs = [order[k] for k in tri]
            for c in cs:
                key.setdefault(pts[c], len(verts)) == len(verts) and verts.append(pts[c])
            out.append({"hdr": 0x35 << 24 | 1 << 16 | p.get("lo", 0) | (p["mode"] & 2) << 24, "v": [key[pts[c]] for c in cs],
                        "uv": [uv[c] for c in cs], "rgb": [rgb[c] for c in cs], "tsb": p["tsb"], "cba": p["cba"], "ring": 0})

    beyond = [(p, shift) for p in right] + [(p, -shift) for p in left]
    for p, dx in beyond:
        add(p, dx)
    for p, dx in [(p, 0) for p in wall] + beyond:
        if min(V[i][1] for i in p["v"]) == low:
            for r in range(1, a.sink + 1):
                add(p, dx, row_h * r, r)
    open(a.hmx, "wb").write(hm.pack_hmx(int(d["hash"], 16), verts, out))
    print("wrote %d polygons, %d vertices to %s (shift %d)" % (len(out), len(verts), a.hmx, shift))


if __name__ == "__main__":
    main()
