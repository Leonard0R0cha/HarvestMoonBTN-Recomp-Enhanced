# Map editing (experimental)

Edit the ground that the game draws **past the edge of an outdoor area** in widescreen, in Blender, and play with
your edit. Nothing here changes the area itself: not what you can walk on, not collisions, not the game's data.

> **Experimental.** A developer tool, not a feature of the game: there is no setting for it in the launcher, it is
> **not part of the build** (the launcher's bundled sources, the game folder and the releases leave `tools/blender/`
> out), and its file formats may still change. The panel in Blender has had little use; the operators behind it are
> tested (see [Status](#status)).

What you need: your own copy of the game built from this repo, [Blender](https://www.blender.org/) 4.x or newer
(headless-tested in 5.3.1), and `widescreen` on with `mapext = 1` (the default), because the extension is only drawn
outside the original 4:3 view. How the game picks the extension, and the `mapext` setting, are in
[GRAPHICS.md](GRAPHICS.md#ground-past-the-edge-made-from-the-area-itself-mapext-with-widescreen).

## How it fits together

For every outdoor area the game draws, in this order (the first that exists wins):

1. `textures/maps/<id>.hmx`: an extension you modelled, replacing everything below;
2. the extension the game makes itself from the area's own ground (`runtime/mapgen.c`, a port of
   `tools/blender/gen_extension.py` and `gen_backdrop.py`; made again each time the area is entered, nothing of it is
   stored);
3. `textures/maps/<id>.hmxp` on top of 2: a patch, only what differs (moved vertices, UVs, polygons left out or
   added).

`<id>` is the area's hash: the log says it (`map extension: ... for area 71510dab`), and so does `EF_EXPORT` below.
The farm is `71510dab`.

Two ways to change an area:

| | Patch (`.hmxp`) | Whole extension (`.hmx`) |
|---|---|---|
| Good for | fixing a few spots of the generated extension | modelling all of it yourself |
| Start from | `<id>.base.hmx`, the generated extension | `<id>.json`, the area's ground model |
| In Blender | edit `HM_Patched`, then *Export patch* | edit `HM_Extension`, then *Export extension* |
| Survives a change of the generator | yes (found by place, not by number) | no, it replaces the generated one |

Start with a patch.

## 1. Export the area from the game

Run the game with the environment variable `EF_EXPORT` set to an existing folder and go to the area (any run: each
outdoor area is written once, about a second after it is first drawn). In PowerShell:

```powershell
$env:EF_EXPORT = "C:\hm\export"; .\HarvestMoonBTN.exe
```

You get, per area: `<id>.json`, `<id>.obj`, `<id>.mtl`, `<id>.base.hmx` (the generated extension) and the texture
pages as `<id>_t<page>_c<clut>.png`. `python tools/check_area_export.py C:\hm\export\<id>.json` checks an export.
Keep the PNGs next to the other files: the add-on reads them for the textures.

## 2a. Fix the generated extension (patch)

1. In Blender: Edit > Preferences > Add-ons > Install from Disk, pick `tools/blender/hmbtn_area.py`, enable it. Open
   the 3D view's sidebar (N), tab *HM BTN*.
2. *Import base*: pick `<id>.base.hmx`. It comes in as `HM_Base_<id>` (locked) and a copy, `HM_Patched`.
3. Edit `HM_Patched`: move vertices, change UVs, delete faces, add faces (a new face takes its texture from another
   face: select that face, then *Texture from active*).
4. *Export patch* and save `<id>.hmxp` in `textures/maps/` next to the game.

Notes on what a patch can say:

- A polygon is found by place: its middle must stay within 24 units of where it was. A bigger move is written as the
  face left out and a new face added, which looks the same in the game but makes a bigger file.
- A change of a face's texture or colour is also a face left out and one added.
- Faces stacked on exactly the same middle cannot be told apart. The add-on says how many such changes it dropped.
- A patch holds none of the game's polygons or textures but the ones you added.

## 2b. Model the whole extension (`.hmx`)

1. *Import area* the `<id>.json`. The original ground comes in locked (`HM_Area_<id>`).
2. Model the extension in `HM_Extension`: *Copy cells* gives copies of original cells to start from, then extrude and
   move vertices. New faces must use one of the area's textures (*Texture from active*).
3. *Export extension* and save `<id>.hmx` in `textures/maps/`.

Delete Blender's default cube first if it is in the scene; only the objects above are exported.

Without Blender, `python tools/blender/gen_extension.py <id>.json <id>.hmx` carries the ground on from its outer edge
(a starting point; `--help` lists its options), and `tools/blender/gen_backdrop.py` goes on a far backdrop wall that the
original ends too soon for a wide view (the summit's hills: `--tsb 134 --obj-max 85`).

## 3. Play with it

Put the file in `textures/maps/` next to the game and enter the area. The file is read when the area is first drawn
in a visit: leaving and entering again picks up a change (restart the game if it does not). To see what the
generator makes where you have a `.hmx`, set `EF_NO_HMX=1`.

The log tells what each area got:

- `map extension: N polygons made for area <id>`: the generated one;
- `map extension: patch ...<id>.hmxp: A vertices moved, B UVs set, C polygons left out, D added`: your patch was applied;
- a line saying the file is not for this area, does not parse, or matches nothing: it was ignored and the generated
  extension is used.

Look for the change where the camera reaches the edge of the area: the extension is only visible past it. To try the
whole chain quickly, raise every vertex of `HM_Patched` by a lot, export, and look at an edge.

## Sharing your work

Share patches (`.hmxp`), not the rest. The `.hmx` files, the `.json`/`.obj`, and above all the texture PNGs are made
from the game's own data; do not put them in the repo, in a release or in a texture pack. A patch holds only what you
added, which is what makes it safe to pass around.

## Status

What has been run (Blender 5.3.1, December 2026):

- the add-on's operators headless, on all 52 areas of the first exports (import, edit, export a patch, apply it with the
  game's own code, compare): 51 pass; the other one hit a face stacked on another, which the add-on reported;
- a real run on the farm: `EF_EXPORT` wrote the area, the patch layer's round trip passed on it, a patch made in Blender
  was applied by the game and changed what is drawn;
- importing an area's `.json` in the panel.

Not covered: the panel's other buttons by hand, `.hmx` files made by hand in the game, other Blender versions, Linux and
macOS.

Checks you can run:

```
python tools/blender/mapgen_check.py --selfcheck                   # the patch layer, on made-up data
python tools/blender/mapgen_check.py --selfcheck <export folder> --hash <id>
python tools/blender/mapgen_check.py <export folder> --ref <folder of .hmx made by the scripts>
blender -b --factory-startup --python tools/blender/patch_blender_check.py -- <id>.base.hmx
```

The second-to-last one compares the game's generator with the scripts. A reference made before an area's options
existed (the farm's copies that fill a hole under the bridge, for one) differs by exactly those polygons.

## Files

```
tools/blender/hmbtn_area.py          the Blender add-on (import, edit, export patch / extension)
tools/blender/gen_extension.py       makes an extension without Blender (what the game's generator ports)
tools/blender/gen_backdrop.py        the far backdrop wall
tools/blender/mapgen_check.py        runs the game's generator and patch code on exports and compares
tools/blender/patch_blender_check.py the add-on's patch export, checked in headless Blender
tools/check_area_export.py           checks an EF_EXPORT folder
runtime/mapgen.c                     the generator and the patch layer, as the game runs them
```
