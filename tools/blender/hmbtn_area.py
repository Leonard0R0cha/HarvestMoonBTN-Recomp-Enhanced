"""Harvest Moon BTN area extension add-on for Blender 4.x.

Install: Edit > Preferences > Add-ons > Install from Disk... > this file, then enable it. The panel is in the
3D viewport sidebar (N), tab "HM BTN".

Workflow
  1. Run the game with EF_EXPORT=<folder> (runtime/edgefill.c); import <folder>/<hash>.json (File menu or the
     panel). The area comes in as the object HM_Area_<hash> (locked: not selectable, not movable) and an empty
     object HM_Extension with the same materials and attributes, where you author.
  2. Author in HM_Extension: "Copy cells" copies the original faces inside a box of game units, shifted
     by whole cells (1600) - a starting point to reshape; ordinary Blender modelling (extrude, move, merge) does
     the rest, faces made by extruding keep the texture of the face they come from. A face made some other way
     has no texture: select it plus a face that has one (active), "Texture from active".
  3. Export extension: writes <hash>.hmx; put it in <game folder>/textures/maps/ and the game draws it past the
     area's edge (hmbtn.ini mapext = 1, with widescreen).

A smaller job: the game makes the extension itself (runtime/mapgen.c), and a few places need a hand. With EF_EXPORT
the game also writes <hash>.base.hmx, the extension it makes of the area. "Import base" brings it in as HM_Base_<hash>
(locked) and a copy, HM_Patched, to edit: move vertices, change UVs, delete faces, add faces. "Export patch" writes
<hash>.hmxp, only what differs from the base (see runtime/mapgen.c for the format; no polygon or texture of the game is
in it): put it in <game folder>/textures/maps/ next to nothing else; the game applies it to the extension it makes.
Places, not numbers, tell where a change goes, so the patch keeps fitting if the generator's order changes. Changes
the patch cannot say (a face's texture or colour) are made as a face left out and a face added.

Units: Blender = (x, z, -y) / 100 of the game's (y is down in the game). The game's texture pages are kept as
they are: every face has hm_tsb (texture page word), hm_cba (CLUT word), hm_mode and hm_lo (the game's polygon
header: mode byte, low 16 bits) and each corner an hm_col colour (128 = the texture as it is). Textures are
the PNGs of the export, so a new face must use one of them (material = a texture page + CLUT of the area).

The file format (HMX1, little endian) is read by runtime/edgefill.c (mapgen.c writes it too):
  "HMX1", u32 hash, u32 nverts, u32 npolys
  nverts x { i16 x, y, z, 0 }
  npolys x { u32 header (mode << 24 | flag << 16 | low), u16 v[4], u8 uv[4][2], u16 tsb, u16 cba, u8 rgb[4][3], u8 nv, u8 pad[3] }
Corner order is the game's (a quad is a Z: 0 1 2 3); Blender's loop is 0 1 3 2.
"""
import json
import os
import struct
import sys

bl_info = {
    "name": "Harvest Moon BTN area extension",
    "author": "HarvestMoonBTN-Recomp",
    "version": (1, 1, 0),
    "blender": (4, 0, 0),
    "location": "View3D > Sidebar > HM BTN",
    "description": "Author ground past the edge of a Harvest Moon BTN area",
    "category": "Import-Export",
}

SCALE = 0.01
CELL = 1600
HMX_POLY = struct.Struct("<I4H8BHH12BB3x")
ZORDER = (0, 1, 3, 2)


# ---- the file format (no Blender needed) --------------------------------------------------------------
def g2b(v):
    return (v[0] * SCALE, v[2] * SCALE, -v[1] * SCALE)


def b2g(v):
    return (round(v[0] / SCALE), round(-v[2] / SCALE), round(v[1] / SCALE))


def clamp(v, lo, hi):
    return lo if v < lo else hi if v > hi else v


def pack_hmx(hash_value, verts, polys):
    """verts: [(x, y, z)] game units; polys: dicts hdr, v[nv], uv[nv][(u, v)], tsb, cba, rgb[nv][(r, g, b)]."""
    out = [b"HMX1", struct.pack("<III", hash_value, len(verts), len(polys))]
    for x, y, z in verts:
        out.append(struct.pack("<4h", clamp(x, -32768, 32767), clamp(y, -32768, 32767), clamp(z, -32768, 32767), 0))
    for p in polys:
        nv = len(p["v"])
        v = list(p["v"]) + [0] * (4 - nv)
        uv = [c for k in range(4) for c in (p["uv"][k] if k < nv else (0, 0))]
        rgb = [c for k in range(4) for c in (p["rgb"][k] if k < nv else (0, 0, 0))]
        out.append(HMX_POLY.pack(p["hdr"], *v, *[clamp(c, 0, 255) for c in uv], p["tsb"], p["cba"],
                                 *[clamp(c, 0, 255) for c in rgb], nv))
    return b"".join(out)


def unpack_hmx(data):
    assert data[:4] == b"HMX1", "not an HMX1 file"
    hash_value, nverts, npolys = struct.unpack_from("<III", data, 4)
    off = 16
    verts = [struct.unpack_from("<3h", data, off + 8 * i) for i in range(nverts)]
    off += 8 * nverts
    polys = []
    for i in range(npolys):
        f = HMX_POLY.unpack_from(data, off + HMX_POLY.size * i)
        nv = f[-1]
        polys.append({"hdr": f[0], "v": list(f[1:1 + nv]), "uv": [(f[5 + 2 * k], f[6 + 2 * k]) for k in range(nv)],
                      "tsb": f[13], "cba": f[14], "rgb": [tuple(f[15 + 3 * k:18 + 3 * k]) for k in range(nv)]})
    return hash_value, verts, polys


def tex_key(tsb, cba):
    return (tsb & 0x1FF, cba)


def selftest():
    polys = [{"hdr": 0x3D010000, "v": [0, 1, 2, 3], "uv": [(0, 1), (2, 3), (4, 5), (255, 255)], "tsb": 5, "cba": 0x3E96,
              "rgb": [(128, 128, 128)] * 4},
             {"hdr": 0x35010000 | 5, "v": [3, 2, 1], "uv": [(9, 8), (7, 6), (5, 4)], "tsb": 0x86, "cba": 7,
              "rgb": [(1, 2, 3), (4, 5, 6), (7, 8, 9)]}]
    verts = [(0, 0, 0), (1600, -5, 0), (0, 3, 1600), (1600, 0, 1600)]
    h, v2, p2 = unpack_hmx(pack_hmx(0x898CC3C6, verts, polys))
    assert h == 0x898CC3C6 and v2 == verts and p2 == polys, (v2, p2)
    assert b2g(g2b((1600, -50, -3200))) == (1600, -50, -3200)
    print("selftest ok, %d bytes a polygon" % HMX_POLY.size)


# ---- patches (<hash>.hmxp, applied by runtime/mapgen.c mg_patch_apply), no Blender needed ----------------------
NEAR = 24                                   # the game's tolerance for a place (PATCH_NEAR)


def norm_hdr(p):
    """the header export_extension would write for p (all it keeps of the game's: the blend bit and the low 16 bits)"""
    return ((((p["hdr"] >> 24) & 0x02) | (0x3D if len(p["v"]) == 4 else 0x35)) << 24) | (1 << 16) | (p["hdr"] & 0xFFFF)


def centre(pts):
    return tuple(round(sum(c[a] for c in pts) / len(pts)) for a in range(3))


def make_patch(hash_value, bverts, bpolys, nverts, npolys):
    """the patch (text) that turns the base extension into the edited one, and how many records of each kind it has.
    Polygons are matched by where their corners are (same corners, or else the nearest middle with the same corner
    count and look), so the base's and the edit's numbering do not matter."""
    def pts(vs, p):
        return [tuple(vs[i]) for i in p["v"]]

    def look(p):
        return (norm_hdr(p), p["tsb"], p["cba"], tuple(tuple(c) for c in p["rgb"]))

    bp = [pts(bverts, p) for p in bpolys]
    np_ = [pts(nverts, p) for p in npolys]
    bc = [centre(c) for c in bp]
    by_corners = {}
    for i, c in enumerate(bp):
        by_corners.setdefault(tuple(c), []).append(i)
    grid = {}
    for i, c in enumerate(bc):
        grid.setdefault((c[0] // 64, c[2] // 64), []).append(i)

    def near(c, nv, taken, ok=lambda i: True):
        """the polygon with nv corners whose middle is nearest c (within NEAR), lowest number on a tie, as the game looks"""
        best, bd = None, NEAR * NEAR + 1
        for gx in range(c[0] // 64 - 1, c[0] // 64 + 2):
            for gz in range(c[2] // 64 - 1, c[2] // 64 + 2):
                for i in grid.get((gx, gz), ()):
                    if (nv and len(bp[i]) != nv) or i in taken or not ok(i):
                        continue
                    d = sum((bc[i][a] - c[a]) ** 2 for a in range(3))
                    if d < bd or (d == bd and best is not None and i < best):
                        best, bd = i, d
        return best

    match = {}                               # new -> base
    taken = set()
    for j, c in enumerate(np_):
        for i in by_corners.get(tuple(c), ()):
            if i not in taken and look(bpolys[i]) == look(npolys[j]):
                match[j] = i
                taken.add(i)
                break
    for j, c in enumerate(np_):
        if j in match:
            continue
        i = near(centre(c), len(c), taken, lambda i: look(bpolys[i]) == look(npolys[j]))
        if i is not None:
            match[j] = i
            taken.add(i)
    # one move for a place: the corners vote (the ones that stay too); the losers are a face left out and a face added,
    # which takes votes away, so again until nothing changes
    while True:
        votes = {}
        for j, i in match.items():
            for a, b in zip(bp[i], np_[j]):
                votes.setdefault(a, {}).setdefault(b, []).append(j)
        moves, lost = {}, set()
        for a, v in votes.items():
            win = max(v, key=lambda b: (len(v[b]), b == a, b))
            for b, js in v.items():
                if b != win:
                    lost.update(js)
            if win != a:
                moves[a] = win
        if not lost:
            break
        for j in lost:
            taken.discard(match.pop(j))
    out = ["HMXP1 %08x" % hash_value]
    n = {"M": 0, "U": 0, "R": 0, "A": 0, "lost": 0}
    for a, b in sorted(moves.items()):
        out.append("M %d %d %d  %d %d %d" % (a + b))
        n["M"] += 1
    def lookup_ok(i, nv):
        return near(bc[i], nv, set()) == i
    for j in sorted(match):
        i = match[j]
        for k, (u, v) in enumerate(npolys[j]["uv"]):
            if tuple(bpolys[i]["uv"][k]) != (u, v):
                if lookup_ok(i, 0) and min(range(len(bp[i])), key=lambda m: (sum((bp[i][m][a] - bp[i][k][a]) ** 2 for a in range(3)), m)) == k:
                    out.append("U %d %d %d  %d %d %d  %d %d" % (bc[i] + bp[i][k] + (u, v)))
                    n["U"] += 1
                else:
                    n["lost"] += 1
    for i in range(len(bpolys)):
        if i not in taken:
            if lookup_ok(i, len(bp[i])):
                out.append("R %d %d %d  %d" % (bc[i] + (len(bp[i]),)))
                n["R"] += 1
            else:
                n["lost"] += 1
    for j, p in enumerate(npolys):
        if j not in match:
            out.append("A 0x%08x %d %d %d  " % (norm_hdr(p), p["tsb"], p["cba"], len(p["v"])) + "  ".join(
                "%d %d %d %d %d %d %d %d" % (*np_[j][k], *p["uv"][k], *p["rgb"][k]) for k in range(len(p["v"]))))
            n["A"] += 1
    return "\n".join(out) + "\n", n


# ---- Blender ------------------------------------------------------------------------------------------------
try:
    import bpy
    import bmesh
    from bpy.props import FloatProperty, IntProperty, StringProperty
except ImportError:  # run outside Blender: the selftest only
    bpy = None

FACE_ATTRS = ("hm_tsb", "hm_cba", "hm_mode", "hm_lo", "hm_cell")


def mesh_layers(mesh):
    for name in FACE_ATTRS:
        if name not in mesh.attributes:
            mesh.attributes.new(name, "INT", "FACE")
    if "hm_col" not in mesh.attributes:
        mesh.attributes.new("hm_col", "BYTE_COLOR", "CORNER")
    if not mesh.uv_layers:
        mesh.uv_layers.new(name="UVMap")


def material_for(key, folder, hash_hex, cache):
    if key in cache:
        return cache[key]
    name = "hm_t%03x_c%04x" % key
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    path = os.path.join(folder, "%s_t%03x_c%04x.png" % (hash_hex, key[0], key[1]))
    nodes = mat.node_tree.nodes
    bsdf = nodes.get("Principled BSDF")
    if os.path.exists(path):
        img = bpy.data.images.load(path, check_existing=True)
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = img
        tex.interpolation = "Closest"
        mat.node_tree.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
        mat.node_tree.links.new(tex.outputs["Alpha"], bsdf.inputs["Alpha"])
    for attr, val in (("blend_method", "CLIP"), ("surface_render_method", "DITHERED")):
        try:
            setattr(mat, attr, val)
        except (AttributeError, TypeError):
            pass
    cache[key] = mat
    return mat


def build_mesh(name, verts, polys, folder, hash_hex, mats, cache):
    """polys as in pack_hmx plus cell, mode, lo"""
    mesh = bpy.data.meshes.new(name)
    faces, starts = [], []
    for p in polys:
        order = ZORDER if len(p["v"]) == 4 else range(len(p["v"]))
        starts.append(sum(len(f) for f in faces))
        faces.append([p["v"][k] for k in order])
    mesh.from_pydata([g2b(v) for v in verts], [], faces)
    mesh.update()
    mesh_layers(mesh)
    for m in mats:
        mesh.materials.append(m)
    mesh.attributes["hm_tsb"].data.foreach_set("value", [p["tsb"] for p in polys])
    mesh.attributes["hm_cba"].data.foreach_set("value", [p["cba"] for p in polys])
    mesh.attributes["hm_mode"].data.foreach_set("value", [p["hdr"] >> 24 for p in polys])
    mesh.attributes["hm_lo"].data.foreach_set("value", [p["hdr"] & 0xFFFF for p in polys])
    mesh.attributes["hm_cell"].data.foreach_set("value", [p.get("cell", 0) for p in polys])
    uv = mesh.uv_layers[0].data
    col = mesh.attributes["hm_col"].data
    mi = []
    for i, p in enumerate(polys):
        order = ZORDER if len(p["v"]) == 4 else range(len(p["v"]))
        for j, k in enumerate(order):
            uv[starts[i] + j].uv = (p["uv"][k][0] / 256.0, 1.0 - p["uv"][k][1] / 256.0)
            c = p["rgb"][k] if k < len(p["rgb"]) else p["rgb"][0]
            col[starts[i] + j].color_srgb = (c[0] / 255.0, c[1] / 255.0, c[2] / 255.0, 1.0)
        mi.append(mats.index(material_for(tex_key(p["tsb"], p["cba"]), folder, hash_hex, cache)) if p["tsb"] or p["cba"] else 0)
    mesh.polygons.foreach_set("material_index", mi)
    mesh.update()
    return mesh


def import_area(path):
    d = json.load(open(path))
    folder = os.path.dirname(os.path.abspath(path))
    hash_hex = d["hash"]
    polys = []
    for p in d["polys"]:
        nv = len(p["v"])
        rgb = [tuple(c) for c in p["rgb"]]
        if len(rgb) < nv:
            rgb = rgb * nv
        if "uv" in p:
            uv, tsb, cba = [tuple(c) for c in p["uv"]], p["tsb"], p["cba"]
        else:
            uv, tsb, cba = [(0, 0)] * nv, 0, 0
        polys.append({"v": p["v"], "uv": uv, "tsb": tsb, "cba": cba, "rgb": rgb, "cell": p["obj"],
                      "hdr": (p["mode"] << 24) | (p["flag"] << 16) | p.get("lo", 0)})
    cache = {}
    keys = sorted({tex_key(p["tsb"], p["cba"]) for p in polys if p["tsb"] or p["cba"]})
    mats = [material_for(k, folder, hash_hex, cache) for k in keys]
    # material_index by position in mats
    ob_mesh = build_mesh("HM_Area_" + hash_hex, d["vertices"], polys, folder, hash_hex, mats, cache)
    ext_mesh = bpy.data.meshes.new("HM_Extension")
    mesh_layers(ext_mesh)
    for m in mats:
        ext_mesh.materials.append(m)
    coll = bpy.context.collection
    area = bpy.data.objects.new("HM_Area_" + hash_hex, ob_mesh)
    ext = bpy.data.objects.new("HM_Extension", ext_mesh)
    for ob in (area, ext):
        ob["hm_hash"] = hash_hex                 # a string: the hash does not fit a custom int property
        ob["hm_folder"] = folder
        coll.objects.link(ob)
    area.hide_select = True                      # the original cells are read-only
    area.lock_location = area.lock_rotation = area.lock_scale = (True, True, True)
    return area, ext


def face_data(mesh):
    """per face of a mesh: the attribute values, as lists"""
    n = len(mesh.polygons)
    out = {}
    for name in FACE_ATTRS:
        vals = [0] * n
        if name in mesh.attributes:
            mesh.attributes[name].data.foreach_get("value", vals)
        out[name] = vals
    return out


def copy_cells(area_ob, ext_ob, x0, x1, z0, z1, dx, dz):
    """copy the original's faces whose middle is inside the box (game units) into the extension, shifted by cells"""
    src, dst = bmesh.new(), bmesh.new()
    src.from_mesh(area_ob.data)
    dst.from_mesh(ext_ob.data)
    sl = {n: src.faces.layers.int.get(n) for n in FACE_ATTRS}
    dl = {n: dst.faces.layers.int.get(n) for n in FACE_ATTRS}
    suv, duv = src.loops.layers.uv.active, dst.loops.layers.uv.active
    scol, dcol = src.loops.layers.color.get("hm_col"), dst.loops.layers.color.get("hm_col")
    made = {}
    n = 0
    for f in src.faces:
        c = f.calc_center_median()
        gx, gz = c.x / SCALE, c.y / SCALE
        if not (x0 <= gx <= x1 and z0 <= gz <= z1):
            continue
        vs = []
        for v in f.verts:
            key = (v.index, dx, dz)
            if key not in made:
                made[key] = dst.verts.new((v.co.x + dx * CELL * SCALE, v.co.y + dz * CELL * SCALE, v.co.z))
            vs.append(made[key])
        try:
            nf = dst.faces.new(vs)
        except ValueError:
            continue                                 # the same face twice
        nf.material_index = f.material_index
        for name in FACE_ATTRS:
            nf[dl[name]] = f[sl[name]]
        for ls, ld in zip(f.loops, nf.loops):
            ld[duv].uv = ls[suv].uv
            ld[dcol] = ls[scol]
        n += 1
    dst.to_mesh(ext_ob.data)
    dst.free()
    src.free()
    ext_ob.data.update()
    return n


def mesh_polys(ext_ob):
    """the object's faces as (verts, polys) of pack_hmx"""
    mesh = ext_ob.data
    mesh.calc_loop_triangles()
    fd = face_data(mesh)
    uvl = mesh.uv_layers[0].data
    col = mesh.attributes["hm_col"].data if "hm_col" in mesh.attributes else None
    verts, vmap, polys = [], {}, []

    def vindex(bi):
        g = b2g(mesh.vertices[bi].co)
        if g not in vmap:
            vmap[g] = len(verts)
            verts.append(g)
        return vmap[g]

    def corner(li):
        u, v = uvl[li].uv
        c = col[li].color_srgb if col is not None else (0, 0, 0, 0)
        rgb = tuple(round(x * 255) for x in c[:3]) if c[3] > 0.5 else (128, 128, 128)
        return (clamp(int(u * 256), 0, 255), clamp(int((1.0 - v) * 256), 0, 255)), rgb

    def add(face, loops):
        nv = len(loops)
        cs = [corner(li) for li in loops]
        order = ZORDER if nv == 4 else range(nv)
        mode = (fd["hm_mode"][face] & 0x02) | (0x3D if nv == 4 else 0x35)
        polys.append({"hdr": (mode << 24) | (1 << 16) | (fd["hm_lo"][face] & 0xFFFF),
                      "v": [vindex(mesh.loops[loops[k]].vertex_index) for k in order],
                      "uv": [cs[k][0] for k in order], "rgb": [cs[k][1] for k in order],
                      "tsb": fd["hm_tsb"][face], "cba": fd["hm_cba"][face]})

    tri_of = {}
    for t in mesh.loop_triangles:
        tri_of.setdefault(t.polygon_index, []).append(t)
    for f in mesh.polygons:
        loops = list(range(f.loop_start, f.loop_start + f.loop_total))
        if len(loops) in (3, 4):
            add(f.index, loops)
        else:
            for t in tri_of.get(f.index, []):
                add(f.index, list(t.loops))
    return verts, polys


def export_extension(ext_ob, path):
    verts, polys = mesh_polys(ext_ob)
    bad = sum(1 for p in polys if not (p["tsb"] or p["cba"]))
    with open(path, "wb") as fh:
        fh.write(pack_hmx(int(ext_ob["hm_hash"], 16), verts, polys))
    return len(polys), bad


def import_base(path):
    """<hash>.base.hmx (written by the game with EF_EXPORT, next to the PNGs): HM_Base_<hash>, locked, and HM_Patched, a copy to edit"""
    hash_value, verts, polys = unpack_hmx(open(path, "rb").read())
    folder, hash_hex = os.path.dirname(os.path.abspath(path)), "%08x" % hash_value
    cache = {}
    keys = sorted({tex_key(p["tsb"], p["cba"]) for p in polys if p["tsb"] or p["cba"]})
    mats = [material_for(k, folder, hash_hex, cache) for k in keys]
    coll = bpy.context.collection
    made = []
    for name in ("HM_Base_" + hash_hex, "HM_Patched"):
        mesh = build_mesh(name, verts, polys, folder, hash_hex, mats, cache)
        ob = bpy.data.objects.new(name, mesh)
        ob["hm_hash"] = hash_hex
        ob["hm_folder"] = folder
        ob["hm_base"] = os.path.abspath(path)
        coll.objects.link(ob)
        made.append(ob)
    made[0].hide_select = True
    made[0].lock_location = made[0].lock_rotation = made[0].lock_scale = (True, True, True)
    return made


def export_patch(patched_ob, path):
    """<hash>.hmxp from HM_Patched against the base file it came from; returns the counts of make_patch"""
    hash_value, bverts, bpolys = unpack_hmx(open(patched_ob["hm_base"], "rb").read())
    verts, polys = mesh_polys(patched_ob)
    text, n = make_patch(hash_value, bverts, bpolys, verts, polys)
    with open(path, "w", newline="\n") as fh:
        fh.write(text)
    return n


if bpy:
    def find_pair(context):
        area = next((o for o in bpy.data.objects if o.name.startswith("HM_Area_")), None)
        ext = bpy.data.objects.get("HM_Extension")
        return area, ext

    class HMBTN_OT_import(bpy.types.Operator):
        bl_idname = "hmbtn.import_area"
        bl_label = "Import area (.json)"
        filepath: StringProperty(subtype="FILE_PATH")
        filter_glob: StringProperty(default="*.json", options={"HIDDEN"})

        def invoke(self, context, event):
            context.window_manager.fileselect_add(self)
            return {"RUNNING_MODAL"}

        def execute(self, context):
            import_area(self.filepath)
            return {"FINISHED"}

    class HMBTN_OT_copy_cells(bpy.types.Operator):
        bl_idname = "hmbtn.copy_cells"
        bl_label = "Copy cells"
        bl_options = {"REGISTER", "UNDO"}
        x0: IntProperty(name="x from", default=-12800)
        x1: IntProperty(name="x to", default=12800)
        z0: IntProperty(name="z from", default=6400)
        z1: IntProperty(name="z to", default=8000)
        dx: IntProperty(name="shift x (cells)", default=0)
        dz: IntProperty(name="shift z (cells)", default=1)

        def execute(self, context):
            area, ext = find_pair(context)
            if not area or not ext:
                self.report({"ERROR"}, "import an area first")
                return {"CANCELLED"}
            if context.object and context.object.mode != "OBJECT":
                bpy.ops.object.mode_set(mode="OBJECT")
            n = copy_cells(area, ext, self.x0, self.x1, self.z0, self.z1, self.dx, self.dz)
            self.report({"INFO"}, "%d faces copied" % n)
            return {"FINISHED"}

    class HMBTN_OT_texture_from_active(bpy.types.Operator):
        bl_idname = "hmbtn.texture_from_active"
        bl_label = "Texture from active"
        bl_options = {"REGISTER", "UNDO"}

        @classmethod
        def poll(cls, context):
            return context.object and context.object.type == "MESH" and context.object.mode == "EDIT"

        def execute(self, context):
            bm = bmesh.from_edit_mesh(context.object.data)
            act = bm.faces.active
            if not act:
                self.report({"ERROR"}, "no active face")
                return {"CANCELLED"}
            layers = {n: bm.faces.layers.int.get(n) for n in FACE_ATTRS}
            col = bm.loops.layers.color.get("hm_col")
            for f in bm.faces:
                if f.select and f != act:
                    for n in FACE_ATTRS[:4]:
                        f[layers[n]] = act[layers[n]]
                    f.material_index = act.material_index
                    for l in f.loops:
                        if col:
                            l[col] = act.loops[0][col]
            bmesh.update_edit_mesh(context.object.data)
            return {"FINISHED"}

    class HMBTN_OT_export(bpy.types.Operator):
        bl_idname = "hmbtn.export_extension"
        bl_label = "Export extension (.hmx)"
        filepath: StringProperty(subtype="FILE_PATH")
        filter_glob: StringProperty(default="*.hmx", options={"HIDDEN"})

        def invoke(self, context, event):
            ext = bpy.data.objects.get("HM_Extension")
            if ext:
                self.filepath = "%s.hmx" % ext["hm_hash"]
            context.window_manager.fileselect_add(self)
            return {"RUNNING_MODAL"}

        def execute(self, context):
            ext = bpy.data.objects.get("HM_Extension")
            if not ext:
                self.report({"ERROR"}, "no HM_Extension object")
                return {"CANCELLED"}
            if ext.mode != "OBJECT":
                bpy.ops.object.mode_set(mode="OBJECT")
            n, bad = export_extension(ext, self.filepath)
            self.report({"WARNING" if bad else "INFO"}, "%d polygons written%s" % (n, ", %d without a texture (use Texture from active)" % bad if bad else ""))
            return {"FINISHED"}

    class HMBTN_OT_import_base(bpy.types.Operator):
        bl_idname = "hmbtn.import_base"
        bl_label = "Import base (.base.hmx)"
        filepath: StringProperty(subtype="FILE_PATH")
        filter_glob: StringProperty(default="*.hmx", options={"HIDDEN"})

        def invoke(self, context, event):
            context.window_manager.fileselect_add(self)
            return {"RUNNING_MODAL"}

        def execute(self, context):
            import_base(self.filepath)
            return {"FINISHED"}

    class HMBTN_OT_export_patch(bpy.types.Operator):
        bl_idname = "hmbtn.export_patch"
        bl_label = "Export patch (.hmxp)"
        filepath: StringProperty(subtype="FILE_PATH")
        filter_glob: StringProperty(default="*.hmxp", options={"HIDDEN"})

        def invoke(self, context, event):
            ob = bpy.data.objects.get("HM_Patched")
            if ob:
                self.filepath = "%s.hmxp" % ob["hm_hash"]
            context.window_manager.fileselect_add(self)
            return {"RUNNING_MODAL"}

        def execute(self, context):
            ob = bpy.data.objects.get("HM_Patched")
            if not ob:
                self.report({"ERROR"}, "import a base first")
                return {"CANCELLED"}
            if ob.mode != "OBJECT":
                bpy.ops.object.mode_set(mode="OBJECT")
            n = export_patch(ob, self.filepath)
            self.report({"WARNING" if n["lost"] else "INFO"}, "patch: %d moves, %d UVs, %d faces left out, %d added%s" % (
                n["M"], n["U"], n["R"], n["A"], ", %d changes it cannot place (stacked faces)" % n["lost"] if n["lost"] else ""))
            return {"FINISHED"}

    class HMBTN_PT_panel(bpy.types.Panel):
        bl_label = "HM BTN area"
        bl_idname = "HMBTN_PT_panel"
        bl_space_type = "VIEW_3D"
        bl_region_type = "UI"
        bl_category = "HM BTN"

        def draw(self, context):
            col = self.layout.column()
            col.operator("hmbtn.import_area")
            col.operator("hmbtn.copy_cells")
            col.operator("hmbtn.texture_from_active")
            col.operator("hmbtn.export_extension")
            col.separator()
            col.operator("hmbtn.import_base")
            col.operator("hmbtn.export_patch")

    classes = (HMBTN_OT_import, HMBTN_OT_copy_cells, HMBTN_OT_texture_from_active, HMBTN_OT_export, HMBTN_OT_import_base,
               HMBTN_OT_export_patch, HMBTN_PT_panel)

    def menu_import(self, context):
        self.layout.operator("hmbtn.import_area", text="Harvest Moon BTN area (.json)")

    def register():
        for c in classes:
            bpy.utils.register_class(c)
        bpy.types.TOPBAR_MT_file_import.append(menu_import)

    def unregister():
        bpy.types.TOPBAR_MT_file_import.remove(menu_import)
        for c in reversed(classes):
            bpy.utils.unregister_class(c)

if __name__ == "__main__" and not bpy:
    selftest()
