#!/usr/bin/env python3
"""Runs the game's runtime extension generator (runtime/mapgen.c, built as a library) on area exports and compares it with
tools/blender/gen_extension.py / gen_backdrop.py, which it is a port of. Needs no game: only the exporter's files
(EF_EXPORT), which stay where they are (nothing is written next to them).

  python tools/blender/mapgen_check.py <export folder> [--ref <folder of .hmx made by the scripts>] [--hash 898cc3c6 ...]
                                       [--write <folder>]   (the generator's .hmx, to look at or to import in Blender)

Per area: polygons and vertices of the C generator, of the reference, whether the files are byte for byte the same, and how
much of the ground (xz, cells of 100) one covers that the other does not."""
import argparse
import ctypes as C
import glob
import json
import os
import platform
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class MgPoly(C.Structure):
    _fields_ = [("obj", C.c_int), ("nv", C.c_int), ("tex", C.c_int), ("ncol", C.c_int), ("tsb", C.c_int), ("cba", C.c_int),
                ("vi", C.c_int * 4), ("uv", (C.c_int * 2) * 4), ("hdr", C.c_uint32), ("col", (C.c_uint8 * 3) * 4)]


class MgModel(C.Structure):
    _fields_ = [("vert", C.c_void_p), ("nvert", C.c_int), ("poly", C.c_void_p), ("npoly", C.c_int)]


class ExtPoly(C.Structure):
    _fields_ = [("hdr", C.c_uint32), ("v", C.c_uint16 * 4), ("uv", (C.c_uint8 * 2) * 4), ("tsb", C.c_uint16), ("cba", C.c_uint16),
                ("rgb", (C.c_uint8 * 3) * 4), ("nv", C.c_uint8), ("box", C.c_int * 6)]


class Ext(C.Structure):
    _fields_ = [("vert", C.c_void_p), ("poly", C.c_void_p), ("nverts", C.c_int), ("npolys", C.c_int)]


TEXFN = C.CFUNCTYPE(C.c_void_p, C.c_int, C.c_int, C.c_void_p)


def build_lib():
    out = os.path.join(ROOT, "build", "mgtest")
    os.makedirs(out, exist_ok=True)
    name = "mapgen.dll" if platform.system() == "Windows" else "libmapgen.so"
    lib = os.path.join(out, name)
    src = os.path.join(ROOT, "runtime", "mapgen.c")
    if not os.path.exists(lib) or os.path.getmtime(lib) < os.path.getmtime(src):
        cc = [os.path.join(ROOT, "deps", "llvm-mingw", "bin", "clang.exe")] if platform.system() == "Windows" else [os.environ.get("CC", "cc"), "-fPIC"]
        subprocess.check_call(cc + ["-std=gnu11", "-O2", "-shared", "-o", lib, src, "-lm"] if platform.system() != "Windows" else cc + ["-std=gnu11", "-O2", "-shared", "-o", lib, src])
    return C.CDLL(lib)


def load_texels(folder, hash_hex):
    """key (tsb & 0x1FF, cba) -> 65536 15-bit texels (0 transparent), from the exporter's PNGs"""
    try:
        from PIL import Image
    except ImportError:
        return {}
    import numpy as np
    cache = {}

    def get(key):
        if key not in cache:
            path = os.path.join(folder, "%s_t%03x_c%04x.png" % (hash_hex, key[0], key[1]))
            if not os.path.exists(path):
                cache[key] = None
            else:
                a = np.array(Image.open(path).convert("RGBA")).astype(np.uint32)
                t = ((a[..., 2] >> 3) << 10) | ((a[..., 1] >> 3) << 5) | (a[..., 0] >> 3)
                t = np.where(a[..., 3] == 0, 0, t | np.where(t == 0, 0x8000, 0)).astype(np.uint16)
                cache[key] = (C.c_uint16 * 65536).from_buffer_copy(t.tobytes())
        return cache[key]
    return get


def generate(lib, d, folder, with_tex=True):
    V = d["vertices"]
    verts = (C.c_int16 * (3 * len(V) + 3))()
    for i, v in enumerate(V):
        verts[3 * i], verts[3 * i + 1], verts[3 * i + 2] = v
    polys = (MgPoly * (len(d["polys"]) + 1))()
    for i, p in enumerate(d["polys"]):
        q = polys[i]
        q.obj, q.nv, q.tex = p["obj"], len(p["v"]), 1 if "uv" in p else 0
        q.hdr = (p["mode"] << 24) | (p["flag"] << 16) | p.get("lo", 0)
        q.ncol = len(p["rgb"])
        for k, vi in enumerate(p["v"]):
            q.vi[k] = vi
        for k, c in enumerate(p["rgb"]):
            q.col[k][0], q.col[k][1], q.col[k][2] = c
        if "uv" in p:
            q.tsb, q.cba = p["tsb"], p["cba"]
            for k, uv in enumerate(p["uv"]):
                q.uv[k][0], q.uv[k][1] = uv
    m = MgModel(C.cast(verts, C.c_void_p), len(V), C.cast(polys, C.c_void_p), len(d["polys"]))
    get = load_texels(folder, d["hash"]) if with_tex else None
    keep = []

    def tex(tsb, cba, _):
        t = get((tsb, cba)) if get else None
        if t is None:
            return None
        keep.append(t)
        return C.cast(t, C.c_void_p).value
    fn = TEXFN(tex)
    lib.mg_generate.argtypes = [C.POINTER(MgModel), C.c_int, C.c_uint32, TEXFN, C.c_void_p, C.POINTER(Ext)]
    out = Ext()
    ok = lib.mg_generate(C.byref(m), d["kind"], int(d["hash"], 16), fn if get else C.cast(None, TEXFN), None, C.byref(out))
    if not ok:
        return None
    lib.mg_pack.argtypes = [C.POINTER(Ext), C.c_uint32, C.POINTER(C.POINTER(C.c_uint8)), C.POINTER(C.c_size_t)]
    buf, size = C.POINTER(C.c_uint8)(), C.c_size_t()
    lib.mg_pack(C.byref(out), int(d["hash"], 16), C.byref(buf), C.byref(size))
    data = bytes(buf[:size.value])
    return data


def footprint(data, cell=100):
    import struct
    _, _, nv, npoly = struct.unpack_from("<4sIII", data, 0)
    V = [struct.unpack_from("<3h", data, 16 + 8 * i) for i in range(nv)]
    cells = set()
    for i in range(npoly):
        off = 16 + 8 * nv + 40 * i
        v = struct.unpack_from("<4H", data, off + 4)
        n = data[off + 36]
        pts = [V[k] for k in v[:n]]
        tri = pts[:3]
        x0, x1 = min(p[0] for p in tri) // cell, max(p[0] for p in tri) // cell
        z0, z1 = min(p[2] for p in tri) // cell, max(p[2] for p in tri) // cell
        for x in range(x0, x1 + 1):
            for z in range(z0, z1 + 1):
                cx, cz = x * cell + cell / 2, z * cell + cell / 2
                (ax, _, az), (bx, _, bz), (qx, _, qz) = tri
                den = (bz - qz) * (ax - qx) + (qx - bx) * (az - qz)
                if den == 0:
                    continue
                l0 = ((bz - qz) * (cx - qx) + (qx - bx) * (cz - qz)) / den
                l1 = ((qz - az) * (cx - qx) + (ax - qx) * (cz - qz)) / den
                if l0 >= 0 and l1 >= 0 and l0 + l1 <= 1:
                    cells.add((x, z))
    return cells


def apply_c(lib, data, patch_text, hash_value):
    """the extension (HMX1 bytes) with the patch applied by the game's own code (mapgen.c); None if it refused"""
    lib.mg_unpack.argtypes = [C.c_char_p, C.c_size_t, C.c_uint32, C.POINTER(Ext)]
    lib.mg_patch_apply.argtypes = [C.POINTER(Ext), C.c_char_p, C.c_size_t, C.c_uint32, C.c_void_p]
    lib.mg_pack.argtypes = [C.POINTER(Ext), C.c_uint32, C.POINTER(C.POINTER(C.c_uint8)), C.POINTER(C.c_size_t)]
    e = Ext()
    assert lib.mg_unpack(data, len(data), hash_value, C.byref(e)), "base does not unpack"
    t = patch_text.encode()
    if not lib.mg_patch_apply(C.byref(e), t, len(t), hash_value, None):
        return None
    buf, size = C.POINTER(C.c_uint8)(), C.c_size_t()
    lib.mg_pack(C.byref(e), hash_value, C.byref(buf), C.byref(size))
    return bytes(buf[:size.value])


def canon(verts, polys):
    """the polygons as a sorted list of what they look like (no numbering)"""
    import hmbtn_area as H
    return sorted((tuple(tuple(verts[i]) for i in p["v"]), tuple(tuple(u) for u in p["uv"]), p["tsb"], p["cba"],
                   tuple(tuple(c) for c in p["rgb"]), H.norm_hdr(p)) for p in polys)


def patchcheck(lib, base_bytes=None, hash_value=0xAB, seed=1, label="made-up area", edits="muraf"):
    """edit an extension at random (move vertices, set UVs, leave faces out, add faces), make the patch (hmbtn_area.make_patch),
    apply it with the game's code: the result must be the edit; and a patch of an unedited one must be empty"""
    import random
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import hmbtn_area as H
    rnd = random.Random(seed)
    if base_bytes is None:
        verts = [(x * 100, rnd.randint(-5, 5), z * 100) for z in range(12) for x in range(12)]
        polys = []
        for z in range(11):
            for x in range(11):
                a = z * 12 + x
                if (x + z) % 2:
                    polys.append({"hdr": 0x3D010000, "v": [a, a + 1, a + 12, a + 13], "tsb": 5, "cba": 100 + x, "uv": [(x, z), (x + 1, z), (x, z + 1), (x + 1, z + 1)], "rgb": [(128, 128, 128)] * 4})
                else:
                    polys.append({"hdr": 0x35010000, "v": [a, a + 1, a + 12], "tsb": 5, "cba": 100, "uv": [(x, z), (x + 1, z), (x, z + 1)], "rgb": [(128, 128, 128)] * 3})
        base_bytes = H.pack_hmx(hash_value, verts, polys)
    _, bverts, bpolys = H.unpack_hmx(base_bytes)
    text, n = H.make_patch(hash_value, bverts, bpolys, bverts, bpolys)
    assert text.count("\n") == 1 and not any(n.values()), "a patch of nothing is not empty: %s" % n
    got = apply_c(lib, base_bytes, text, hash_value)
    assert got is not None and canon(*H.unpack_hmx(got)[1:]) == canon(bverts, bpolys), "an empty patch changed the extension"
    # edits
    verts = [list(v) for v in bverts]
    polys = [dict(p, v=list(p["v"]), uv=[tuple(u) for u in p["uv"]], rgb=[tuple(c) for c in p["rgb"]]) for p in bpolys]
    for _ in range(max(3, len(verts) // 40) if "m" in edits else 0):                          # a vertex moves (every polygon that has it follows)
        v = rnd.choice(sorted({i for p in polys for i in p["v"]}))
        old = tuple(verts[v])
        new = [old[0] + rnd.randint(-60, 60), old[1] + rnd.randint(-60, 60), old[2] + rnd.randint(-60, 60)]
        for w in range(len(verts)):
            if tuple(verts[w]) == old:
                verts[w] = new
    for _ in range(max(3, len(polys) // 40) if "u" in edits else 0):                          # a corner's UV
        p = rnd.choice(polys)
        p["uv"][rnd.randrange(len(p["v"]))] = (rnd.randint(0, 255), rnd.randint(0, 255))
    for _ in range(max(2, len(polys) // 60) if "r" in edits else 0):   # a face left out
        polys.pop(rnd.randrange(len(polys)))
    for _ in range(max(2, len(polys) // 60) if "a" in edits else 0):   # a face added (new corners)
        verts += [[rnd.randint(-500, 3000), rnd.randint(-100, 100), rnd.randint(-500, 3000)] for _ in range(3)]
        polys.append({"hdr": 0x35010000, "v": [len(verts) - 3, len(verts) - 2, len(verts) - 1], "tsb": 5, "cba": 100,
                      "uv": [(rnd.randint(0, 255), rnd.randint(0, 255)) for _ in range(3)], "rgb": [(rnd.randint(0, 255),) * 3] * 3})
    for _ in range(max(1, len(polys) // 80) if "f" in edits else 0):                          # a face changed in what a patch can't say: out and in
        p = rnd.choice(polys)
        p["cba"] = (p["cba"] + 1) & 0xFFFF
    text, n = H.make_patch(hash_value, bverts, bpolys, [tuple(v) for v in verts], polys)
    got = apply_c(lib, base_bytes, text, hash_value)
    assert got is not None, "the game refused a patch it should read"
    want, have = canon([tuple(v) for v in verts], polys), canon(*H.unpack_hmx(got)[1:])
    if n["lost"]:                                                      # faces stacked on one middle: the patch can't say which (reported to the author)
        print("patch round trip (%s): %d changes it could not place, not compared" % (label, n["lost"]))
        return
    assert have == want, "%s: the patched extension differs from the edit (%d polygons wanted, %d got)" % (label, len(want), len(have))
    print("patch round trip ok (%s): %d polygons, %s" % (label, len(polys), ", ".join("%d %s" % (n[k], k) for k in "MURA")))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder", nargs="?")
    ap.add_argument("--ref")
    ap.add_argument("--hash", nargs="*")
    ap.add_argument("--write")
    ap.add_argument("--no-tex", action="store_true")
    ap.add_argument("--selfcheck", action="store_true", help="only the patch layer's checks (made-up data; needs no folder; with a folder and --hash also on those areas' generated extensions)")
    a = ap.parse_args()
    lib = build_lib()
    if a.selfcheck:
        ok = lib.mg_selfcheck()
        print("patch layer self-check (C):", "ok" if ok else "FAILED")
        patchcheck(lib)
        patchcheck(lib, seed=2)
        for h in (a.hash or []) if a.folder else []:
            d = json.load(open(os.path.join(a.folder, h + ".json")))
            data = generate(lib, d, a.folder, not a.no_tex)
            for seed in (1, 2, 3):
                patchcheck(lib, data, int(h, 16), seed, "area %s" % h)
        sys.exit(0 if ok else 1)
    bad = 0
    for path in sorted(glob.glob(os.path.join(a.folder, "*.json"))):
        h = os.path.basename(path)[:-5]
        if a.hash and h not in a.hash:
            continue
        d = json.load(open(path))
        data = generate(lib, d, a.folder, not a.no_tex)
        if data is None:
            print("%s kind %2d: generation FAILED" % (h, d["kind"]))
            bad += 1
            continue
        _, _, nv, npoly = __import__("struct").unpack_from("<4sIII", data, 0)
        line = "%s kind %2d: %5d polys %5d verts" % (h, d["kind"], npoly, nv)
        if a.write:
            os.makedirs(a.write, exist_ok=True)
            open(os.path.join(a.write, h + ".hmx"), "wb").write(data)
        if a.ref and os.path.exists(os.path.join(a.ref, h + ".hmx")):
            ref = open(os.path.join(a.ref, h + ".hmx"), "rb").read()
            _, _, rnv, rnp = __import__("struct").unpack_from("<4sIII", ref, 0)
            same = ref == data
            fa, fb = footprint(data), footprint(ref)
            line += " | ref %5d polys %5d verts %s; only C %d cells, only ref %d cells, IoU %.4f" % (rnp, rnv, "IDENTICAL" if same else "differs", len(fa - fb), len(fb - fa), len(fa & fb) / max(1, len(fa | fb)))
            bad += 0 if same or (len(fb - fa) == 0 and len(fa - fb) < 0.02 * len(fb)) else 1
        print(line)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
