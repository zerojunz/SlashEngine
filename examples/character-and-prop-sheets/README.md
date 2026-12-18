# Character and prop sheets

A character made from words and drawn as the model sheet an artist works from, as the
[design](../../docs/character-and-prop-generators.md) says: `character.generate` reads a `brief`,
and `character.sheet` draws the recipe it wrote into one PNG. Props come in later PRs: here
`model.export` writes a prop as a `.glb`, from a recipe written by hand until `prop.generate`
writes such recipes from a brief.

The storyboard is [character-design](../character-design/)'s: a `palette/cast` of eight colors
([style.json](storyboard/style.json)) and a `character_rules/cast` entry covering the `characters`
folder ([design.json](storyboard/design.json)), so a generated character stays in those colors and
heights between 1.5 and 1.9 meters.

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

5. `model.export` turns `props/stool.model.json`, a recipe written by hand (a round oak seat on
   four iron legs, with no variants), into `props/stool.glb`. The reply gives the file as `out`
   and in `files` (20,108 bytes), its 2 nodes and 192 triangles, no animations or skins, and an
   empty `left_out`, where a character's `.glb` names what it can't hold, such as its hair. The
   `.glb` holds its own buffers, so it loads anywhere with no files beside it. `undo` removes it.

The sheets are files in the project, written with undo: one `undo` removes every file a call
wrote, and a dry run lists the files and writes none. `ctest` runs this example in a copy of the
folder under `build/dev/examples/character-and-prop-sheets/`, where the PNGs can be opened:

```bash
cli=./build/dev/tools/slash-cli/slash-cli
$cli rpc --project examples/character-and-prop-sheets < examples/character-and-prop-sheets/calls.jsonl
```

Running it there writes the recipe, the sheets and the other files (the sprites, the `.glb`
files, the stool's included, the scene and the prefabs) into the example's own folder; they are
not committed, and the replies in `results.jsonl` are what `ctest` compares.
