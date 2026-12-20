# Character and prop sheets

A character made from words and drawn as the model sheet an artist works from, and props made
from words, built from parts or exported as `.glb` files, as the
[design](../../docs/character-and-prop-generators.md) says: `character.generate` reads a `brief`,
`character.sheet` draws the recipe it wrote into one PNG, `prop.generate` makes prop recipes,
materials, paint stacks, `.glb` files, 2D sprites and 3D/2D prefabs, `prop.sheet` draws a prop's
model sheet, and `model.export` writes a generated recipe as a `.glb`.

The storyboard is [character-design](../character-design/)'s: a `palette/cast` of eight colors
and a `palette/props` of wood and iron covering `props/crate.model.json` (the recipe file, not the
folder, so `storyboard.check` does not check the baked textures beside it)
([style.json](storyboard/style.json)),
and a `character_rules/cast` entry covering the `characters` folder
([design.json](storyboard/design.json)), so a generated character stays in those colors and
heights between 1.5 and 1.9 meters, and the crate's materials snap to `palette/props`.

[calls.jsonl](calls.jsonl) works the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

1. `character.generate` with `"brief": "a tall, stern old soldier with a scar, in a red coat and
   boots"` writes `characters/old_brann.character.json`. It lists the words it `understood`
   (tall, stern, old, soldier, scar, red, coat, boots) and the `clothing` it made: shirt, pants,
   boots and a coat. A word it can't use would be in `ignored`. The same name, brief and seed make
   the same file.
2. `character.sheet` draws `characters/old_brann.sheet.png`, 2048 by 1536 pixels, with six rows:
   `title` (name, role, height and the seed the recipe records), `turnaround` (front,
   three-quarter, side and back in 3D beside a ruler marked every half meter), `cutout` (the 2D
   cut-out facing right and left), `expressions` (neutral, smile, anger, surprise and blink, each
   a 3D head over the cut-out's head), `palette` (the main colors as swatches with their share and
   hex code) and `callouts` (the outfit by layer, and the props by point for a character that
   carries any). The reply gives the file's size and hash, and the palette with `in_palette`,
   which is false for a color the storyboard's palette lacks; all three are in it here.
   The drawing is on the software device, so the same recipe makes the same bytes on every machine.
   With the default `export`, the call writes six more files after the sheet, named as it is:
   the sprite sheet `old_brann.png` and its `old_brann.frames.json` (`idle` and `walk`, 8 frames
   each in 128-pixel cells), the model as `old_brann.glb` (about 10 MB, with its hand poses,
   `jaw_open`, `idle-loop` and `walk-loop`), `old_brann.scene.json` (the character placed in 3D as
   the scene's root, for another scene's entity to `"extends"`), `old_brann_2d.prefab.json` (its 2D
   cut-out) and `old_brann_sprites.prefab.json` (a `Flipbook2D` playing `idle`). Both prefabs show
   the character at one size, standing on the entity's origin. The reply adds `sprites` and `glb`.
3. `character.sheet` again with `views` and `size`: only the title and the palette, at 512 by 256,
   in a file named from `name` (`brann_small.sheet.png`). A row left out gives its space to the rest.
   `"export": ["sheet"]` writes the sheet alone.
4. A misspelt view is an error at its place in `views`, with the closest name:

```json
{"error": {"code": -32602, "data": {"path": "/views/1"},
 "message": "/views/1: expected one of \"title\", \"turnaround\", \"cutout\", \"expressions\", \"palette\", \"callouts\", got \"cutouts\"; did you mean \"cutout\"?"}}
```

## Props

5. `prop.generate` with `"kind": "crate"`, `"brief": "a tall weathered oak crate with iron bands"`,
   `seed: 1`, `"variants": ["broken", "small"]`, `"two_d": {"views": ["side", "top"]}` and
   `"ai": {"paint": true, "images": {"generator": "test"}}` shows a kind plus brief plus variants,
   palette, AI-drafted paint and refined 2D sprites. It understands `tall`, `weathered`, `oak` and
   `iron bands`, and `palette/props` snaps its `oak` and `iron` materials to `#603c20` and
   `#505056`. Because `ai.paint` is set, the call invokes `paint.draft` through
   [providers.json](providers.json), which replays the committed response in
   [props/ai.replay.jsonl](props/ai.replay.jsonl) (no network or live model needed), and writes
   `props/crate.paint.json` (`oak_body`, `iron_bands` and `weather` with `age: 0.65`, 512 pixels).
   The reply has `painted: true`: it bakes `_albedo`, `_orm` and `_normal` textures and
   `crate.standard_material.json`, embeds them in `props/crate.glb`, and writes a painted `.glb` and
   textures for each variant (`crate.broken.glb`, `crate.small.glb`) using procedural wear from the
   base's condition and each variant's own materials (only the base model uses the drafted
   `crate.paint.json`). `"broken"` is not a crate word, so it is `ignored` and drawn from
   `seed + 1`; `"small"` is understood and leans the crate smaller. `props/crate.prefab.json`
   draws `props/crate.glb`. With `"two_d": {"views": ["side", "top"]}` and
   `"ai": {"images": {"generator": "test"}}`, the call draws `props/crate.side.png` and
   `props/crate.top.png` from the painted `.glb`, refines both with the built-in `test` image
   generator (reporting `ai: {refined: 2, retried: 0, kept_render: 0}` and no warnings), and writes
   `props/crate_2d.prefab.json` (`Sprite2D`, `StaticBody2D`, and a `PolygonCollider2D` traced from
   the side sprite's alpha).
6. `prop.generate` with `"name": "Old Lantern"`, `"kind": "lantern"`, `"brief": "a brass lantern"`,
   `seed: 3`, `"export": ["recipe", "prefab", "sprites", "prefab_2d"]` and
   `"two_d": {"views": ["side", "top"]}` makes an unpainted prop (`painted: false`) with its recipe,
   materials, 3D prefab, `old_lantern.side.png`, `old_lantern.top.png`, and
   `old_lantern_2d.prefab.json`.
7. `prop.generate` with `parts` (a tray box, two handle cylinders and a wheel torus), `materials`
   (`tray` and `wheel`) and `"save_kind": "wheelbarrow"` builds a prop from scratch, adds a
   fitted `collision-convcolonly` box and saves it as `props/kinds/wheelbarrow.model.json`
   (`group: "project"`, `length` range `[0.825, 1.375]`), alongside `wheelbarrow.glb`,
   `wheelbarrow.prefab.json`, `wheelbarrow.side.png`, and `wheelbarrow_2d.prefab.json`.
8. `prop.generate` with `"name": "Barrow"`, `"kind": "wheelbarrow"` and `seed: 2` finds the saved
   kind and varies its `length` within the saved range. The reply's `size` matches the
   wheelbarrow's (`[1.5, 0.625, 0.7]`) because the handles and wheel span the x extent; the length
   change shows in `props/barrow.model.json`, the `.glb` hash, and its 2D sprite.
9. `model.export` turns the generated `props/old_lantern.model.json` into `props/old_lantern.glb`
   (29,364 bytes, 12 nodes, 244 triangles, no animations or skins, and an empty `left_out`, where a
   character's `.glb` names what it can't hold, such as its hair). The `.glb` holds its own
   buffers, so it loads anywhere with no files beside it.
10. `prop.sheet` with `"library": true` draws `props/crate.sheet.png` (2048 by 1536 pixels) with
    all five rows: `title` (name, kind, seed, size and triangle count), `turnaround` (front, 3/4,
    side and back in perspective), `variants` (`broken` and `small` in 3/4 view), `two_d`
    (orthographic side, top, 3/4 and isometric views) and `palette` (material swatches checked
    against `palette/props`), and keeps the PNG in the isolated asset library (returning its `asset`
    ID).

The sheets and props are files in the project, written with undo: one `undo` removes every file a
call wrote, and a dry run lists the files and writes none. `ctest` runs this example in a copy of
the folder under `build/dev/examples/character-and-prop-sheets/`, where the PNGs can be opened:

```bash
cli=./build/dev/tools/slash-cli/slash-cli
$cli rpc --project examples/character-and-prop-sheets < examples/character-and-prop-sheets/calls.jsonl
```

Running it there writes the recipes, the sheets and the other files (the sprites, the props'
materials, paint stacks and baked textures, the `.glb` files, the scene and the prefabs) into the
example's own folder; they are not committed, and the replies in `results.jsonl` are what `ctest`
compares.
