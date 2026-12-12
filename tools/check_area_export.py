#!/usr/bin/env python3
"""Sanity check of an area export (EF_EXPORT, runtime/edgefill.c): python tools/check_area_export.py <folder>/<hash>.json

Asserts: every vertex index is in the pool, UVs are bytes, every (tsb, cba) a polygon reads has its PNG,
no polygon of an unknown kind, and the .obj has as many faces as the .json has polygons."""
import json
import os
import sys

path = sys.argv[1]
d = json.load(open(path))
here = os.path.dirname(os.path.abspath(path))
nv = len(d["vertices"])
files = {(t["tsb"], t["cba"]): t["file"] for t in d["textures"]}
assert d["unknown_polygons"] == 0, "unknown polygon kinds: %d" % d["unknown_polygons"]
assert d["skipped_polygons"] == 0, "skipped polygons: %d" % d["skipped_polygons"]
per_obj = {}
for p in d["polys"]:
    assert len(p["v"]) in (3, 4) and all(0 <= v < nv for v in p["v"]), p
    per_obj[p["obj"]] = per_obj.get(p["obj"], 0) + 1
    if "uv" in p:
        assert len(p["uv"]) == len(p["v"]) and all(0 <= c <= 255 for uv in p["uv"] for c in uv), p
        assert (p["tsb"] & 0x1FF, p["cba"]) in files, p
for t in d["textures"]:
    assert os.path.getsize(os.path.join(here, t["file"])) > 0, t["file"]
assert all(0 <= o < len(d["points"]) for o in per_obj), "object out of range"
obj = os.path.join(here, d["hash"] + ".obj")
faces = sum(1 for line in open(obj) if line.startswith("f "))
assert faces == len(d["polys"]), (faces, len(d["polys"]))
print("ok: hash %s kind %d, %d objects (%d with polygons), %d vertices, %d polygons (%d textured), %d textures"
      % (d["hash"], d["kind"], len(d["points"]), len(per_obj), nv, len(d["polys"]),
         sum(1 for p in d["polys"] if "uv" in p), len(d["textures"])))
