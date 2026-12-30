# Command-line tools

SlashEngine has three programs, built into `build/<preset>/tools/`:

Status: current · Updated: 2026-12-07

- **`slash-cli`** runs games, checks scenes and projects, calls commands, serves them over HTTP
  and exports games.
- **`slash-mcp`** serves the engine's commands to MCP clients over stdio.
- **`slash-game`** runs a game project exactly as its export would.

They all print results to stdout as JSON and logs to stderr as JSON lines, one object per line, so
their output can always be parsed. Run either with `--help` (or `slash-cli help`) for the same
usage text as below.

## Exit codes

| Code | Meaning |
| --- | --- |
| `0` | Success |
| `1` | The command ran and failed: an invalid scene or project, a command error, a scene that is not canonical under `--check`, a failed export |
| `2` | Usage error: an unknown subcommand, flag or platform, or a missing value |

## slash-cli

### version

```bash
slash-cli version
```

Prints `{"name":"SlashEngine","version":"0.1.0"}`.

### run

Starts the engine and ticks the world at a fixed rate.

```bash
slash-cli run [options]
```

| Flag | Meaning |
| --- | --- |
| `--headless` | Run with no window or GPU. Requires `--ticks` |
| `--ticks <n>` | Stop after `n` fixed ticks |
| `--hz <rate>` | Fixed tick rate in Hz (default 60) |
| `--vsync <mode>` | `disabled`, `enabled` (default), `adaptive` or `mailbox`; see [project-format.md](project-format.md) |
| `--max-fps <n>` | Frames per second at most, 0 to 1000; `0` (default) means no cap |
| `--driver <name>` | The render driver: `auto` (default), `vulkan`, `metal`, `d3d12`, `opengl`, `opengl_es`, `webgpu` (web exports only) or `null`, as [`rendering.driver`](project-format.md). A GPU driver falls back to `opengl` where its backend doesn't work, unless the project's [`rendering.fallback_to_opengl`](project-format.md) is `false` |
| `--scene <file>` | Load a `.scene.json` file before the first tick |
| `--save <file>` | Save the scene to this file after the last tick, making its folder if needed |
| `--record <file>` | Record the run to a [`.replay.json`](scene-format.md#replays) file inside the project, written when the game stops |
| `--record-warmup <file>` | Add the GPU pipelines the run made to a `.warmup.json` file inside the project when the game stops, keeping those it lists, for [`rendering.warm_up`](project-format.md#pipeline-warm-up); the summary's `pipelines` gives the `file`, how many it now `listed`, and how many the run `made` and made `on_demand`, while a frame waited. Not with `--headless`, which has no GPU |
| `--editor` | Open the [editor](editor.md) round the game, as `edit` does |
| `--debug-overlay` | Show the [debug panel](#the-debug-overlay) from the start; F3 shows and hides it |
| `--debug-collisions` | Draw every collision shape over the world |
| `--serve` | Serve the running game over HTTP between ticks (see [serve](#serve)) |
| `--port <n>` | Port for `--serve` (default: any free port) |
| `--token <token>` | Bearer token for `--serve` (default: random) |
| `--project <dir>` | Project folder for `--serve`, `--record` and `--autopilot` (default `.`) |
| `--autopilot` | Connect to [Autopilot](autopilot.md)'s agent service, which plays the game; ticks keep to real time, so `--headless` needs no `--ticks` |
| `--autopilot-run <kind>` | Ask it for a run (`verify`, `goal`, `explore` or `auto`), then exit with the run's code: 0 passed, 2 denied or bugs, 3 inconclusive, 1 error |
| `--autopilot-prompt <text>`, `--autopilot-minutes <n>` | The run's claim, goal, brief or prompt, and how long it plays |
| `--autopilot-url <url>`, `--autopilot-token <token>` | Where the agent service listens and the bearer token to send; see [autopilot.md](autopilot.md#running-it) |
| `--autopilot-agent <role>`, `--autopilot-turns <n>` | Play the run with [SlashEngine's own agent](autopilot.md#slashengines-own-agent) on a role or provider from providers.json, in at most this many turns (default 60), instead of Autopilot's service; headless runs then tick as fast as they can |
| `--autopilot-report-dir <dir>` | Where `result.json` and the report go (default `.slash/autopilot/<time>/` in the project) |
| `--autopilot-connect-timeout <s>`, `--autopilot-stay-open`, `--autopilot-share`, `--autopilot-no-media` | How long to wait for it, staying open after the result, sharing the run with Autopilot's developers and sending no pictures |

Without `--headless` it opens a window and runs until the window is closed or `--ticks` is
reached. With no display, set `SDL_VIDEO_DRIVER=dummy` to run the windowed path anyway.

```bash
slash-cli run --headless --ticks 60 --scene tests/data/basic.scene.json
```

```json
{"entities":3,"headless":true,"quit_requested":false,"renderer":"null","ticks":60}
```

`renderer` names the device that drew the window: `metal`, `d3d12`, `vulkan`, `opengl` (OpenGL
3.3) or `opengl_es` (OpenGL ES 3.0), or
`null` when headless or when no GPU backend works (a warning in the log says why). The window shows the
scene's [sprites](scene-format.md#built-in-components) over the default gray, drawn between
ticks as the game moves (see [`rendering.interpolation`](project-format.md)). The keyboard,
mouse, touches and gamepads press the [input actions](project-format.md#input-actions) of the
project folder's `project.json`, or only the built-in `ui_*` actions without one. Its
[sound](scene-format.md#audio) plays on the default output device; with none, a warning says so
and the game runs silent. Headless runs mix sound but play it nowhere. With the project's
`audio.input_enabled`, [microphone](scene-format.md#microphone) players record the default
microphone; headless, they hear silence or what `audio.input` plays.

With `--serve`, the result also carries the server's `url`, and the game takes the `play` and
`pause` commands: while paused it keeps serving requests but does not step the world, and
`--ticks` still counts the loop's ticks. It also takes
[`display.list`, `display.set`, `perf.stats` and `debug.overlay`](commands.md#display), which
list the displays, change V-Sync and the frame cap while it runs, report frame pacing and show
the debug overlay.

Every 15 ticks it checks the files the game has loaded and reloads the ones that changed: an
edited prefab or instanced scene updates its instances and keeps their overrides (see
[hot reload](../concepts.md#assets)).

With `--autopilot`, [Autopilot](autopilot.md), an agent that plays games to find bugs, check
claims and reach goals, plays the game through SlashEngine's port of its Godot plugin. With
`--autopilot-run`, the run's result ends the game, the result carries `autopilot` (its
`exit_code`, `report_dir` and the agent service's `result`) and the exit code is the run's:

```bash
slash-cli run --headless --project . --autopilot-run verify --autopilot-prompt "Start starts the game"
```

```json
{"autopilot":{"exit_code":0,"report_dir":".slash/autopilot/20261102T171500Z","result":{"kind":"verify","verdict":"CONFIRMED"}},"entities":8,"headless":true,"quit_requested":true,"renderer":"null","ticks":2214}
```

With `--autopilot-agent <role>`, SlashEngine's own agent plays the run instead, with a model from
providers.json, and the result adds what it played with:

```bash
slash-cli run --headless --scene main.scene.json --autopilot-run verify \
    --autopilot-prompt "The HUD counts every coin" --autopilot-agent playtester
```

```json
{"autopilot":{"exit_code":2,"report_dir":".slash/autopilot/20261103T041200Z","result":{"agent":{"input_tokens":3000,"model":"llama3.2","output_tokens":150,"play_seconds":2.2,"turns":3},"bugs":[],"detector_findings":[],"direct_changes":[],"evidence":["After walking 2 s the HUD read Coins 4/3."],"exit_code":2,"kind":"verify","outcome":"DENIED","summary":"The HUD counts out of 3 but the level has 4 coins.","verdict":"DENIED"}},"entities":8,"headless":true,"quit_requested":true,"renderer":"null","ticks":142}
```

With `--record`, everything the player and any served agent do is recorded from the first tick,
and the result carries the [`replay.stop`](commands.md#replaystop) reply as `replay`.
[`replay.run`](commands.md#replayrun) plays the file back in any session:

```bash
slash-cli run --headless --ticks 90 --scene tests/data/basic.scene.json --record runs/basic.replay.json
slash-cli call replay.run '{"path": "runs/basic.replay.json"}'
```

```json
{"entities":3,"headless":true,"quit_requested":false,"renderer":"null","replay":{"commands":0,"inputs":0,"path":"runs/basic.replay.json","ticks":90},"ticks":90}
{"end":90,"matched":true,"start":0,"tick":90}
```

#### The debug overlay

F3 shows and hides a panel in the window's top left corner, for the person watching the game:

- the frame rate and average frame time, the tick, and whether the game plays or is paused;
- the entity count and what the last frame drew (sprites, tiles, particles, lights, controls
  and collision shapes);
- the mouse's position over the game, with the IDs of the bodies and areas whose shapes are
  under it;
- Pause (Play while paused), Step and Shapes buttons.

The buttons run the `pause`, `play` and `step` commands through the game's session, as an agent
would, so a recording keeps the steps and `undo` takes one back. Shapes draws every `Collider2D`
and `PolygonCollider2D` over the world, whether or not the panel shows. The game never sees F3,
or clicks and touches on the panel. An agent shows the panel and the shapes with
[`debug.overlay`](commands.md#debugoverlay), and sees the shapes itself in
[`frame.capture`](commands.md#framecapture) with `collisions`. Headless runs draw nothing, so
the flags change nothing there.

### edit

Opens the [editor](editor.md): the game in a viewport, its entities, an inspector for every
field, a console and command bar, and Play, Stop, Step, Undo, Redo and Save. Everything else is
Headless Mode.

```bash
slash-cli edit [<scene>] [options]
```

With `--attach [<session>]` it opens on a session that is already running instead, such as an
agent's `slash-mcp`: the newest one in the project that serves an editor, or the one named
(`slash-cli watch --list` lists them). The editor then shows that session's world as it changes,
and sends it every edit, undo and Play; `--scene` and `--record` don't go with it. See
[from Headless Mode](editor.md#from-headless-mode-any-time).

The first argument, when it isn't an option, is the scene to open, as `--scene`. It takes
[run](#run)'s options except the `--autopilot` ones and `--debug-overlay` and
`--debug-collisions` (the editor takes the input the overlay would), and starts paused, in edit mode. With
`--headless --ticks <n>` it lays the panels out in a 1280 x 720 window that isn't there, ticks,
and adds `editor` ([`editor.state`](commands.md#editorstate)) to run's summary:

```bash
slash-cli edit main.scene.json --headless --ticks 3
```

```json
{"editor":{"entities":2,"mode":"edit","playing":false,"selection":[],"viewport":{"position":[240.0,40.0],"size":[680.0,500.0]}},"entities":2,"headless":true,"quit_requested":false,"renderer":"null","ticks":3}
```

### scene validate

Checks a scene, a `.prefab.json` file, a [`.frames.json`](scene-format.md#sprite-frames) file, a
[`.material.json`](scene-format.md#materials) file, a [`.anim.json`](scene-format.md#animations)
file, a [`.animtree.json`](scene-format.md#animation-trees) file, a [`.particles.json`](scene-format.md#process-materials) file, a [`.tileset.json`](scene-format.md#tile-sets) file, a [`.font.json`](scene-format.md#fonts)
file, a [`.theme.json`](scene-format.md#themes) file, an
[`.audio.json`](scene-format.md#audio-streams) file, a
[`.bus_layout.json`](scene-format.md#bus-layouts) file, a
[`.replay.json`](scene-format.md#replays) file, a [`.test.json`](scene-format.md#tests) file, a
[`.score.json`](scene-format.md#scores) file, a
[`.navmesh.json` or `.navmesh2d.json`](scene-format.md#navigation-meshes-and-polygons) file, a
[`.npc.json`](scene-format.md#npcs) brain, a
[`.quest.json`](scene-format.md#quests) or [`.dialogue.json`](scene-format.md#dialogue) file, a
[`.blocks.json`](scene-format.md#mesh-libraries) file, a
[`.lightmap.json`](scene-format.md#baked-lightmaps) file, a
[`.voxellight.json`](scene-format.md#voxelgi) file, a
[`.standard_material.json`](scene-format.md#material-files) file (and that its textures
decode), a [`.texture.json`](scene-format.md#procedural-textures) file, a
[`.scatter.json`](scene-format.md#scatter-rules) file, a
[`.pcg.json`](scene-format.md#procedural-graphs) graph, a
[`.physics_material.json`](scene-format.md#physics-materials-and-fields) file, a
[`.ragdoll.json`](scene-format.md#ragdoll-profiles) profile, a
[`.foliage.json`](scene-format.md#foliage) type, a [`.groom.json`](scene-format.md#hair-and-fur)
groom, a [`.character.json`](scene-format.md#characters) recipe (and that its model builds), a
[`.face.json`](scene-format.md#faces) face, a
[`.creature.json`](scene-format.md#creatures) recipe (and that its model builds), a
[`.vehicle.json`](scene-format.md#vehicle-recipes) recipe (and that its model builds), a
[`.damage.json`](scene-format.md#damage-profiles) profile, a
[`.vfx.json`](scene-format.md#visual-effects) recipe, a [`.fluid.json`](scene-format.md#fluids)
recipe, a [`.water.json`](scene-format.md#water) recipe, or a
[model](scene-format.md#models) (`.gltf`, `.glb`, `.obj`, `.fbx`, `.blend`, USD, Alembic or a `.model.json`
recipe), and lists every error, each with its JSON Pointer path. Exit code 1 if the file is invalid. The [prefabs](scene-format.md#prefabs) and
[scenes](scene-format.md#instanced-scenes) a file extends, the tile sets its layers use, the animation libraries and trees its players and trees use, the navigation meshes and polygons its regions place, the brains its NPC agents name, the mesh libraries its grid maps use, the maps its terrains read and the project's window size and theme are read from its
project: the nearest folder above it with a `project.json`, else the current folder. A `.blend`,
USD or Alembic file, and one a scene's `Model3D` names, is converted with the artist's own Blender first
if it hasn't been (`SLASH_BLENDER_PATH`; see [Blender models](scene-format.md#blender-models)).

```bash
slash-cli scene validate <file>
```

```json
{"entities":3,"valid":true}
```

For a prefab the result counts its `components` instead of `entities`, for a `.frames.json` or
`.anim.json` file its `animations`, for a `.animtree.json` file its `nodes` (each blend tree's
output node among them), for a `.tileset.json` file its `tiles`, for a `.theme.json`
file its `types`, for a `.bus_layout.json` file its `buses`, for a `.replay.json` file the
`ticks` it covers, for a `.test.json` file its `tests`, for a `.score.json` file its `bars`,
`tracks` and `notes`, for a `.navmesh.json` or `.navmesh2d.json` file its `polygons`, for a `.npc.json` file its `goals` and `actions` and, as `warnings`, goals no chain of actions reaches from the facts' defaults and actions no plan uses, for a `.quest.json` file its `stages`, for a `.dialogue.json` file its `lines`, for a `.blocks.json` file its `items`, for a `.lightmap.json` file its `users`, for a `.texture.json` file the `width` and `height` it makes, for a `.scatter.json` file its `layers`, for a model its `meshes`, `materials`, `images` and `bounds` (the corners
of the box its parts fill, in meters), for a `.font.json`, `.audio.json` or `.particles.json` file nothing more, and for a `.material.json` file the
`instructions` its graph compiles to, of the 64 a material can run. A material with a
[shader](scene-format.md#shaders) has no graph: its shader is compiled, and each error in it is
reported at `/shader` with the shader file and line.

```json
{"instructions":5,"valid":true}
```

Each [`TileLayer2D`](scene-format.md#tile-map-layers) in a scene or prefab must use a tile set
that loads, and its legend and rows must name tiles there:

```json
{"errors":[{"message":"the tile set has no tile named \"watr\"; did you mean \"water\"?","path":"/entities/map/components/TileLayer2D/legend/w"}],"valid":false}
```

Each [`Animator`](scene-format.md#animations) must use a library that loads, with the
animation it names, and its `targets` must name every target the library's tracks use:

```json
{"errors":[{"message":"no entity for target \"sword\", which hero.anim.json's tracks name; add it to targets; did you mean \"swrd\"?","path":"/entities/hero/components/Animator/targets"}],"valid":false}
```

Each [`AnimationGraph`](scene-format.md#animation-trees) must use a tree and libraries that load,
with every animation and filter track the tree names, a `root_motion_track` some animation
moves, `parameters` the tree has with values they take and `targets` for every target the
tracks use, and a deterministic tree needs a `RESET` key for each value track:

```json
{"errors":[{"message":"hero.animtree.json has no parameter \"speed/blend_amout\"; did you mean \"speed/blend_amount\"?","path":"/entities/hero/components/AnimationGraph/parameters/speed~1blend_amout"}],"valid":false}
```

A scene's [controls](scene-format.md#ui-and-text) must lay out as written: each `children`
entry names a control with no other parent and doesn't make a loop, an entity has one
container, theme override names are ones the control's types have, style box overrides are
valid, and themes, theme type variations, fonts and textures load:

```json
{"errors":[{"message":"a control can't be its own child","path":"/entities/body/components/Widget/children/0"},{"message":"Label has no colors item \"font_colour\"; did you mean \"font_color\"?","path":"/entities/hint/components/Widget/theme_override_colors/font_colour"}],"valid":false}
```

Each `GpuEmitter2D`'s [`sub_emitter`](scene-format.md#sub-emitters) must name another emitter
that no emitter whose ID sorts first already has, without looping back or making a chain of more
than 8:

```json
{"errors":[{"message":"\"sparks\" is already the sub-emitter of \"rockets\"","path":"/entities/zebra/components/GpuEmitter2D/sub_emitter"}],"valid":false}
```

A theme file's types must be control types or variations of them, with the items those types
have:

```json
{"errors":[{"message":"Label has no colors item \"font_colour\"; did you mean \"font_color\"?","path":"/types/Label/colors/font_colour"}],"valid":false}
```

A model is checked as `Model3D` loads it: a file that doesn't load is one error at `""`
saying why, and an image beside it that can't be read or decoded is one at its
`/images/<index>/uri`:

```json
{"errors":[{"message":"it requires the extension KHR_draco_mesh_compression, which isn't read; export it without that extension","path":""}],"valid":false}
```

A bus layout's effects must be [types the engine has](scene-format.md#effects), with their
fields, and each bus must send to a bus before it:

```json
{"errors":[{"message":"expected one of \"amplify\", \"low_pass_filter\", ... \"stereo_enhance\", got \"revreb\"; did you mean \"reverb\"?","path":"/buses/1/effects/0/type"}],"valid":false}
```

Components of the game's own [code](#build) are checked too: in full against its library when it
is built, otherwise by the names and fields its sources declare with `SLASH_COMPONENT`, with any
value accepted.

When the project has a
[storyboard](storyboard-format.md#storyref), each `StoryRef` ID must name one of its entries:

```json
{"errors":[{"message":"unknown storyboard entry \"character/pilto\"; did you mean \"character/pilot\"?","path":"/entities/player/components/StoryRef/ids/0"}],"valid":false}
```

### scene format

Rewrites a scene, prefab, `.frames.json`, `.material.json`, `.anim.json`, `.animtree.json`,
`.particles.json`, `.tileset.json`,
`.font.json`, `.theme.json`, `.audio.json`, `.bus_layout.json`, `.replay.json`, `.test.json`,
`.score.json`, `.navmesh.json`, `.navmesh2d.json`, `.npc.json`, `.quest.json`, `.dialogue.json`,
`.blocks.json`, `.lightmap.json`, `.voxellight.json`, `.standard_material.json`, `.texture.json`,
`.scatter.json`, `.pcg.json`, `.physics_material.json`, `.ragdoll.json`, `.foliage.json`,
`.groom.json`, `.damage.json`, `.model.json`, `.character.json`, `.face.json`, `.creature.json`,
`.vehicle.json`, `.vfx.json`, `.fluid.json` or `.water.json` file in
[canonical form](scene-format.md#canonical-form).

```bash
slash-cli scene format <file>
slash-cli scene format --check <file>    # change nothing; exit 1 if not canonical
```

Formatting a scene or prefab with components of the game's own code needs that code
[built](#build), since it loads the file into a world.

Models are left as the tools that made them wrote them: formatting one is a usage error (exit
code 2).

### schema

Prints a JSON Schema: for scene or prefab files (generated from the registered components), for
[`.frames.json` files](scene-format.md#sprite-frames), for
[`.material.json` files](scene-format.md#materials), for
[`.anim.json` files](scene-format.md#animations), for
[`.animtree.json` files](scene-format.md#animation-trees), for
[`.particles.json` files](scene-format.md#process-materials), for
[`.tileset.json` files](scene-format.md#tile-sets), for [`.font.json` files](scene-format.md#fonts),
for [`.theme.json` files](scene-format.md#themes), for
[`.audio.json` files](scene-format.md#audio-streams), for
[`.bus_layout.json` files](scene-format.md#bus-layouts), for
[`.replay.json` files](scene-format.md#replays), for [`.test.json` files](scene-format.md#tests),
for [`.score.json` files](scene-format.md#scores), for
[`.navmesh.json` and `.navmesh2d.json` files](scene-format.md#navigation-meshes-and-polygons), for
[`.npc.json` brains](scene-format.md#npcs), for [`.quest.json` files](scene-format.md#quests), for
[`.dialogue.json` files](scene-format.md#dialogue), for
[`.blocks.json` files](scene-format.md#mesh-libraries), for
[`.lightmap.json` files](scene-format.md#baked-lightmaps), for
[`.voxellight.json` files](scene-format.md#voxelgi), for
[`.model.json` recipes](scene-format.md#model-recipes), for
[`.standard_material.json` files](scene-format.md#material-files), for
[`.texture.json` files](scene-format.md#procedural-textures), for
[`.scatter.json` files](scene-format.md#scatter-rules), for
[`.physics_material.json` files](scene-format.md#physics-materials-and-fields), for
[`.pcg.json` graphs](scene-format.md#procedural-graphs), for
[`.ragdoll.json` profiles](scene-format.md#ragdoll-profiles), for
[`.foliage.json` types](scene-format.md#foliage), for
[`.groom.json` grooms](scene-format.md#hair-and-fur), for
[`.damage.json` profiles](scene-format.md#damage-profiles), for
[`.character.json`](scene-format.md#characters), [`.face.json`](scene-format.md#faces),
[`.creature.json`](scene-format.md#creatures) and [`.vehicle.json`](scene-format.md#vehicle-recipes)
recipes, for [`.vfx.json`](scene-format.md#visual-effects),
[`.fluid.json`](scene-format.md#fluids) and [`.water.json`](scene-format.md#water) recipes, for
[storyboard files](storyboard-format.md),
for [`project.json`](project-format.md), for [`export_presets.json`](project-format.md#export-presets),
for [`sdk.json`](sdk-format.md), for [`.plugin.json` files](project-format.md#plugins), for
[`providers.json`](providers.md) or for a
[benchmark task's `task.json`](benchmark.md#tasks).

```bash
slash-cli schema scene
slash-cli schema prefab
slash-cli schema frames
slash-cli schema material
slash-cli schema animation
slash-cli schema animtree
slash-cli schema particles
slash-cli schema tileset
slash-cli schema font
slash-cli schema theme
slash-cli schema audio
slash-cli schema bus_layout
slash-cli schema replay
slash-cli schema test
slash-cli schema plugin
slash-cli schema score
slash-cli schema navmesh
slash-cli schema navmesh2d
slash-cli schema npc
slash-cli schema quest
slash-cli schema dialogue
slash-cli schema blocks
slash-cli schema lightmap
slash-cli schema voxel_light
slash-cli schema model
slash-cli schema standard_material
slash-cli schema texture
slash-cli schema scatter
slash-cli schema pcg
slash-cli schema physics_material
slash-cli schema ragdoll
slash-cli schema foliage
slash-cli schema groom
slash-cli schema character
slash-cli schema face
slash-cli schema creature
slash-cli schema vehicle
slash-cli schema damage
slash-cli schema vfx
slash-cli schema fluid
slash-cli schema water
slash-cli schema abilities
slash-cli schema storyboard
slash-cli schema project
slash-cli schema presets
slash-cli schema sdk
slash-cli schema providers
slash-cli schema bench
```

### docs

Writes the engine's reference as Markdown from `engine.describe {"full": true}`. Run on a game
(`--project`), the pages take in the game's own components and systems too.

```bash
slash-cli docs [--out <dir>] [--strict] [--project <dir>]
```

| Flag | Meaning |
| --- | --- |
| `--out <dir>` | Folder for the pages. Default `api-docs`. |
| `--strict` | Exit 1 if a component, field, command or param has no description. |

It writes four pages, sorted by name so the same engine writes the same bytes:

| Page | What it holds |
| --- | --- |
| `README.md` | The engine's version, what the other pages hold and the session's capabilities. |
| `components.md` | Each component's doc and a table of its fields: type, limits, default and doc. A struct inside a component (a menu's items, a joint's axes) gets a section of its own, which the field links to. |
| `commands.md` | Each command's description, the capabilities it needs and a table of its params, nested ones by their paths (`cleanup.up`, `messages[].role`). |
| `systems.md` | The systems a world runs, in the order they run, with their priorities. |

It prints the pages it wrote and what lacks a description:

```json
{"pages":["api-docs/README.md","api-docs/components.md","api-docs/commands.md","api-docs/systems.md"],"undocumented":[]}
```

`undocumented` names each hole as `component X`, `field X.y` (a nested struct's member by the
struct's name), `command x.y` or `param x.y.z`. The `cli_docs_strict` test runs it with
`--strict`, so every component, field, command and param the tools register has a description,
and CI uploads the pages it writes as the `engine-reference` artifact. Members of a struct inside
a component are described with `ComponentType::describe` by their path: `"items[].text"`.

### project validate

Checks a folder's `project.json`, its `export_presets.json` if there is one, the theme its
`ui.theme` names, the [plugin files](project-format.md#plugins) its `plugins` lists, the bus
layout its `audio.bus_layout` names, the [translation
files](project-format.md#localization) its `localization` lists (each must load,
with its problems by line), the [icons](project-format.md#icons)
it and its presets name (each must be a square image), its storyboard with [`storyboard.check`](commands.md#storyboardcheck), its
texture graphs with [`texture.check`](commands.md#texturecheck), and
its [SDK packages](sdk-format.md#sdk-check) (their `sdk.json` files, the presets' `sdks` and the
files in the packages, not keys or downloads) and its [`providers.json`](providers.md) if
there is one, and lists every error with its file and JSON
Pointer path. Exit code 1 if any is invalid. Storyboard warnings, such as a link to a file
that does not exist yet, are listed under `warnings` and do not fail. The folder defaults to `.`.

```bash
slash-cli project validate tests/data/game
```

```json
{"valid":true}
```

```json
{"errors":[{"file":"project.json","message":"no file \"ui/gmae.theme.json\"","path":"/ui/theme"}],"valid":false}
```

```json
{"errors":[{"file":"export_presets.json","message":"unknown platform \"wbe\"; did you mean \"web\"?","path":"/presets/web/platform"},{"file":"export_presets.json","message":"secrets are read from environment variables, never from export_presets.json; \"slash-cli schema presets\" lists the variables","path":"/presets/windows-signed/windows/certificate_password"}],"valid":false}
```

### test

Runs the project's [`.test.json` tests](scene-format.md#tests) headless with
[`test.run`](commands.md#testrun) and prints only the checks that failed. Exit code 1 if any
did. Paths are files and folders inside the project; with none, every test file runs, and so
does [`storyboard.check`](commands.md#storyboardcheck).

```bash
slash-cli test [path...] [--project <dir>] [--test <name>]...
```

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | The project folder (default `.`) |
| `--test <name>` | Run only the test with this name; repeat it for more |

```json
{"failed":[],"passed":3,"tests":3}
```

```json
{"failed":[{"file":"tests/main.test.json","message":"expected 1 item, got 0 items: []","path":"/tests/crate_lands/steps/0/expect/entities","test":"crate_lands","tick":600}],"passed":0,"tests":1}
```

### bench

Runs the [agent benchmark](benchmark.md): plays each task's tool calls through the MCP server
in a fresh copy of its project, runs its checks, and prints the calls and estimated tokens each
task cost. Exit code 1 if a call or check failed or, with `--baseline`, if a number grew past
the baseline.

```bash
slash-cli bench [--tasks <dir>] [--task <name>]... [--work <dir>] [--baseline <file>]
                [--tolerance <fraction>] [--update]
slash-cli bench --live <providers.json> [--role <name>] [--max-turns <n>] [--task <name>]...
slash-cli bench runtime [--scene <name>]... [--driver <name>] [--width <px>] [--height <px>]
                        [--warmup <n>] [--frames <n>] [--scale <float>] [--out <file>]
                        [--baseline <file>] [--tolerance <fraction>] [--list]
```

`slash-cli bench runtime` runs five procedural medium/large engine scenes to measure load time,
frame timings, draw counts, and memory (see [Runtime benchmark](benchmark.md#runtime-benchmark)).

| Flag | Meaning |
| --- | --- |
| `--tasks <dir>` | The folder of tasks (default `bench/tasks`) |
| `--task <name>` | Run only this task; repeat it for more |
| `--work <dir>` | Where each task's project is copied before it runs (default `build/bench`) |
| `--baseline <file>` | Compare with this baseline and list what grew under `regressions` |
| `--tolerance <fraction>` | How far tokens may grow past the baseline (default `0.05`) |
| `--update` | Write the numbers to the `--baseline` file instead of comparing |
| `--live <providers.json>` | Have a model do each task from its prompt instead, and report the calls and tokens it took ([live runs](benchmark.md#live-runs)) |
| `--role <name>` | The role or provider in that file (default: its `default` role, or its only provider) |
| `--max-turns <n>` | Replies the model may take per task (default 20) |

```json
{"failed":[],"regressions":[],"setup":{"instructions":2897,"tool_definitions":19145,"tools":85},"tasks":{"add-enemy":{"calls":3,"read":35,"tokens":117,"written":82}},"total":{"calls":3,"tokens":117}}
```

```json
{"failed":[{"message":"expected 168, got 200.0","path":"/checks/1/expect/entities/0/components/Transform2D/position/1","task":"raise-crates"}],"regressions":[],"setup":{"instructions":2897,"tool_definitions":19145,"tools":85},"tasks":{"raise-crates":{"calls":4,"read":362,"tokens":555,"written":193}},"total":{"calls":4,"tokens":555}}
```

### call

Runs one [command](commands.md) and prints its result.

```bash
slash-cli call <command> [params] [options]
```

`params` is a JSON object, or `-` to read it from stdin. Left out, it is `{}`.

| Flag | Meaning |
| --- | --- |
| `--scene <file>` | Open this scene first, or start a new one that will be saved there (with a warning on stderr, in case the path is misspelled) |
| `--save` | Save the scene after the command succeeds |
| `--project <dir>` | Folder that scene paths are relative to (default `.`) |
| `--allow <list>` | Capabilities: `read`, `edit`, `run`, `filesystem`, `build`, `network` or `all` (default `all`) |
| `--openxr-runtime <manifest>` | An OpenXR runtime's `.json` manifest for the loader to use in place of the active runtime, as `XR_RUNTIME_JSON`, which the loader ignores in elevated processes on Windows (`xr::set_openxr_runtime`) |

```bash
slash-cli call world.query '{"with": ["Transform2D"]}' --scene tests/data/basic.scene.json
```

```json
{"count":1,"entities":["player"],"truncated":false}
```

A failed command prints `{"error": {"code", "message", "data"}}` to stdout and exits with 1.
In a project with a [history](history.md#what-is-recorded), calls append to one writer per machine
and project, so a burst of calls from one agent records one change.

### rpc

Serves commands as [JSON-RPC 2.0](protocols.md#json-rpc), one message per line on stdin and
stdout, until stdin closes. Takes `--scene`, `--project`, `--allow` and `--openxr-runtime` as `call` does.

```bash
echo '{"jsonrpc":"2.0","id":1,"method":"entity.get","params":{"id":"player","omit_defaults":true}}' \
    | slash-cli rpc --scene tests/data/basic.scene.json
```

```json
{"id":1,"jsonrpc":"2.0","result":{"components":{"Transform2D":{"position":[64.0,32.0],"rotation":0.5}},"id":"player"}}
```

### serve

Serves commands over [HTTP](protocols.md#http) on this machine until stopped (Ctrl+C), with no
window and no ticking. Use `run --serve` to serve a running game instead. Edited prefab and
asset files reload while it runs.

| Flag | Meaning |
| --- | --- |
| `--scene <file>` | Open this scene first |
| `--port <n>` | Port (default: any free port) |
| `--token <token>` | Bearer token clients must send (default: random) |
| `--project <dir>` | Project folder (default `.`) |
| `--allow <list>` | Capabilities to grant (default `all`) |
| `--openxr-runtime <manifest>` | An OpenXR runtime's manifest to use, as `call`'s |

It prints where it listens, and writes the same to `.slash/server.json`:

```json
{"endpoint_file":".slash/server.json","host":"127.0.0.1","port":18765,"token":"t0k","url":"http://127.0.0.1:18765"}
```

### watch

Opens a window on what an agent's session is doing: its world as it is now, redrawn whenever the
agent changes it, with a bar naming the session and the agent's last command and an outline round
each entity its commands touched, green round what it made and amber round what it changed,
fading after a few seconds ([watching agents](watching-agents.md#the-watch-window)). The window
reads the session through its read-only watch server, so it never changes the agent's world.
With `--text`, `--json` or `--once` it follows the session's [work journal](watching-agents.md)
instead, a line per command in plain words, until the session ends or Ctrl+C. With `--browser` it
opens the session's [watch page](watching-agents.md#the-watch-page) in the browser instead, and
with `--url` prints its link (`{"session": ..., "url": ...}`). Watch any session in the project,
whichever agent runs it.

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | Project folder (default `.`) |
| `--session <id>` | Which session (default: the newest live one, else the newest journal) |
| `--text` | Lines in plain words rather than the window |
| `--json` | The journal's lines as JSON rather than the window |
| `--browser` | Open the watch page of a running session in the browser rather than the window |
| `--url` | Print the watch page's link rather than opening anything |
| `--last <n>` | `--text` and `--json`: lines to show first (default 20) |
| `--once` | Print the last lines and stop |
| `--driver <name>` | The window's graphics driver, as `run`'s (default `auto`) |
| `--headless` | No window: follow the session and print a summary at the end (tests) |
| `--ticks <n>` | Stop after this many ticks, 60 a second (default: until the window closes) |

The window prints a summary when it closes: the session, the journal lines and worlds it read,
the entities shown and those outlined last.

```text
13:05:03  claude-code  entity.create {"id":"crate"}  +crate
13:05:04  claude-code  read: entity.get, world.query x3
```

### work

`work digest` prints what the project's sessions did in a dozen lines; `--json` prints the whole
[`work.digest`](commands.md#workdigest) result. `work list` prints each session's journal with
its size and whether its session runs.

The rest read and use a session's [checkpoints](watching-agents.md#checkpoints), the newest live
session's unless `--session` names one:

- `work checkpoints`, `work compare` and `work timeline` read the checkpoints from the project
  history, so with history off they print `project history is off; checkpoints are kept in it`
  and exit 1.
- `work checkpoints` prints one line a checkpoint (number, time, label or reason, how many files
  the session wrote since the previous one); `--json` prints
  [`work.checkpoints`](commands.md#workcheckpoints)' result, whose `files` are the files the
  session wrote since the previous checkpoint.
- `work compare [<a>] [<b>]` prints [`work.compare`](commands.md#workcompare)'s result from
  checkpoint `a` (default: the one before `b`) to `b` (default: the last).
- `work restore <n>` puts the files the session wrote back as they were at checkpoint `n`,
  removing those it made after, and first keeps them as they are now as a new files-only
  checkpoint, so a restore can be undone by restoring that one. It restores through
  [`history.restore`](commands.md#historyrestore), and refuses while any session in the project
  runs, a session that wrote more than 1,000 paths and a session that wrote no files in the
  history. It reads the session's writes from the history logs of every machine. It prints
  `files` (`written` and `removed` counts and the first 50 `paths`), the checkpoint that kept the
  files (`kept`) and `overwritten` (a `count` and up to 50 `paths`) for files whose bytes differ
  from the session's last write of them and from the checkpoint's version, which the restore puts
  the session's version back over (not what an earlier restore of the session's checkpoints left
  when no edit has touched the file since, so undoing a restore lists none).
  The session and checkpoint number are checked before anything is opened; with history off it
  prints `project history is off; checkpoints are kept in it` and exits 1, as `work video` does.
- `work video --out <file.ivf>` encodes the checkpoints' frames as an AV1 video with
  [`video.encode`](commands.md#videoencode), `--fps` of them a second.
- `work timeline --out <file.png>` writes the checkpoints' frames in one picture and prints
  [`work.timeline`](commands.md#worktimeline)'s result with `out` for the `png`.
- `work report [--since <when>]` writes one HTML page of the session's work with
  [`work.report`](commands.md#workreport) and prints its path.

`work pause "<why>"`, `work resume` and `work note "<text>"` [steer](watching-agents.md#steering)
a running session, the newest unless `--session` names one, through its watch server, as
[`work.pause`](commands.md#workpause), [`work.resume`](commands.md#workresume) and
[`work.note`](commands.md#worknote); `work plan` prints its [plan](commands.md#workplan) (`--json`
as JSON):

```text
Build the boss room, 2 of 3 steps done; next: Run the tests
1. [x] Lay out the floor
2. [x] Place the boss
3. [ ] Run the tests
```

```text
1  15:06:47  scene.save  (1 file)
2  15:06:47  crate placed
3  15:06:47  scene.save  (1 file)
```

```json
{"files":{"paths":["main.scene.json"],"removed":0,"written":1},"kept":5,"restored":3,"session":"20261122-150646-d839","snapshot":"b7d2e901"}
```

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | Project folder (default `.`) |
| `--since <time>` | `digest`: a duration (`45m`, `3h`, `2d`) or a UTC time (default `3h`) |
| `--session <id>` | `digest`: one session only; the others: which session (default: the newest live one) |
| `--json` | `digest`, `checkpoints`, `plan`: JSON rather than lines |
| `--out <file>` | `video`: the `.ivf` file to write, in the project |
| `--fps <n>` | `video`: checkpoints a second, 1 to 240 (default 1) |

### history

The project's [history](history.md) from a terminal, in a session of its own that writes through
the machine's call writer, as [`call`](#call) does. Each prints JSON on stdout. Except `serve`
(which needs no project), with history off (`project.json`'s `history.mode`, or no `project.json`)
each prints `{"error": {"code": -32002, "message": "project history is off"}}` and exits 1.

- `history log` prints [`history.log`](commands.md#historylog)'s reply, newest change first.
  `--client`, `--path`, `--entity` and `--since` filter it, `--limit` sets how many (1 to 200,
  default 20), `--before <id>` pages on from the `next` ID a reply gave, and `--snapshots` lists
  snapshots instead of changes.
- `history show <id>` prints [`history.show`](commands.md#historyshow)'s reply for a change or
  entry ID (a unique prefix of 4 or more hex digits); `--paths` leaves the values out.
- `history snapshot "<label>"` (1 to 200 characters, as `history.restore` takes) keeps every
  tracked file as a snapshot under the client `slash-cli`, with no world and no frame. It prints the snapshot's short ID, its label, how many
  files it lists, how many objects it newly stored and `unsaved_elsewhere`, the running sessions
  whose worlds hold edits no file has, which it can't keep. Each is also a warning on stderr.
- `history restore <snapshot>` puts a snapshot's files back (its full ID, a unique hex prefix, `start`
  or an exact label), first keeping the project as it is as a files-only snapshot labelled
  `before restoring <label>` (cut to 200 characters), so a restore can be restored. `--path` limits it to some files
  (repeat it for more) and `--dry-run` says what would change and changes nothing: it prints the
  session's dry-run wrapper, `{"changes":…,"dry_run":true,"result":…}`, with `history.restore`'s
  reply as `result`, keeps no snapshot and writes no file. Otherwise it prints
  [`history.restore`](commands.md#historyrestore)'s reply and `kept`, that snapshot's short ID.
  - It refuses with `-32005`, naming the session and its client (in `data` with its host), while
    any other session runs in the project.
  - It refuses a dropped world (`dropped: unsaved world`, from `history log --snapshots`) with
    `-32002` at `/snapshot`, with or without `--path`, before keeping anything: a dropped world has no files, and a terminal's
    session ends with the command, so only a running session can keep it open (`history.restore`
    there).
  - Any other failure prints the failing command's own code and `data`, as `call history.restore`
    does. One after the "before restoring" snapshot was kept says so in its message and in
    `data.kept`.
  - A snapshot's unsaved world is not kept (a terminal holds none), so it warns on stderr when the
    snapshot had one (a dry run too), and says the entry records a world nothing keeps.
  - Everything it writes is recorded under the client `slash-cli`.

```text
$ slash-cli history snapshot "before the boss room"
{"files":10,"id":"d1ff37cf","label":"before the boss room","stored":3,"unsaved_elsewhere":[]}
$ slash-cli history restore "before the boss room"
{"files":{"paths":["notes.txt"],"removed":0,"written":1},"kept":"0d41ec22","label":"before the boss room","snapshot":"d1ff37cf","world":null}
$ slash-cli history restore "before the boss room" --dry-run
{"changes":{},"dry_run":true,"result":{"files":{"paths":["notes.txt"],"removed":0,"written":1},"label":"before the boss room","snapshot":"d1ff37cf","world":null}}
$ slash-cli history restore start
{"error":{"code":-32005,"data":{"client":"claude-code","host":"slash-mcp","session":"20261216-212650-4f2a"},"message":"session 20261216-212650-4f2a (claude-code) is running; restore once no agent is working in the project"}}
```

- `history resolve <file>` rebuilds one file cleanly from the history store (starting from the
  `start` snapshot and replaying entries in causal order), never feeding conflicted working-tree
  bytes (such as git `<<<<<<<` markers) into the merge. Any unrecorded local edits in the working
  file are discarded when rebuilding from the merged history store. It updates the file index so
  the next scan doesn't record a duplicate outside edit.
  - `--dry-run` checks what would be written and changes nothing.
  - If history itself still has an unresolved conflict on `<file>`, it prints the error with
    `data.conflicts`, writes nothing, and exits 1.
  - If a live session has `<file>` open as its scene, it refuses with `-32005`, naming the session
    and its client.
  - Unsafe, ignored, or unknown paths fail with exit 1.
- `history compact --before <date>` deletes old intermediate objects from before `<date>` (a UTC
  date `YYYY-MM-DD`, UTC timestamp, or duration such as `7d`), while keeping all snapshot objects
  (`start`, checkpoints, user snapshots, including world and frame objects), all objects referenced
  by entries at or after `<date>` (including dropped worlds), all open conflict objects, and the
  latest live version of every tracked file. Logs and snapshot manifests are never deleted.
  - On a shared store, have teammates sync before running `compact` so older intermediate objects
    are only dropped once everyone has caught up (overridden missing objects are skipped when a
    later live entry covers them).
  - `--dry-run` reports `removed_objects`, `freed_bytes` and `kept_objects` without deleting.
  - It refuses with `-32005` while any live session is running in the project.

- `history serve --dir <folder> [--host <address>] [--port <n>] [--token-env <var>] [--token <token>]`
  serves a history store folder over HTTP until stopped (Ctrl+C or `SIGTERM`), so teammates can
  push and pull with [`history.sync`](commands.md#historysync) and automatic sync in shared mode.
  It makes the store folder if missing, reads the bearer token from `--token`, then from the
  variable `--token-env` names (`SLASH_HISTORY_TOKEN` by default), and otherwise generates a random
  token. It prints one JSON line to stdout with where it listens, the token, the store folder and
  the variable name:

```json
{"dir":"/srv/slash-history","token":"9f2c...","token_env":"SLASH_HISTORY_TOKEN","url":"http://127.0.0.1:7701"}
```

  Requests from web pages (with an `Origin` header) and without the bearer token get 403 and 401.
  The server speaks plain HTTP; over the internet, put it behind HTTPS (a reverse proxy).

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | Project folder (default `.`) |
| `--client`, `--path`, `--entity`, `--since`, `--limit`, `--before`, `--snapshots` | `log`: filters, page size, the next page, snapshots in place of changes |
| `--paths` | `show`: file paths only, no values |
| `--path <p>`, `--dry-run` | `restore`: only these paths (repeatable); change nothing |
| `--dry-run` | `resolve`: check without writing; `compact`: report without deleting |
| `--before <date>` | `compact`: delete intermediate objects strictly older than this date, UTC time, or duration |
| `--dir <folder>` | `serve`: the team's history store folder, made if missing (required) |
| `--host <address>` | `serve`: where to listen (default `127.0.0.1`; `0.0.0.0` or `::` for every network interface) |
| `--port <n>` | `serve`: port from `0` to `65535` (default `0`, any free port) |
| `--token-env <var>` | `serve`: environment variable holding the bearer token (default `SLASH_HISTORY_TOKEN`); keeps the token out of process listings |
| `--token <token>` | `serve`: bearer token teammates send (default: `--token-env`, else random; prefer `--token-env` so the token stays out of process listings) |

### init

Sets a game folder up for Claude Code, Codex, Cursor, opencode, Antigravity, Hermes Agent and
OpenClaw. See
[concepts.md](../concepts.md#agent-setup-files) for what each file is for.

```bash
slash-cli init [dir]
```

| Flag | Meaning |
| --- | --- |
| `--force` | Replace files that already exist (by default they are skipped) |
| `--mcp-command <cmd>` | How agents launch `slash-mcp` (default `slash-mcp`, found on `PATH`) |

```json
{"created":["project.json","AGENTS.md","CLAUDE.md",".mcp.json",".cursor/mcp.json",".codex/config.toml","opencode.json",".agents/mcp_config.json",".slash/agents/hermes.yaml",".slash/agents/openclaw.json",".claude/skills/slashengine/SKILL.md",".agents/skills/slashengine/SKILL.md",".github/workflows/export.yml","scenes/main.scene.json","src/game.cpp","tests/main.test.json","storyboard/glossary.json","storyboard/work.json",".gitignore"],"skipped":[]}
```

The `project.json` it writes is named after the folder, points at `scenes/main.scene.json` and
names `src` as its [gameplay sources](project-format.md#gameplay-code). `src/game.cpp` is starter
code, a `Spin` component and the system that turns entities with it, and `AGENTS.md` tells
agents how to change it and [build](#build) it.
The starter [storyboard](storyboard-format.md) records the game's title in the glossary and an
open task to fill in the rest, and `AGENTS.md` and the skill tell agents to call
`storyboard_brief` before a task and `storyboard_check` after it. `tests/main.test.json` is a
starter [test](scene-format.md#tests) that runs the main scene for a second, and `AGENTS.md` and
the skill tell agents to run `test_run` after a change and add tests as they build. `AGENTS.md`
also links the engine's [examples](../../examples/README.md) at the commit the project pins.

`.github/workflows/export.yml` exports the game for every platform on GitHub Actions, each on a
native runner, runs each export headless and uploads the results. It runs
`slash-cli project validate` and `slash-cli test` first, so a change that breaks the storyboard
or a test fails the run. It pins
the engine to the commit `init` ran from (`SLASHENGINE_REF`), or to its version tag when that
commit is unknown.
An existing `.gitignore` is never replaced, even with `--force`: `init` adds the `.slash/` and
`build/` lines if they are missing and lists the file under `updated`.

### import

Converts a game made with Godot 4, Unity or Unreal Engine 5 into a SlashEngine project, with
each script turned into a storyboard task to port it to C++. From Godot: its scenes, sprite frames, animations, tile
sets, themes, bus layouts, input map and settings, from its project folder or from the game as
Godot exported it. From Unity: its scenes, prefabs, sprites,
tile maps, Animator controllers and clips, cameras, 2D physics and joints, sounds, audio mixers,
UI, input and settings. From Unreal: its levels' meshes, lights, sky and fog, cameras, physics,
volumes and sounds, both input systems and settings, read through its own Unreal Editor. It runs
[`project.import`](commands.md#projectimport) and prints the same report;
[godot-import.md](godot-import.md), [unity-import.md](unity-import.md) and
[unreal-import.md](unreal-import.md) say what converts to what.

```bash
slash-cli import <folder|file> [options]
```

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | The SlashEngine project to import into (default `.`); it needn't exist yet |
| `--unpack-to <dir>` | For an exported game or a Unity build, also write the Godot or Unity project unpacked from it to this folder of the project, and use its assets there |
| `--unreal-editor <path>` | For an Unreal project, the Unreal Editor to export it with: its `UnrealEditor-Cmd` or its engine folder (default `SLASH_UNREAL_EDITOR`, else one the Epic Games Launcher installed) |
| `--dry-run` | Print the report and the files it would write; write nothing |

`<folder>` holds the Godot project's `project.godot`, or the Unity project's `Assets/` and
`ProjectSettings/`. A folder inside the project stays where it is: the converted files are
written beside the originals and use their textures, sounds and fonts. A folder anywhere else is
copied in, its assets and scripts keeping the paths they had under `res://` or in the Unity
project (`Assets/...`). Either way `project.json`, `storyboard/work.json` and the full report,
`import/godot.json` or `import/unity.json`, are written at the top of the project; an existing
`project.json` keeps its other settings, and importing again keeps each task's status.

```bash
slash-cli import ~/games/coin-run-godot --project coin-run
```

```json
{"converted":{"assets":5,"input_actions":3,"scenes":2,"sprite_frames":2},"engine":"godot","files":15,"main_scene":"main.scene.json","project":"Coin Run","report":"import/godot.json","scripts":[{"entities":0,"script":"game_state.gd","task":"task/port-game-state"},{"entities":1,"script":"main.gd","task":"task/port-main"},{"entities":2,"script":"player.gd","task":"task/port-player"}],"unsupported":[{"count":1,"what":"autoload","where":"project.godot: GameState","why":"autoloads are gameplay code; see the storyboard task"},{"count":1,"what":"file type .svg","where":"icon.svg","why":"textures are PNG, JPEG or BMP files; save it as PNG"},{"count":1,"what":"node type Timer","where":"main.tscn: Timer","why":"timers are gameplay code: count the ticks in a C++ system"}]}
```

`<file>` is a game exported with Godot 4: its `.pck` file, or its executable with the pack
inside. The game is unpacked back into the Godot project it was made from (binary scenes and
resources as `.tscn` and `.tres` text, script tokens as source, `project.binary` as
`project.godot`, imported textures as PNG files, sounds as WAV, Ogg and MP3 files and fonts as
the files they were), then converted as a project folder is; the report's `unpacked` says what
came back. With `--unpack-to`, the unpacked project is written to that folder and the import
uses its assets there; without it, only the assets come along. Unpack only games you made or
have the rights to: nothing here breaks encryption, so a pack encrypted with the game's own key
is refused.

```bash
slash-cli import ~/Downloads/jumper.pck --project jumper --unpack-to godot
```

`<folder|file>` can also be a game built with Unity: its folder (with `<Game>_Data/`), its
executable, a macOS `.app`, a web build's folder, an Android build's `assets/bin/Data` or an
`.apk` or `.ipa` file. [AssetRipper](https://github.com/AssetRipper/AssetRipper) rebuilds the
Unity project it was made from in `<project>/.slash/import/unity/`, the scripts of Unity's
packages get the GUIDs they have in every Unity project, and the project is converted as one made
in Unity; the report's `unpacked` names the platform, scripting backend and Unity version and
lists what didn't come back, such as the code of an IL2CPP build's scripts. AssetRipper is GPL
3.0, so it only ever runs as a program of its own: `SLASH_ASSETRIPPER` names it, else the first
import installs it as the `assetripper` toolchain. A build with encrypted bundles is refused.

`<folder|file>` can also be an Unreal Engine 5 project: its folder or its `.uproject` file. Its
levels and assets are binary packages only Unreal reads, so the project's own Unreal Editor runs
in the background with a Python script that exports them (meshes as glTF, sounds as WAV) into
`<project>/.slash/import/unreal/`, which the import then converts; the report's `log` is the
editor's log. No Unreal code is linked or shipped. See [unreal-import.md](unreal-import.md).

```bash
slash-cli import ~/Unreal/CrateRun --project crate-run --unreal-editor ~/UE_5.4
```

```bash
slash-cli import ~/Downloads/Hopper --project hopper --unpack-to unity
```

It exits 1 if the folder isn't a Godot 4 project or a Unity project saved by Unity 2018.3 or
later, the file holds no Godot 4 pack or one whose file list is encrypted, or AssetRipper can't
rebuild a Unity build's project.

### build

Compiles the game's own C++ code, the folders and files `project.json`'s
[`gameplay.sources`](project-format.md#gameplay-code) names, into the library `slash-cli`,
`slash-mcp` and `slash-game` load (`.slash/gameplay/game.so`, or `game.dll` on Windows), then
loads it once to check it.
Programs that have the project open swap the new code in before their next command or tick,
keeping the world. [`gameplay.build`](commands.md#gameplaybuild) does the same over MCP,
JSON-RPC and REST, and swaps it into that session at once. On Windows it builds with MSVC, so
run it from a Developer PowerShell; there the code calls the engine's functions but can't use
its global variables directly. Exports for every platform link
the code in.

```bash
slash-cli build [--check] [--project <dir>] [--engine <dir>]
```

| Flag | Meaning |
| --- | --- |
| `--check` | Only compile the files changed since the last check or build, with nothing linked, and print their errors and warnings as [`build.check`](commands.md#buildcheck) returns them; exit 1 if there are errors |
| `--project <dir>` | Game folder with `project.json` (default `.`) |
| `--engine <dir>` | Engine sources (default: `SLASH_ENGINE_DIR`, an installed copy, or the checkout this program was built from) |

It builds with CMake (3.25 or newer on `PATH`) in `.slash/gameplay/build`, with the compiler and
flags of the engine build this program came from, so only files that changed compile again. An
[installed engine](../getting-started.md#or-install-it) builds with the compiler of the same name
on `PATH` (Xcode's on a Mac) and Ninja if there is one, else CMake's default generator. The
engine loads code built with any version of its compiler family over the same C++ standard
library ABI.

```json
{"components":["Spin"],"library":".slash/gameplay/game.so","log":".slash/gameplay/build.log","systems":["spin"]}
```

Compiler errors exit 1 with each error's file (relative to the project), line, column and
message:

```json
{"error":{"errors":[{"column":19,"file":"src/game.cpp","line":12,"message":"expected ';' at end of member declaration"}],"log":".slash/gameplay/build.log","message":"the game's code has 1 error","step":"build"}}
```

A project with no gameplay sources exits 2. Code that builds but won't load (a name used twice,
or named like one of the engine's components or systems) exits 1 with `step` `"load"`.

### export

Builds a game project for one platform, ready to give to players.

```bash
slash-cli export <preset> [options]
```

`<preset>` is a preset from the project's [`export_presets.json`](project-format.md#export-presets)
or a platform for its defaults: `macos`, `windows`, `linux`, `web`, `android` or `ios`. The
[`export.run`](commands.md#exportrun) command does the same over MCP, JSON-RPC and REST.

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | Game folder with `project.json` (default `.`) |
| `--out <dir>` | Output folder (default: the preset's `output`, else `<project>/build/export/<preset>`) |
| `--debug` | Debug build, even if the preset says Release |
| `--test` | Run the exported game headless afterwards, if this machine can |
| `--engine <dir>` | Engine sources (default: `SLASH_ENGINE_DIR`, an installed copy, or the checkout `slash-cli` was built from) |

Export validates the project, its presets, its [SDK packages](sdk-format.md#exports) and every
scene and prefab, copies `project.json` and
the `.scene.json` and `.prefab.json` files into a staging folder (nothing else, so stray files such as `.env` never
ship), builds the game with CMake, signs it and installs it into the output folder. Each
material's [shader](scene-format.md#shaders) is compiled for the platform into its staged file,
since games can't compile shaders, and the `.hlsl` files stay behind. Each
[`.blend` file](scene-format.md#blender-models) is converted with the artist's own Blender, if it
hasn't been, and ships as its glTF under its own name, so games never need Blender. Textures ship in the
forms `project.json`'s [`rendering.textures`](project-format.md#texture-forms) asks for, made
once and cached in the asset library. Every platform's [icons](project-format.md#icons) are
made from `project.json`'s `icon`, or the engine's, and the result's `icon` names which.
[Plugins](project-format.md#plugins) ship with their files: compiled in from their `sources`,
or their library for the platform shipped or linked in, and `--test` reports the `plugins` the
game loaded. A project's
[`providers.json`](providers.md#gameplay) is checked and staged without its `replay` settings,
and the game then installs [`ai::ask`](providers.md#gameplay); Android exports of it, and of
a game whose `services.analytics` names an
[`endpoint`](services.md#sending-to-your-own-server), get the `INTERNET` permission. A Mac
builds every
platform: macOS and iOS with Xcode's command-line tools and SDKs, and Windows and Linux with the
toolchains in [toolchain](#toolchain), which the first such export downloads. A Linux machine
builds Linux and Windows the same way, and a Windows machine builds Windows with MSVC. Web
exports build with an activated emsdk's Emscripten (`EMSDK` set) or, without one, with the
Emscripten [toolchain](#toolchain) the first one downloads, on any host (Linux needs Python 3.10
or newer as `python3` on `PATH`). Android exports need the Android SDK
(build tools 35 or newer and the Android 36 platform), NDK r27 or newer and JDK 17 or newer on
any host: those in `ANDROID_HOME` and `JAVA_HOME`, then the ones
[`toolchain install android`](#toolchain) installed, then Android Studio's. An output folder that a previous export did not make is never replaced. Missing signing
tools, identities, profiles or secrets are reported before anything is built; signing a Windows
export uses `signtool` on Windows (via `SLASH_WINDOWS_CERTIFICATE_THUMBPRINT` or an ephemeral
cert-store import of `SLASH_WINDOWS_CERTIFICATE_PATH` reading `$env:SLASH_WINDOWS_CERTIFICATE_PASSWORD`)
or `osslsigncode` (`SLASH_OSSLSIGNCODE_PATH` or `PATH`) on non-Windows hosts using a temporary
`0600` `-readpass` file deleted immediately after exit. Passwords are never placed on process
arguments.

| Platform | Output |
| --- | --- |
| `macos` | A universal app bundle (Apple silicon and Intel) by default, or `<binary>.dmg` / `<binary>.pkg` per `macos.package`. App bundles and `.dmg` images are always signed: ad hoc unless the preset names a `codesign_identity`. `.pkg` installers are signed when `macos.installer_identity` is set (required when `macos.notarize` is `true`) |
| `windows` | An executable plus a `data` folder (with the C++ runtime linked in) by default, or `<binary>.msix` per `windows.package` (requires `makeappx.exe` on Windows and `windows.publisher`). When `windows.sign` is `true`, signs the executable and unsigned shipped `*.dll` files (when `windows.sign_dlls` is `true`, skipping `data/` and already-valid Authenticode-signed vendor DLLs) |
| `linux` | An executable plus a `data` folder by default, or `<binary>-<arch>.AppImage` per `linux.package` (Linux host only, via `SLASH_APPIMAGETOOL_PATH` or `appimagetool` on `PATH`; an AppImage-packaged `appimagetool` needs FUSE or `--appimage-extract-and-run` in containers), for x86_64 or arm64 (`linux.arch`). Built against glibc 2.31 and GCC 10's libstdc++, so it runs on Ubuntu 20.04, Debian 11 and newer. It runs on X11 or Wayland: it tries X11 first (XWayland on a Wayland desktop) and then Wayland, unless the project's [`window.linux_display_driver`](project-format.md) asks for Wayland first; `SDL_VIDEO_DRIVER` overrides both. On Wayland the compositor draws the window's title bar, which GNOME doesn't do. Building one needs `pkg-config` (`brew install pkgconf` on a Mac): without it the game has X11 only, with no Wayland, PulseAudio or PipeWire |
| `web` | `index.html` plus the script, WebAssembly and data files |
| `android` | `<binary>.apk` (or `<binary>.aab`, or both, per `android.format`) for arm64-v8a and x86_64, signed with the release keystore from the environment or else the debug keystore |
| `ios` | For the Simulator, `<binary>.app` (Apple silicon and Intel), signed ad hoc. For devices, `<binary>.ipa` (arm64) by default, `<binary>.xcarchive` (built as `RelWithDebInfo` with pre-strip dSYMs), or both `.xcarchive` and exported `.ipa` via `xcodebuild -exportArchive` (`method: "app-store-connect"`, requiring Xcode 15.3+ and a release build) per `ios.package`. Device builds include `PrivacyInfo.xcprivacy`, `ITSAppUsesNonExemptEncryption`, `--timestamp` for all non-ad-hoc identities (requiring network access to Apple's timestamp server), and inside-out signing of `Frameworks/*` and nested `PlugIns/*.appex` (signature only, without per-extension profiles or entitlements) |

```bash
slash-cli export linux --project my-game --test
```

```json
{"bytes":5335403,"executable":"my-game/build/export/linux/mygame","icon":"default","linux":{"arch":"x86_64"},"log":"my-game/.slash/export/linux/export.log","output":"my-game/build/export/linux","platform":"linux","preset":"linux","seconds":66.6,"test":{"entities":0,"passed":true,"ticks":60}}
```

An export that links [SDK packages](sdk-format.md) lists them in `sdks`, each with its `name`,
`version` and `license`. A signed export adds `signed`: `{"identity", "notarized"}` on macOS,
`{"certificate", "timestamped"}` on Windows, `{"keystore", "release"}` on Android or
`{"identity", "profile"}` on iOS. Linux exports also return `linux`: the `arch`; their `--test`
runs only on a Linux machine of that architecture. Android exports also return `android`: the
`package`, `version_code`, `abis`, and (for `"aab"` or `"both"`) `format`, `aab` and `apk`. Their
`--test` installs the APK on the connected device or emulator (`ANDROID_SERIAL` picks one), runs it
headless and reads its summary from logcat; `.aab` exports and runs with no device connected skip
the test and say so. iOS exports return `ios`: the `bundle_id`, `destination`, and (for `"xcarchive"` or `"app-store"`) `package`, `xcarchive` and (for `"app-store"`) `ipa`. Their `--test` installs a Simulator build on a booted iPhone Simulator, else boots
the one with the newest iOS and shuts it down afterwards, runs the game headless and reads its
summary; device builds and Macs with no Simulator skip the test and say so. A game that enables
[XR](scene-format.md#openxr) adds `xr` to its `test`: headless it starts no headset, so it says
whether the OpenXR loader found a `runtime`, with the `error` when it found none.

The full build log is at `log`. A failure names the step that failed (`options`, `validate`,
`toolchain`, `stage`, `icons`, `sdks`, `configure`, `build`, `install`, `dsym`, `strip`, `package`, `sign`, `notarize` or `publish`; Android
build failures also name the `abi`) and ends with the last lines of
the log in `tail`, so the log rarely needs opening. A step of `options` means the request itself
was wrong, and exits with 2:

```json
{"error":{"message":"no preset or platform called \"web-relase\"; did you mean \"web-release\"?","step":"options"}}
```

### publish

Publishes a game's exports to a store, so players can download them: itch.io, Steam, the Epic
Games Store or GOG.

```bash
slash-cli publish <store> [options]
```

`<store>` is `itch`, `steam`, `epic` or `gog`. [`export_presets.json`](project-format.md#stores)'s
`stores` section says where builds go: `stores.itch` names the game's itch.io project and each
preset's channel, `stores.steam` the game's app id, each preset's depot and the branch builds are
set live on, `stores.epic` the game's organization and product, each preset's artifact and the
label builds are set live with, `stores.gog` the game's product, its presets and languages and the
private branch builds go to. Without `--upload`, publish prints the plan and changes nothing: each build's `preset`,
`platform`, `output` folder and where it goes, the `command` an upload runs, and what an upload
`needs`. The
[`publish.run`](commands.md#publishrun) command does the same over MCP, JSON-RPC and REST.

| Flag | Meaning |
| --- | --- |
| `--preset <name>` | A preset, or a platform for its defaults, to publish; repeat for more (default: `stores.itch.channels`, else every preset but iOS ones; `stores.steam.depots`; `stores.epic.artifacts`; `stores.gog.presets`, else every Windows and macOS preset) |
| `--upload` | Export each build and upload it. Players can see an upload, so an agent asks first |
| `--no-build` | Upload what earlier exports left in the presets' output folders instead of exporting again |
| `--version <version>` | The version the store shows: itch.io's user version, the Steam build's description, the Epic build version before its platform, GOG's build version (default: `project.json`'s `version`) |
| `--project <dir>` | Game folder with `project.json` (default `.`) |
| `--engine <dir>` | Engine sources, as for [export](#export) |

#### itch.io

An upload runs [butler](https://itch.io/docs/butler/), itch.io's upload tool, as a program of its
own: `butler push <output> <user/game:channel> --userversion <version> --if-changed`, after
exporting the preset as [export](#export) does. butler is found in `SLASH_BUTLER_PATH`, else on
`PATH`, and reads its API key from `BUTLER_API_KEY`; both are checked before anything is built.
butler uploads only what changed since the channel's last build. Each push's output goes to
`.slash/publish/itch-<preset>.log` and its last lines into the build's `push.tail`; each build
that was exported also carries the [export](#export)'s result in `export`.

```bash
slash-cli publish itch --preset windows
```

```json
{"build":true,"builds":[{"channel":"windows","command":["butler","push","build/export/windows","player/star-courier:windows","--userversion","1.4.0","--if-changed"],"output":"build/export/windows","platform":"windows","preset":"windows","target":"player/star-courier:windows"}],"needs":["butler on PATH or in SLASH_BUTLER_PATH","BUTLER_API_KEY"],"project":"player/star-courier","store":"itch","upload":false,"version":"1.4.0"}
```

The first build that fails stops the publish. Its error names the step: `options` (the request
or the presets were wrong, exit 2), `setup` (no butler or no key), `export` (with the export's
error in `export`) or `push` (with butler's `exit_code` and `tail`). `pushed` lists the targets
uploaded before it.

#### Steam

Steam takes every depot in one app build, so a publish to Steam exports every preset first, then
writes one [app build script](https://partner.steamgames.com/doc/sdk/uploading) to
`.slash/publish/steam/app_build_<app>.vdf` and runs
[steamcmd](https://developer.valvesoftware.com/wiki/SteamCMD), Valve's command-line Steam client,
as a program of its own: `steamcmd +login <account> +run_app_build <script> +quit`. The script
maps each preset's output folder to its depot, uses the version as the build's description and,
with `stores.steam.branch`, sets the build live on that branch; its paths are relative to it, so
the plan's `script.text` is exactly what an upload writes. Only Windows, macOS and Linux presets
can go to Steam.

steamcmd is found in `SLASH_STEAMCMD_PATH`, else on `PATH` (as `steamcmd` or `steamcmd.sh`), and
signs in as the Steamworks account in `STEAM_USERNAME`; both are checked before anything is built.
No password is passed: sign the account in once by hand with `steamcmd +login <account>`, where
Steam Guard asks for its code, and steamcmd keeps the login. steamcmd's output goes to
`.slash/publish/steam.log` and its last lines into `push.tail`, with the new build's
`push.build_id`.

```bash
slash-cli publish steam --preset windows
```

A failed upload, or one whose output doesn't say the build finished, fails with steamcmd's
`exit_code` and `tail`.

#### Epic Games Store

Each preset is exported, then uploaded by BuildPatchTool, Epic's upload tool from the Epic
Developer Portal's Downloads page, run as a program of its own with `-mode=UploadBinary`: its output folder is
the build root, `.slash/publish/epic/cloud` BuildPatchTool's working folder, and `app_launch` the
program Epic's launcher starts (`<Game>.exe`, or `<Game>.app/Contents/MacOS/<Game>`). An artifact
takes each build version once, whatever its platform, so a build goes up as the version with its
platform after it (`1.4.0-Windows`, `1.4.0-Mac`), and one artifact can hold both. With
`stores.epic.label`, a second command (`-mode=LabelBinary`) labels the build in the sandbox,
which sets a `Live` build live; without it, builds wait in the Portal to be labelled. Only Windows
and macOS presets can go to the Epic Games Store.

BuildPatchTool is found in `SLASH_BUILDPATCHTOOL_PATH`, else on `PATH`, and signs in as the
BuildPatchTool client whose id is in `EPIC_CLIENT_ID` and secret in `EPIC_CLIENT_SECRET`; all are
checked before anything is built. The secret goes to BuildPatchTool as `-ClientSecretEnvVar`, its
variable's name, so it never shows in a command line or the plan. Each build's output goes to
`.slash/publish/epic-<preset>.log` and its last lines into the build's `push.tail`.

```bash
slash-cli publish epic --preset windows
```

The first build that fails stops the publish, with BuildPatchTool's `exit_code` and `tail`. A
label that fails after its upload names the build in `pushed`: label it in the Portal, or publish
it again as a new version.

#### GOG

Each preset is exported, then built and uploaded by GOG's Pipeline Builder, from the GOG
Developer Portal, run as a program of its own: `GOGGalaxyPipelineBuilder build-game <project>
--username <account> --password <password> --version <version>`, with `--branch` (and
`--branch_password` from `GOG_BRANCH_PASSWORD`) when `stores.gog.branch` is set. The project is a
Pipeline Builder project written to `.slash/publish/gog/<preset>.json`: the product, one depot
holding the preset's output in `stores.gog.languages` and the task that starts the game
(`<Game>.exe`, or `<Game>.app`). The plan's `project.json` is that file, with the output folder
relative to the game; the file an upload writes gives it as an absolute path. GOG keeps one build
per platform, and Pipeline Builder takes Windows (`windows`) and macOS (`osx`) builds. It
publishes to private branches only, so `master` is refused: a build goes live there from the
Developer Portal.

Pipeline Builder is found in `SLASH_GOG_PIPELINE_BUILDER_PATH`, else on `PATH`, and signs in as
the GOG account in `GOG_USERNAME` and `GOG_PASSWORD`; all are checked before anything is built.
Each build's output goes to `.slash/publish/gog-<preset>.log` and its last lines, with the
passwords taken out, into the build's `push.tail`.

```bash
slash-cli publish gog --preset windows
```

The first build that fails stops the publish, with Pipeline Builder's `exit_code` and `tail`.

### sdk

```bash
slash-cli sdk add <folder|storekit|play-billing|steamworks|eos|galaxy|git URL|https archive> [--project <dir>] [--name <folder>] [--ref <ref>] [--sha256 <hash>] [--dry-run]
slash-cli sdk check [--project <dir>] [--platform <name>] [--fetch]
slash-cli sdk lock [--project <dir>] [--sdk <name>] [--dry-run]
```

`sdk add` adds an [SDK package](sdk-format.md#sdk-add) to `project.json`'s `sdks`: a folder in
the project where it is, or copied into `sdks/<name>` from a folder elsewhere, one of the
engine's [store packages](services.md#stores) (`storekit`, `play-billing`, `steamworks`, `eos`, `galaxy`), a git repository (at
`--ref`) or an `https://` archive (checked against `--sha256`). `--dry-run` checks the package
and prints what it would add. `sdk check` checks the [packages](sdk-format.md#sdk-check), the
presets' `sdks`, keys in the environment and every file a platform links (`--platform` for one),
and exits 1 on a problem, for CI; `--fetch` downloads what isn't fetched yet so it is checked too.
`sdk lock` resolves the packages' [Maven dependencies](sdk-format.md#maven-dependencies) (or
`--sdk`'s) and pins every file in each package's `sdk.lock.json`, which Android exports need;
`--dry-run` resolves and writes nothing. The [`sdk.add`](commands.md#sdkadd),
[`sdk.check`](commands.md#sdkcheck) and [`sdk.lock`](commands.md#sdklock) commands do the same.

```bash
slash-cli sdk add ~/Downloads/hello-sdk --project my-game
```

```json
{"copied":true,"folder":"sdks/hello","keys":["HELLO_APP_ID"],"license":"Proprietary","name":"hello","platforms":["android","ios","linux","windows"],"version":"2.1.0"}
```

### toolchain

```bash
slash-cli toolchain list
slash-cli toolchain install [name|platform ...] [--accept-android-sdk-license]
```

Exports to Windows and Linux from a Mac or a Linux machine, and web exports on any machine with
no activated emsdk, build with open-source toolchains that `slash-cli` downloads, pinned to
exact versions and SHA-256 hashes:

| Toolchain | Used for | License |
| --- | --- | --- |
| `llvm-mingw` | Clang and LLD; mingw-w64 for Windows exports | Apache 2.0 with LLVM exception, ZPL, MIT and public domain |
| `linux-sysroot-x86_64`, `linux-sysroot-arm64` | Debian 11's glibc 2.31, GCC 10's libstdc++ and the X11, Wayland, ALSA, PulseAudio and PipeWire headers that Linux exports build against. SDL's Wayland code for them is written by Wayland 1.18's `wayland-scanner`, which is built into `slash-cli` and `slash-mcp` and runs as `slash-cli wayland-scanner`, since a newer one writes code those headers can't compile | Debian's: glibc under the LGPL and libstdc++ under the GPL with the GCC Runtime Library Exception, both used from the player's system; X11 under MIT |
| `emscripten` | emsdk's release build of Emscripten 6.0.10, with its Clang and Binaryen, for web exports; on macOS, Linux and x86_64 Windows | MIT and University of Illinois/NCSA; Apache 2.0 with LLVM exception; Apache 2.0 |
| `node` | Node.js 22.16.0, which Emscripten runs on and web exports' `--test` runs games on | MIT |
| `python` | Python 3.13.3, which runs Emscripten's tools; on macOS and Windows (Linux uses its `python3`, 3.10 or newer) | Python Software Foundation License |
| `assetripper` | [AssetRipper](https://github.com/AssetRipper/AssetRipper) 2.0.0, which [import](#import) runs to turn a Unity build back into a project; on every machine, Windows included | GPL 3.0, run as a program of its own and never linked |
| `bundletool` | [bundletool](https://github.com/google/bundletool) 1.18.3, which builds and validates Android App Bundles (`.aab`); on every machine | Apache 2.0, run as a program of its own |
| `jdk` | Eclipse Temurin's JDK 21.0.12, for Android exports; on macOS, x86_64 Linux and x86_64 Windows | GPL 2.0 with the Classpath Exception, run as a program of its own |
| `android-cmdline-tools` | Google's Android command-line tools (build 15859902), whose `sdkmanager` installs the Android SDK | Google's [Android Software Development Kit License Agreement](https://developer.android.com/studio/terms) |
| `android-sdk` | The SDK packages Android exports need, which `sdkmanager` installs into `android-sdk`: `platform-tools`, `build-tools;36.0.0`, `platforms;android-36`, `ndk;27.3.13750724` and `cmake;3.31.6` (for Ninja) | Google's Android Software Development Kit License Agreement |

An export downloads what it needs the first time, so `toolchain install` is only needed to get
them ahead of time, for example before going offline. With no names it installs every toolchain
for this machine; a name can also be a platform (`windows`, `linux`, `web`, `android`),
`linux-arm64`, `jdk` or `assetripper`, which `import` installs the first time it unpacks a Unity
build.

The Android SDK is the exception: Google's command-line tools and SDK packages are under its
Android Software Development Kit License Agreement, so nothing installs them until the person who
will use them has read it and passes `--accept-android-sdk-license` (an agent asks its person
before passing it). `toolchain install android --accept-android-sdk-license` installs the `jdk`,
the `android-cmdline-tools` and the `android-sdk` packages, answering yes to the licenses
`sdkmanager` asks about; with the flag, installing everything includes them, and without it the
result lists the Android SDK as `skipped`. Android exports then find them when `ANDROID_HOME` and
`JAVA_HOME` name nothing. Each
download is checked against its pinned hash and deleted if it differs. They are installed in
`SLASH_TOOLCHAINS_DIR`, else `~/.slash/toolchains`; delete a folder there to remove one.

```json
{"dir":"/Users/me/.slash/toolchains","toolchains":[{"description":"Clang and LLD with mingw-w64, for Windows and Linux exports","installed":true,"name":"llvm-mingw","version":"20260922"},{"description":"Debian 11 sysroot (glibc 2.31) for x86_64 Linux exports","installed":false,"name":"linux-sysroot-x86_64","version":"bullseye"},{"description":"Debian 11 sysroot (glibc 2.31) for arm64 Linux exports","installed":false,"name":"linux-sysroot-arm64","version":"bullseye"}]}
```

`install` returns the `installed` toolchains and those `already_installed`, each with its `path`
(the Android SDK's entry also lists its `packages` and `license`). Windows machines install only
the web toolchains, `assetripper` and the Android ones. A web export with the
downloaded Emscripten writes its config, which `EM_CONFIG` names, into the export's work folder,
and builds in a folder of its own, so it never mixes with an emsdk build.

### data

```bash
slash-cli data list
slash-cli data install [face|<package>...] [--force]
```

Lists and installs the pinned datasets declared in `cmake/data.json` (currently `ict-facekit-light`
and `momentum-human-rig`, grouped under `face`) into `SLASH_DATA_DIR`, else `~/.slash/data`. Each
download is checked against both its archive SHA-256 and its unpacked license file SHA-256 and
deleted on mismatch. Set `SLASH_FACE_DATA=stand_in` to use the deterministic in-code stand-in head
without downloading data.

### library serve

```bash
slash-cli library serve --dir <folder> [--host <address>] [--port <n>] [--token <token>]
```

Serves a folder's asset library to a team over HTTP until stopped (Ctrl+C), so each teammate's
[asset library](commands.md#team-sharing) searches it and adds what they make. Teammates put its
URL in [`providers.json`'s `library`](providers.md#team-library) and its token in
`SLASH_LIBRARY_TOKEN` (or the variable `token_env` names).

| Flag | Meaning |
| --- | --- |
| `--dir <folder>` | The team's library, made if missing (required) |
| `--host <address>` | Where to listen: `127.0.0.1` (the default) for this machine only, `0.0.0.0` or `::` for every network interface |
| `--port <n>` | Port (default: any free port) |
| `--token <token>` | Bearer token teammates send (default: `SLASH_LIBRARY_TOKEN`, else random) |

It prints where it listens and the token:

```json
{"dir":"/srv/slash-library","token":"9f2c...","url":"http://0.0.0.0:7700"}
```

Requests from web pages (with an `Origin` header) and without the token get 403 and 401. The
server speaks plain HTTP; over the internet, put it behind HTTPS (a reverse proxy), which
teammates' tools reach through their system's certificates and `https_proxy`.

## slash-mcp

Serves SlashEngine to MCP clients over stdio. MCP clients start it themselves; you rarely run it
by hand.

```bash
slash-mcp [options]
```

| Flag | Meaning |
| --- | --- |
| `--project <dir>` | Project folder; scene paths are relative to it (default `.`) |
| `--scene <file>` | Open this scene at startup, or start a new one saved there |
| `--allow <list>` | Capabilities to grant: `read`, `edit`, `run`, `filesystem`, `build`, `network` or `all` (default `all`), e.g. `--allow read,run` |
| `--tools <set>` | Tools to offer: `core` (default), the commands most tasks need and `tools_load`, which adds the others by group as a task needs them, or `all` ([MCP](protocols.md#mcp)) |
| `--live` | Drive the game already running in the project (`slash-cli run --serve` or `slash-cli serve`) instead of an engine of its own |
| `--watch` | Serve only the tools for looking in on other agents' sessions, read-only ([remote viewing](watching-agents.md#remote-viewing)); takes only `--project` and `--session` |
| `--session <id>` | `--watch`: the session to look in on (default: the newest live one, chosen again for each message) |
| `--version` | Print the engine version |
| `--help` | Show the usage text |

With `--live`, `slash-mcp` reads `.slash/server.json` for each message and forwards it to that
server, so it reconnects on its own when the game restarts. If no game is running, each request
gets an error saying so.

With `--watch`, it serves an agent a person talks to elsewhere (a chat on a phone, another
vendor's app) the tools for checking on the agents working in the project: `work_view`,
`work_digest`, `work_feed`, `work_timeline`, `work_report`, `work_checkpoints`, `work_compare`,
`work_plan`, `work_pause`, `work_resume` and `work_note`, in a session with only the `read`
capability, so it can look and steer but never edit. Calls name the session `--session` gave, or
the newest live one.

```bash
claude mcp add slashengine-watch -- slash-mcp --watch --project .
```

### Client configs

`slash-cli init` writes these for you. To add the server by hand:

Claude Code:

```bash
claude mcp add slashengine -- slash-mcp --project .
claude mcp add slashengine-live -- slash-mcp --live --project .
```

Codex (`.codex/config.toml` in a trusted project, or `~/.codex/config.toml`):

```toml
[mcp_servers.slashengine]
command = "slash-mcp"
args = ["--project", ".", "--scene", "scenes/main.scene.json"]
```

Cursor (`.cursor/mcp.json`):

```json
{ "mcpServers": { "slashengine": { "command": "slash-mcp", "args": ["--project", "${workspaceFolder}"] } } }
```

opencode (`opencode.json` or `.opencode/opencode.json`; a local server's `command` holds its
arguments too):

```json
{ "$schema": "https://opencode.ai/config.json", "mcp": { "slashengine": { "type": "local", "command": ["slash-mcp", "--project", ".", "--scene", "scenes/main.scene.json"] } } }
```

Antigravity (`.agents/mcp_config.json` in the workspace, or `~/.gemini/config/mcp_config.json`
for every project). Its docs don't say which folder it starts a server in, so `init` names the
project in full and adds the file to `.gitignore`; `init` writes it again in a fresh clone.
`init` also puts the scene-editing skill in `.agents/skills/slashengine/`, where Antigravity
looks for a workspace's skills, and Antigravity reads `AGENTS.md`:

```json
{ "mcpServers": { "slashengine": { "command": "slash-mcp", "args": ["--project", "/path/to/game", "--scene", "scenes/main.scene.json"] } } }
```

Hermes Agent and OpenClaw keep MCP servers in the user's own config and start them from
anywhere, so their entries name the project's folder in full. `init` writes them into
`.slash/agents/` (ignored by git, since the path is the machine's). Hermes Agent
(`~/.hermes/config.yaml`):

```yaml
mcp_servers:
  slashengine:
    command: "slash-mcp"
    args: ["--project", "/path/to/game", "--scene", "scenes/main.scene.json"]
```

OpenClaw:

```bash
openclaw mcp set slashengine "$(cat .slash/agents/openclaw.json)"
```

## slash-game

Runs a game project the same way an exported game runs. Every export is this program built for
its platform, with the project's data next to it.

```bash
slash-game [options]
```

| Flag | Meaning |
| --- | --- |
| `--headless` | Run with no window or GPU (needs `--ticks`) |
| `--ticks <n>` | Stop after `n` fixed ticks and print a JSON summary |
| `--data <dir>` | Folder with `project.json` (default: the exported data folder) |
| `--help` | Show the usage text |

```bash
slash-game --data tests/data/game --headless --ticks 60
```

```json
{"entities":3,"headless":true,"name":"Test Game","quit_requested":false,"renderer":"null","scene":"scenes/main.scene.json","sprites":0,"ticks":60}
```

A project with [gameplay sources](project-format.md#gameplay-code) runs its code from the
library [`slash-cli build`](#build) makes, and loads it again when it is rebuilt; it won't start
until the code is built. Exports link the code in.

`sprites` counts the sprites the last frame drew. Headless and on the null device nothing is
drawn, but the sprites are still checked and counted, so a test can see that they would draw.

## Environment variables

| Variable | Effect |
| --- | --- |
| `SDL_VIDEO_DRIVER` | SDL3's video driver. `dummy` runs the windowed path with no display; on Linux, `offscreen` does too and still draws on the GPU |
| `SDL_GPU_DRIVER` | SDL3's GPU backend (`vulkan`, `metal` or `direct3d12`), overriding the project's `rendering.driver` |
| `AUTOPILOT_PLAYTEST_URL`, `AUTOPILOT_PLAYTEST_TOKEN` | [Autopilot](autopilot.md)'s agent service address and bearer token for `run --autopilot`, as its Godot plugin reads them |
| `SLASH_ENGINE_DIR` | Engine sources `slash-cli export` and `slash-cli build` build against |
| `EMSDK` | The Emscripten SDK, needed for web exports |
| `SLASH_HOME` | The folder [project history](history.md#store) keeps the machine's ID in (default `~/.slash`); tests point it into the build tree |
| `SLASH_TOOLCHAINS_DIR` | Where `slash-cli toolchain` installs cross toolchains (default `~/.slash/toolchains`) |
| `SLASH_DATA_DIR` | Where `slash-cli data` installs pinned datasets such as face models (default `~/.slash/data`) |
| `SLASH_FACE_DATA` | Set to `stand_in` to force the deterministic in-code stand-in head without downloading face data |
| `SLASH_LIBRARY_DIR` | The [asset library](commands.md#asset-library) every project on the machine shares (default `~/.slash/library`) |
| `SLASH_LIBRARY_TEAM` | The [team's library](providers.md#team-library), a folder or a library server's URL, in place of `providers.json`'s |
| `SLASH_LIBRARY_TOKEN` | The token a library server wants, for teammates and for [`library serve`](#library-serve) |
| `SLASH_HISTORY_TOKEN` | The default token variable for a history server, for teammates and for [`history serve`](#history) |
| `SLASH_SDKS_DIR` | Where exports keep [SDK packages'](sdk-format.md#downloads) downloads (default `~/.slash/sdks`) |
| `SLASH_APPLE_API_KEY_PATH`, `SLASH_APPLE_API_KEY_ID`, `SLASH_APPLE_API_ISSUER` | An App Store Connect API key (the `.p8` file, its ID and issuer) for notarizing macOS exports |
| `SLASH_WINDOWS_CERTIFICATE_PATH`, `SLASH_WINDOWS_CERTIFICATE_PASSWORD` | A `.pfx` code-signing certificate and its password for signing Windows exports |
| `SLASH_ANDROID_KEYSTORE_PATH`, `SLASH_ANDROID_KEYSTORE_PASSWORD`, `SLASH_ANDROID_KEY_ALIAS`, `SLASH_ANDROID_KEY_PASSWORD` | The keystore, its password, the key's alias and the key's password (default: the keystore's) for signing release Android exports |
| `SLASH_BUNDLETOOL_PATH` | Path to a `bundletool-all-*.jar` or `bundletool` wrapper used for Android `.aab` exports (default: installed `bundletool` toolchain, then `PATH`) |
| `SLASH_IOS_PROVISIONING_PROFILE` | The `.mobileprovision` file iOS device exports embed (default: the newest installed one for the team and bundle ID) |
| `ANDROID_HOME`, `ANDROID_NDK_HOME`, `JAVA_HOME` | Where Android exports find the SDK, the NDK and the JDK, before the ones [`toolchain install android`](#toolchain) installed and Android Studio's |
| `ANDROID_USER_HOME` | The folder holding `debug.keystore` (default `~/.android`) |
| `ANDROID_SERIAL` | The device or emulator `export --test` uses when several are connected |
| `BUTLER_API_KEY` | The itch.io API key butler uploads with, for [`publish itch --upload`](#publish) |
| `SLASH_BUTLER_PATH` | butler's program, when it isn't on `PATH` |
| `STEAM_USERNAME` | The Steamworks account steamcmd signs in as, for [`publish steam --upload`](#publish); sign it in once by hand so steamcmd keeps its login |
| `SLASH_STEAMCMD_PATH` | steamcmd's program, when it isn't on `PATH` |
| `EPIC_CLIENT_ID`, `EPIC_CLIENT_SECRET` | The BuildPatchTool client's id and secret, from the product's BuildPatchTool Credentials page in the Epic Developer Portal, for [`publish epic --upload`](#publish); the secret is passed by its variable's name |
| `SLASH_BUILDPATCHTOOL_PATH` | BuildPatchTool's program, when it isn't on `PATH` |
| `GOG_USERNAME`, `GOG_PASSWORD` | The GOG account Pipeline Builder signs in as, for [`publish gog --upload`](#publish); its output is reported with the password taken out |
| `GOG_BRANCH_PASSWORD` | The password of `stores.gog.branch`, when the branch has one |
| `SLASH_GOG_PIPELINE_BUILDER_PATH` | GOG's Pipeline Builder program, when it isn't on `PATH` |
