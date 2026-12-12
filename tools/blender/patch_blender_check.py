"""Headless check of the add-on's patch export, in Blender (the interactive panel is not covered):
  python tools/blender/mapgen_check.py <export folder> --hash <hash> --write <folder>   (then copy <hash>.hmx to <hash>.base.hmx, as EF_EXPORT writes it)
  blender -b --factory-startup --python tools/blender/patch_blender_check.py -- <folder with the base .hmx>/<hash>.hmx
Imports the base (the operator), edits HM_Patched (moves a vertex, sets a UV, deletes a face, adds a face), exports the patch
(the operator), applies it with the game's code to the base and compares with what HM_Patched exports as a whole extension."""
import os
import sys

import bpy
import bmesh

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import hmbtn_area as H
import mapgen_check as M

path = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
hash_value = int(os.path.basename(path)[:8], 16)
bpy.ops.wm.read_factory_settings(use_empty=True)
H.register()
bpy.ops.hmbtn.import_base(filepath=path)
ob = bpy.data.objects["HM_Patched"]
assert bpy.data.objects["HM_Base_%08x" % hash_value] and len(ob.data.polygons) > 0

bm = bmesh.new()
bm.from_mesh(ob.data)
bm.faces.ensure_lookup_table()
uv = bm.loops.layers.uv.active
n = len(bm.faces)
v = bm.faces[n // 3].verts[0]
v.co.z += 0.37                                                          # a vertex (every face with it follows)
bm.faces[n // 2].loops[1][uv].uv.x += 16 / 256                          # a UV
bmesh.ops.delete(bm, geom=[bm.faces[n // 4], bm.faces[3 * n // 4]], context="FACES_ONLY")   # two faces left out
bm.faces.ensure_lookup_table()
src = bm.faces[10]
vs = [bm.verts.new((src.verts[k].co.x + 1.0, src.verts[k].co.y + 1.0, src.verts[k].co.z)) for k in range(len(src.verts))]
nf = bm.faces.new(vs)                                                   # a face added: it takes the texture of another
for name in H.FACE_ATTRS:
    layer = bm.faces.layers.int.get(name)
    nf[layer] = src[layer]
nf.material_index = src.material_index
col = bm.loops.layers.color.get("hm_col")
for ls, ld in zip(src.loops, nf.loops):
    ld[uv].uv = ls[uv].uv
    ld[col] = ls[col]
bm.to_mesh(ob.data)
bm.free()

out = os.path.join(os.path.dirname(path), "check.hmxp")
bpy.ops.hmbtn.export_patch(filepath=out)
text = open(out).read()
print(text.splitlines()[0], "records:", {k: sum(1 for l in text.splitlines() if l.startswith(k)) for k in "MURA"})
verts, polys = H.mesh_polys(ob)
lib = M.build_lib()
got = M.apply_c(lib, open(path, "rb").read(), text, hash_value)
assert got is not None, "the game's code refused the patch"
assert M.canon(*H.unpack_hmx(got)[1:]) == M.canon(verts, polys), "the patched base differs from HM_Patched"
os.remove(out)
print("blender patch check ok: %d faces, base + patch = HM_Patched" % len(polys))
