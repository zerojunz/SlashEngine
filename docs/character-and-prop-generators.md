# Character sheet and prop generators

The design for two generators: `character.sheet` draws a character's model sheet and sprites, and `prop.generate` makes any prop, each saved as files a game can use in 3D and in 2D. For people and agents building it.

Status: draft · Updated: 2026-12-18

## Goal

Two new commands turn a short brief into a character or a prop that works in 3D and 2D, and save everything they make as files: the engine’s recipe, a `.glb` model, PNG pictures and sprite sheets, and prefabs a scene can place.

- **Who uses it:** agents, over MCP and the CLI, and people in the editor, whose palette makes a form for any command.
- **What success looks like:**
  - one call takes “a stern old soldier” or “a weathered wooden crate” to files a game can use in 3D and in 2D;
  - the 2D and 3D forms show the same character or prop, and agents can make any prop, not only the built-in kinds;
  - without AI refinement, the same brief and seed make the same bytes on every machine;
  - the `.glb` and PNG files open in other tools, such as Blender and Godot.
- **What “character sheet” means here**: the model sheet an artist draws a character from. That is a turnaround (front, three-quarter, side and back), expressions, the palette and the height. For 2D games it also includes a sprite sheet of the character’s animation frames. It is not a role-playing stats sheet.

## What the engine already has

Most of the pieces exist, so this work is mostly about joining them up. The gaps are a brief for characters, prop recipes, 2D sprites drawn from 3D, and `.glb` export of rigged models.

| Piece | What it does today | What this work uses it for |
| --- | --- | --- |
| `.character.json` recipes | Build into a rigged 3D model (`build_character`) and a 2D side-on cut-out (`character_cutout`) | The character itself |
| `character.generate` | Writes a recipe from a name and a seed, kept unlike the rest of the cast, within the storyboard’s `character_rules` | Gains a `brief` in words |
| `face.generate` | Reads a brief (“a stern old soldier with a scar”) into face controls, marks and a style | The face part of a character brief |
| `face.portrait` | Draws a recipe front, three-quarter, side or as a cut-out into a PNG, with ARKit expressions | The sheet’s views and its row of expressions |
| `review::turntable` | Draws a model from four sides on the software device | Prop turnarounds |
| `.model.json` recipes | Parametric models of CSG shapes, bevels, parameters, variants, attachment points and checks | The prop recipe |
| `.paint.json` stacks | Layers and weathering (rust, dust, moss) by one `age` | Briefs such as “weathered” or “rusty” |
| `sprite.sheet` | Packs frames into an atlas and a `.frames.json`; can snap pixels to a palette and redraw outlines | 2D sprite sheets and a pixel-art option |
| `model.cleanup` | Writes a `.glb`, but refuses models with skins | Prop export; characters need a path that keeps skins |
| `prefab.save` | Writes an entity as a `.prefab.json` | Prefabs to place in scenes |
| Storyboard rules | Palettes, budgets and `character_rules` | What generated things are checked against |

## The character sheet generator

A new `character.sheet` command draws a character recipe’s model sheet into one PNG and, for 2D games, a sprite sheet. `character.generate` gains a `brief`, so one call goes from words to a recipe.

The figures stand in for the software renders; `views` decides which rows appear.

**What the sheet holds.** By default it is one 2048 × 1536 PNG, drawn on the software device so the bytes match on every machine:

1. A title row: name, role, faction, height and seed, set with the engine’s own text layout.
2. The 3D turnaround: front, three-quarter, side and back, full body, beside a height ruler. It uses the same lens and lights as `face.portrait`.
3. The 2D row: the side-on cut-out facing right and facing left.
4. Expressions: neutral, smile, anger, surprise and blink. These are head close-ups in 3D and the cut-out’s profile in 2D, moved by ARKit’s shapes.
5. The palette: the recipe’s main colors as swatches with hex codes, each marked if the storyboard’s palette lacks it.
6. Callouts: outfit layers and props by name.

`views` picks the rows, and `size` and `background` set the frame.

**The sprite sheet for 2D games.** `sprites` draws the cut-out playing animations, frame by frame:

- The frames are packed with `sprite.sheet`’s packer into a PNG and a `.frames.json`, ready for `Flipbook2D`.
- Characters have no walk or idle animation today, only hand poses. This adds built-in idle and walk cycles for the humanoid rig, keyed on both the 3D bones and the cut-out’s.
- A project’s own animation can replace them. A 3D `.anim.json` drives the model, and with it the sprites drawn `from: "model"`. An animation of the cut-out’s bones drives the cut-out’s frames. Nothing converts 3D bone tracks onto the cut-out.
- `from: "model"` draws the 3D model as sprites from a fixed camera instead: side, three-quarter top-down, or 4 or 8 directions. This suits games that use pre-rendered sprites.
- `pixel_art` snaps each frame to the palette and redraws its outline, as `sprite.sheet`’s `generate` does.

**A brief for `character.generate`.** The words lean height, build, outfit and colors. Words about the face go through `face.generate`’s reader. The same name, brief, seed and project make the same file. Everything stays within the storyboard’s `character_rules`.

**AI refinement** (see Approaches):

- `ai.look` has a language model draft the recipe’s colors, garment materials and face marks from the brief. The draft is a merge patch checked against `character_rules`, so the game, the `.glb`, the sheet and the sprites all change together.
- `ai.images` refines the sheet’s views and each sprite frame, each held to its render’s outline and palette.
- Frames are refined in order, each from the one before, as `sprite.sheet`’s `generate` does, so a walk cycle stays one character.
- The rig, the face’s shape and the 3D body stay the recipe’s.
- Painted characters come later. Character recipes have no paint field, and their primitive body parts share one texture space.

## The prop generator

A new `prop.generate` command makes any prop an agent asks for, as a `.model.json` recipe. 16 built-in kinds give a head start. Anything else comes from parts the agent writes, a model’s draft or image-to-model. 2D sprites are drawn from the same model, so the 2D and 3D forms always match.

**Kinds.** A kind is a model recipe with `parameters`, attachment points, size ranges and a new `words` table. The table maps brief words to parameter values and to parts turned on or off. The 16 built-in kinds ship inside the engine in that form:

| Group | Kinds |
| --- | --- |
| Containers | crate, barrel, chest, sack, pot |
| Furniture | table, chair, stool, shelf, bed |
| Fixtures | lamp post, lantern, sign, fence segment |
| Nature | rock, stump |

**Props outside the kinds.** An agent can make any prop, with or without a kind:

- **`parts`:** the calling agent describes the prop itself as recipe parts: shapes, sizes, bevels, arrays, materials and named points. The command checks and builds them, then does the rest: materials, paint, variants, the 3D and 2D forms, the prefabs and the sheet. No service is called.
- **A `brief` alone, with `ai.recipe`:** a language model from `providers.json` drafts the parts. Each draft is checked as `parts` are and sent back with its problems until one builds, as `paint.draft` does. This serves the editor’s prompt panel and games, where no agent writes parts.
- **A `brief` alone, with `ai.model`:** for organic shapes that CSG builds poorly, such as a plush toy or a gnarled root. An image generator draws a concept from the brief and image-to-model makes the mesh. The recipe written then holds that `.glb` as its one part, with its size checks and a ground point, so sheets and the 2D forms work as for any prop.
- **`save_kind`:** keeps any prop as a new kind in the project’s `props/kinds/`, so later calls use it by name with their own briefs and seeds.

**The brief.** Words lean the template, as `face.generate` reads its brief:

- sizes and shapes: “tall”, “squat”, “round”, “long”;
- materials: wood, iron, stone, cloth, painted, each a `.standard_material.json` tinted toward the storyboard’s palette;
- condition: “weathered”, “rusty” or “mossy” become a `.paint.json` weathering layer by one `age`;
- parts: “with iron bands”, “no lid” or “three shelves” turn template parts on, off or up.

The reply lists the words it `understood` and `ignored`. Each part stays a parameter in the recipe, so an agent can tune it afterwards with `asset.refine`’s `parameters` or by editing the recipe.

**Variants.** `variants` writes several seeded forms into the one recipe’s `variants` (“crate::broken”, “crate::small”). A scene picks a variant by path, as recipes already allow.

**The 3D form.** The recipe, a `.glb` through `model.cleanup` (ground pivot, collision as a convex hull or hulls), and a `.prefab.json` holding a `Model3D`, a static body and that collision. An unpainted prop’s prefab draws the recipe, so an edit to the recipe shows at once. A painted or AI-made prop’s prefab draws its `.glb`, which holds the look the recipe can’t.

**Painted props.** Paint bakes into textures over a model’s texture coordinates, and a recipe’s parts overlap there, since each CSG shape maps its own. So `prop.generate` paints the `.glb`: `model.cleanup` unwraps it with xatlas (a new option, as today it only unwraps surfaces with no coordinates), then `paint.bake` bakes the stack onto it. Each painted variant gets a `.glb` of its own, such as `crate.broken.glb`. After someone edits a painted prop’s recipe, `prop.generate` with `recipe` makes every other file again from it.

**The 2D form.** `two_d` draws what the 3D prefab draws (the recipe, or the painted or AI-made `.glb`) on the software device into a PNG with a transparent background:

- `view` is `side` (platformers), `top` (top-down), `three_quarter` (most RPGs) or `isometric`;
- `pixels_per_meter` sets its scale, and `pixel_art` snaps it to the palette with an outline;
- shading is `lit` (the turnaround’s lights) or `flat` (one color per face, for a hand-drawn look);
- it writes a `.prefab.json` holding a `Sprite2D`, a static body and a `PolygonCollider2D` traced from the sprite’s alpha.

**The prop sheet.** `prop.sheet` draws a prop’s turnaround, its variants, its 2D views and its palette into one PNG, the same way `character.sheet` does for characters.

## Saving and exporting

Everything either generator makes is a file in the project, written with undo. An `export` list picks which files to write; by default it writes all of them. The recipe stays the source: every other file can be made again from it.

| File | Character | Prop | Opens in |
| --- | --- | --- | --- |
| Recipe | `characters/<name>.character.json` | `props/<name>.model.json`, plus its `.standard_material.json` and `.paint.json` | SlashEngine (editable, rebuilds the rest) |
| Sheet | `<name>.sheet.png` | `<name>.sheet.png` | Any image viewer |
| 3D model | `<name>.glb`, rigged, with hand poses, idle and walk | `<name>.glb`, with collision; one more per painted variant, such as `<name>.broken.glb` | Blender, Godot, Unity, any glTF viewer |
| 2D sprites | `<name>.png` and `<name>.frames.json` | `<name>.<view>.png` per view | Any image tool; `Flipbook2D` and `Sprite2D` |
| 3D prefab | `<name>.scene.json`, a scene with a `root` that other scenes instance, since a placed character has children (eyes, twist bones, hair, cloth) | `<name>.prefab.json` | SlashEngine scenes |
| 2D prefab | `<name>_2d.prefab.json`, the live `Character2D` cut-out, and `<name>_sprites.prefab.json`, a `Flipbook2D` playing the sprite sheet | `<name>_2d.prefab.json` | SlashEngine scenes |

How writing works:

- Files are staged through `Session::stage_file`, so a failed call writes nothing and one undo removes the lot.
- `dry_run` returns the list of files without writing any.
- `out` sets the folder; names come from `name`.
- Characters’ `.glb` files need a new `model.export`. It writes any model the engine loads (character, creature, vehicle or prop recipes) as `.glb`, keeping skins and animations, which `model.cleanup` refuses today.
- `library: true` also keeps the files in the asset library, so other projects find them with `asset.search`.
- Game exports ship these files like any other game data. Project history records each call as one entry.

## Approaches

Approach C is the pick. The engine’s recipes make every character and prop, and AI services refine the look on top when a call asks for them.

| Approach | Look | Same result every run | Cost and setup | 2D matches 3D |
| --- | --- | --- | --- | --- |
| A. The engine’s own recipes | Clean and stylized: shapes, bevels, CSG, paint layers | Yes, byte for byte | None; works offline and in CI | Yes, drawn from one recipe |
| B. AI services through the asset library: image generators for sheets and sprites, image-to-model for 3D | Richer and more varied; any prop from words | No | API keys, network, a cost per call; characters come unrigged | No, drawn separately |
| **C. A, refined by AI when asked** (chosen) | A’s by default, richer when asked | Yes without `ai` | B’s costs, only when used | Yes: refinements are held to the render |

**How C works.** An `ai` object on `character.sheet`, `prop.generate` and `prop.sheet` turns on each kind of refinement. Without it, nothing calls a service and the output is A’s.

- **`ai.paint`, for props:** a language model writes the look as a `.paint.json` stack through `paint.draft`: materials and wear. Characters use `ai.look` instead, a draft of their recipe’s colors and materials (see the character sheet generator).
- **`ai.images`:** an image generator refines each 2D output (sheet views, sprites, prop views) through `asset.refine`. Each result is held to the render’s outline and palette, as `sprite.sheet` holds its frames. A result whose silhouette overlaps the render by less than `min_overlap` (default 0.8, `sprite.check`’s overlap) is made again, up to `review` times.
- **`ai.model`, for props only:** an image-to-model generator makes the mesh from a concept image, which `asset.generate` takes as `image`. With a recipe (a kind, `parts` or `ai.recipe`), the concept is the recipe’s three-quarter render, so the mesh keeps the recipe’s size and proportions. With a brief alone, an image generator draws the concept from the brief. `review` has a vision model check the result against the brief, and `model.cleanup` fits it to the triangle budget, a ground pivot and collision. The prefab draws the result; the recipe stays the source and the fallback.
- **Characters skip image-to-model.** Its meshes come unrigged, and rigging them afterwards loses the face’s expressions, the cloth and the hair.
- **Every AI result is kept in the asset library**, with the render as its parent, so `asset.refine` and feedback work on it.
- **Tests and the example use the `test` generator and a replay file**, so CI stays offline and exact.

One alternative I rejected: drawing 2D props natively with `Polygon2D` shapes. That doubles every template and the two forms drift apart. Characters keep their native 2D cut-out, which already exists.

## Commands, code, tests and example

There are four new commands and one changed. None joins the core MCP tool list; agents load them by group, so the benchmark’s setup cost stays the same.

| Command | New or changed | What it does |
| --- | --- | --- |
| `character.generate` | Changed | Gains `brief` |
| `character.sheet` | New | Draws the sheet and the 2D sprite sheet, and writes the prefabs and the `.glb`; `ai` refines the look |
| `prop.generate` | New | Makes any prop from a kind, the agent’s `parts` or a brief, then writes the recipe, materials, paint, variants, the 3D and 2D forms and their prefabs; `ai` drafts or refines it, and `save_kind` keeps it as a kind |
| `prop.sheet` | New | Draws a prop’s sheet |
| `model.export` | New | Writes any model the engine loads as `.glb`, keeping skins and animations |

**Where the code goes:**

- Prop templates and the brief reader go in `engine/scene3d/src/prop.cpp`, behind `slash/scene3d/prop.hpp`.
- The commands go in `engine/command/src/character.cpp` and a new `prop.cpp`. A shared `sheet.cpp` lays out views, text and swatches.
- Idle and walk cycles go beside the hand poses in `engine/scene3d/src/character.cpp`, with the cut-out’s in `engine/world/src/character.cpp`.
- 2D views are drawn in a private `Session` through `canvas::capture`, with an orthographic `Camera3D`, as `face.portrait` and `vfx.preview` do.

**Tests:**

- Without `ai`, the same name, brief and seed make the same bytes.
- Every built-in kind builds, validates and stays within its triangle budget.
- Brief words land in `understood` or `ignored`.
- A bad shape or field in `parts` fails at its JSON Pointer, with the closest name. A saved kind is found by name.
- The `ai` paths run on the `test` generator and a replay file:
  - refined frames keep their overlap with the render;
  - a drafted recipe with problems goes back to the model;
  - image-to-model output is cleaned to the budget.
- Colliders traced from sprites hold their outlines.
- A character’s `.glb` loads back with its skin and animations.
- A painted prop’s `.glb` has texture coordinates that don’t overlap, and its 2D form shows the paint.
- A character’s scene, instanced in another, brings its children; its cut-out prefab poses and its sprite prefab plays.
- One undo removes every file; `dry_run` writes none.

**The example:** `examples/character-and-prop-sheets` makes a character from a brief, then draws its sheet and its walking sprite sheet. It also makes:

- a crate with two variants and a lantern;
- a wheelbarrow from the agent’s own `parts`, saved as a kind;
- the crate’s paint and sprites, refined with the `test` generator.

The props are drawn in side and top-down 2D, and everything is exported as `.glb`. `expected.txt` prints each file with its size and hash.

**Docs:**

- [commands.md](reference/commands.md) gets a Props section, `character.sheet` and `model.export`.
- [scene-format.md](reference/scene-format.md) covers characters’ built-in animations.
- The design, the roadmap, the reference pages and the examples index get an entry. AGENTS.md is an index and stays as it is.

## Decisions

These were settled on 2026-12-17:

1. A character sheet is the model sheet plus a 2D sprite sheet, not a role-playing stats sheet.
2. All four 2D views ship: side-on, top-down, three-quarter and isometric. Sprites are smooth by default, pixel art when asked.
3. The 16 kinds above come first. More built-in kinds come in later PRs, and agents add their own with `save_kind`.
4. Approach C: the engine’s recipes, refined by AI services when a call asks.
5. Agents make props outside the kinds, from their own `parts`, a model’s draft or image-to-model.
6. The editor reaches these commands through its palette. A dedicated panel comes later.
7. Work starts once project history’s phase 4 merges, before its phases 5 and 6.

Calls made in this design, open to change:

- Characters get AI through `ai.look` and `ai.images`. Painted characters come later; image-to-model is for props.
- Painted and AI-made props draw their `.glb`, painted on an xatlas unwrap; unpainted props draw their recipe.
- A prop made by `ai.model` from a brief alone gets a recipe that holds its `.glb`.
- A character’s 3D form is a scene with a `root`, since it has children. Its 2D form is two prefabs: the live cut-out and the sprite sheet.
- A project’s 3D animation drives the model and the sprites drawn from it. Nothing converts it onto the cut-out.
- `min_overlap` defaults to 0.8.
- A kind is a model recipe with a `words` table; project kinds live in `props/kinds/`.
- One `.glb` exporter, `model.export`, rather than loosening `model.cleanup`.

## Phases and PRs

The work is five PRs under one roadmap item: item 31 under “Agent-built worlds and smart NPCs”, after project history.

PR 1 adds the example with the character sheet, and each later PR extends it; PR 5 adds refinement on the `test` generator. Each PR brings its own tests and docs.
