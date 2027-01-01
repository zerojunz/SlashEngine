# Roadmap

This is the plan for SlashEngine from today to launch and beyond. It has no dates by design: the
order is the plan, and each item carries a status instead. It is drawn from the approved
[design](design.md), whose milestone list and feature parity table it tracks.

Status: current · Updated: 2026-12-17

## Status words

| Status | Meaning |
| --- | --- |
| **Done** | Merged to `main`, tested in CI. |
| **In progress** | Someone is building it now. |
| **Next** | The next milestone to start. |
| **Planned** | Scheduled for a named milestone before launch. |
| **After launch** | Planned, but not needed for the first release. |
| **Research** | Explored, with no commitment to ship. |

## Where things stand

Milestones 1 to 8 are done, and so is every Launch row of the [feature table](#features-by-area).
Only milestone 3's exit check runs with Codex and Cursor (Claude Code's is recorded) and the
published macOS release remain; both need the owner. The release needs only a version tag: CI drafts it
with the packages, signing and notarizing the macOS tools once the repository has the owner's
Developer ID as Actions secrets ([CONTRIBUTING.md](../CONTRIBUTING.md#releases)).

The [agent-built worlds](#agent-built-worlds-and-smart-npcs) tool set is done too: its first 22
items, from planning NPCs to procedural graphs that drive every tool, in 2D and 3D, ship in the
launch release, as do items 23 to 28: textures agents author as graphs and layer stacks, watching
agents work, publishing to Steam, the Epic Games Store, GOG and itch.io, hooks for vendors'
frame generation, latency reduction and denoisers, the launch gaps (from save data, WebRTC and
netcode prediction to abilities, crowds, sound graphs, virtual textures, HLODs and a second
sample game) and grains. Item 29, an [editor](reference/editor.md) for people beside Headless
Mode (`slash-cli edit`), is done, and opens on an agent's running session at any time.

The engine builds and is tested on macOS, Linux and Windows. It covers the 2D and 3D feature
sets, networking, XR, localization, video, accessibility, procedural generation and platform
services, and every engine action is a command over MCP, JSON-RPC, REST and the command line.
`slash-cli export` builds a game for all six platforms from one Mac. CI packages
the tools for macOS, Linux on x86_64 and arm64 and Windows (`slashengine-macos.tar.gz`,
`slashengine-linux-x86_64.tar.gz`, `slashengine-linux-arm64.tar.gz` and
`slashengine-windows-x64.zip`) and checks each on a machine with no checkout, the Linux ones on
Ubuntu 20.04 too.

## The path to launch

Each milestone ends with a green CI build. From milestone 4 on, each also ends with working
exports to all six target platforms, which is why the export pipeline comes before any feature
work.

### Milestone 1: Skeleton (Done)

- [x] CMake presets (`dev`, `ci`) and dependencies pinned through CPM.cmake
- [x] CI on macOS, Linux and Windows, with clang-format and clang-tidy checks
- [x] SDL3 window, with a headless run mode
- [x] `slash-cli`, structured JSON logging, `Result<T>` and `SLASH_ASSERT`
- [x] `AGENTS.md`

### Milestone 2: Core and world (Done)

- [x] Reflection with `SLASH_COMPONENT` and `SLASH_REFLECT`
- [x] EnTT world with stable string IDs and a component registry
- [x] Built-in `Transform2D` and `Transform3D` components
- [x] JSON scenes: load, save, canonical format, JSON Schema generated from components
- [x] `slash-cli scene validate`, `scene format` and `schema scene`
- [x] Prefabs with `"extends"` and overrides (done in [milestone 5](#milestone-5-2d-feature-set-done))

### Milestone 3: Commands (Done)

- [x] Command registry with a JSON Schema per command and capability levels
- [x] Sessions with undo, redo and history; a failed command changes nothing
- [x] 18 built-in commands, including `batch`, `world.query` and `step`
- [x] JSON-RPC 2.0 over stdio (`slash-cli rpc`) and one-shot calls (`slash-cli call`)
- [x] `slash-mcp`: MCP over stdio, or forwarded to a running game with `--live`
- [x] Localhost HTTP server: REST mirror, OpenAPI 3.1, JSON-RPC and MCP over HTTP
- [x] Live games: `slash-cli run --serve` runs commands between ticks
- [x] `slash-cli init` writes MCP configs for Claude Code, Codex and Cursor, and for opencode,
      Antigravity, Hermes Agent and OpenClaw
- [ ] Exit check: Claude Code, Codex and Cursor each open, edit and save a scene over MCP.
      `.github/scripts/agent-exit-check.py` runs it for them, opencode, Antigravity, Hermes
      Agent and OpenClaw ([exit-check](exit-check/README.md)); Claude Code's run is recorded, and the
      others are recorded where they are signed in.

### Milestone 4: Export pipeline (Done)

Built in two halves.

**4a: projects and desktop and web exports (Done,
[PR #6](https://github.com/zerojunz/SlashEngine/pull/6))**

- [x] `project.json`: name, version, main scene, window size and tick rate, with `slash-cli schema
      project` and `slash-cli project validate`
- [x] A game runtime that loads a project's main scene and runs it, headless or in a window
- [x] `slash-cli export <platform>` for macOS (universal app bundle), Windows, Linux and web
- [x] `--test`, which runs the exported game headless and reports whether it worked
- [x] A CI job that exports an empty game for macOS, Windows, Linux and web and runs each one,
      with Emscripten pinned

**4b: mobile, signing and one-Mac builds (Done)**

- [x] Android exports: APKs for arm64-v8a and x86_64 with no Gradle, tested on an Android 11
      emulator in CI
- [x] iOS exports: an `.app` for the Simulator, tested there in CI, and an `.ipa` for devices
      signed with the team's identity and provisioning profile
- [x] App icons from one image for every platform, which the App Store and Google Play require:
      `project.json`'s `icon` becomes an `.icns`, an `.ico` resource, an Android adaptive icon,
      an iOS asset catalog and a favicon, and the window's icon
- [x] `slash-cli toolchain install`: pinned open-source cross toolchains (llvm-mingw and Debian
      11 sysroots with glibc 2.31), so one Mac builds Windows and Linux x86_64 and arm64 games,
      tested in CI by running them on Windows and Ubuntu 20.04
- [x] `slash-cli toolchain install` for Emscripten, with Node.js and Python, so web exports need
      nothing installed by hand either
- [x] `slash-cli toolchain install` for the Android SDK, NDK and JDK, so Android exports need
      nothing installed by hand either (once the person accepts Google's Android SDK license)
- [x] Wayland in Linux exports, with Wayland 1.18's scanner built into `slash-cli` for the
      glibc 2.31 sysroot's Wayland; games try X11 first and fall back to Wayland,
      unless `window.linux_display_driver` asks for Wayland first
- [x] `export_presets.json`, with signing secrets read from environment variables: macOS
      codesigning (ad hoc by default) and notarization, Windows signtool
- [x] A throwaway Android debug keystore, and release keystores from environment variables
- [x] The `export.run` command, so agents export over MCP
- [x] A GitHub Actions workflow from `slash-cli init` that builds and tests every platform on
      native runners
- [x] Exports pinned to the 2020 minimums: macOS 11, iOS 14, Windows 10 (subsystem version 10.0
      in MSVC builds),
      Android 11, Chrome 85, Firefox 79 and Safari 15

Exit: an empty project exports to all six platforms and passes headless tests on each.

### Milestone 5: 2D feature set (Done)

Foundations first: the run loop, scenes and resources, then rendering on top.

- [x] Systems registered with the world, run in a fixed order each tick; `engine.describe`
      already returns an empty `systems` list for them
- [x] Run control commands: `play` and `pause`
- [x] `events.subscribe` for a stream of world events
- [x] Prefabs: an entity `"extends"` a `.prefab.json` file and overrides fields
  - [x] Instanced scenes: an entity `"extends"` a `.scene.json` file with a `root` and the scene's
        other entities come with it, with IDs under the instance's (`hero/gun/muzzle`), overrides
        and `null` per entity, nested instances, and edits to the scene reaching every instance
- [x] Parent transforms: entities in a `Transform2D`'s `children` move, turn, scale (and skew) with
      it and draw after it with its `z_index`, visibility and tint; physics, lights, particles and
      sound use global transforms; loops and second parents are refused; `entity.destroy` takes
      children along
  - [x] A body's shapes in child entities (`Collider2D`)
  - [x] `top_level` and `sort_order_relative` off, on Node2D entities and controls
- [x] Asset handles with reference counting and hot reload, and an `asset.list` command
- [x] Storyboard: the game's style, world, story, design rules, names, decisions and open work
      as typed files in the project, so every agent works from the same facts
      ([design](design.md#storyboard))
  - [x] `storyboard/*.json` files with a schema (`slash-cli schema storyboard`), every entry
        under a stable ID such as `character/mira`, edited through commands with undo
  - [x] `storyboard.brief`: only the facts, decisions and open work linked to the scenes,
        entities, assets or files a task touches, plus what changed since the agent last looked
  - [x] `storyboard.query` and `storyboard.edit`; an edit names the version it read, so a stale
        edit from another agent is refused instead of overwriting newer facts
  - [x] Links: a `StoryRef` component ties entities to storyboard IDs, and assets and source
        files can be linked too; unknown IDs are errors with "did you mean"
  - [x] `storyboard.check`: references, glossary names and `StoryRef` IDs, checked by
        `scene validate`, `project validate` and CI
  - [x] Storyboard checks in the headless test command
  - [x] Palette and budget checks on textures, and a budget's triangle count on models since
        milestone 7
  - [x] A journal of who changed what and why, and open work that says which agent is on it
        and what it touches, so agents can see what others are doing
  - [x] `slash-cli init` writes a starter storyboard, and the MCP instructions tell agents to
        call `storyboard.brief` before a task and `storyboard.check` after it
- [x] Dry runs: `"dry_run": true` on any edit or `batch` returns what would change and any
      errors, and changes nothing
- [x] Snapshots and semantic diffs: `world.snapshot`, `world.diff` (entities and fields added,
      removed or changed, by ID) and `world.restore`
- [x] Verified examples: every feature from here on ships with a small working example in
      `examples/` that CI builds and runs headless, so agents copy code that is known to work
- [x] A license check on every pull request, against a manifest of pinned dependencies, before
      this milestone adds Box2D, miniaudio, FreeType and HarfBuzz
- [x] Renderer foundation: `RenderDevice` over SDL3's GPU API (Metal, Direct3D 12, Vulkan) and a
      null backend for headless runs. Shaders are written once in HLSL: SPIR-V and MSL are
      compiled ahead of time with glslang and SPIRV-Cross and committed, and Direct3D 12 compiles
      the HLSL at startup with Windows' own compiler. Games clear their window to
      `rendering.clear_color`
- [x] A web backend behind `RenderDevice`, since SDL3's GPU API has none: an OpenGL ES 3.0
      device (the `opengl` driver, the compatibility tier), which is WebGL 2 in browsers and
      also runs on Android and Linux. The GLSL ES is compiled from the same HLSL and committed,
      and tests hold it to the software device's pixels on Mesa
- [x] Desktop OpenGL 3.3 for the `opengl` driver on Windows, macOS and Linux (`opengl_es` keeps
      OpenGL ES 3.0), and falling back to it where no Vulkan, Metal or Direct3D 12 starts
- [x] WebGPU on the web where browsers have it, with WebGL 2 kept for the rest (`auto` picks
      WebGPU when the browser has it); its WGSL is compiled from the same HLSL with Tint and
      committed, and tests hold it to the software device's pixels on Dawn over Mesa
- [x] Game shaders and FSR on WebGPU, with Tint in the shader tools
- [x] Refresh rates and frame pacing: the displays, their modes and refresh rates as data
      (`display.list`); V-Sync modes (disabled, enabled, adaptive, mailbox) and a frame cap
      (`max_fps`, 0 for none) in `project.json`, changeable while the game runs (`display.set`);
      variable refresh rate (G-Sync, FreeSync, ProMotion) left working by keeping V-Sync's present
      mode; 120 Hz on iPhones and Android phones that support it; frame pacing stats in
      `perf.stats`. The loop reports how far real time is into the next tick, for interpolated
      drawing
- [x] Canvas materials as a JSON graph agents write directly: `.material.json` node graphs over
      the canvas inputs, with params each sprite sets (`material_params`) and the blend
      modes, compiled on load to a program one HLSL shader runs, so materials hot reload and need
      no shader compiler. `material.eval` runs the same program on the CPU to check colors without
      a screenshot; exports check and ship the files. Milestone 7 adds the PBR inputs
- [x] A game's own HLSL shaders for canvas materials, for effects the graph can't express:
      `fragment()` and `vertex()` with canvas built-ins, which slash-cli and slash-mcp compile
      with glslang and SPIRV-Cross for every backend and the CPU (`material.eval`, frame
      captures), hot reloaded, and compiled into the material files at export
- [x] Sprites, sprite sheets and flipbooks: `Sprite2D` (frames, regions, flips, tint, `z_index`) and
      `Flipbook2D` playing `.frames.json` files, drawn in order and interpolated between fixed ticks
      so high refresh rates look smooth. Textures are PNG or BMP assets that hot reload, and exports
      ship and check them with the frames files
- [x] A 2D camera (`Camera2D`): the first enabled one in drawing order is current, with anchor
      modes, zoom, offset, rotation, limits (smoothed or not), drag margins and offsets, and
      position and rotation smoothing. The world draws through it, interpolated between ticks;
      controls stay on the screen, 2D sound is heard from the middle of the view, and
      `frame.summary` reports the world rect it shows
- [x] Canvas layers and parallax (`ScreenLayer` with `follow_viewport`, and `Parallax2D`), and a
      call that turns a point on the screen into the world through the camera: layers draw what
      their `children` hold in their own canvas, in `layer` order around the world, unlit, with
      their controls laid out and clicked where they show; the `parallax_2d` system scrolls each
      `Parallax2D`, with limits, autoscroll and repeats drawn to fill the window; `canvas.convert`
      and `canvas::to_world` turn points through the camera or a layer; `frame.summary` and
      `ui.layout` name each thing's layer; and the Godot importer converts `ScreenLayer`,
      `Parallax2D`, `ParallaxBackground` and `ParallaxLayer`
- [x] Keyframe animation tracks on any reflected property: `.anim.json` libraries of animations with
      value tracks on any component field or part of one, interpolation, easing, update and loop
      modes, and event tracks that emit world events. `Animator` plays them on its own entity or,
      through track targets, on the entities it names, `animation.eval` returns the values at any
      times, and exports check and ship the files
- [x] Tilemap layers with terrain autotiling: `.tileset.json` files cut atlas textures into tiles
      with terrain peering bits (corners and sides, corners or sides), and `TileLayer2D` keeps its
      cells as text, rows of legend keys. `tilemap.paint` paints terrain and picks the tiles that
      connect, `tilemap.set` places tiles and `tilemap.get` reads them; layers draw in runs of one
      texture, and validation and exports check every layer against its tile set
- [x] Alternative tiles and turned cells: a tile's numbered alternatives with their
      own flips, transpose, color and collision, and cells that flip or transpose their tile
      (`slope:h`), drawing and colliding turned
- [x] Isometric and hexagonal tile shapes, with their terrain peering bits: `tile_shape` (square,
      isometric, half-offset square, hexagon), the six `tile_layout`s and both offset axes, placed,
      neighbored and drawn down the screen, 16 compass peering directions, terrain painting by each
      shape's sides and corners, `tilemap.convert` between cells and points, and the shapes of
      imported Godot tile sets, with tiles' `texture_origin` lifting tall tiles on their cells
- [x] Animated tiles and tiles larger than one cell: frames laid out after the tile with columns and
      separation, per-frame durations, speed, random start times per cell, `size_in_atlas`, overlap
      checks, and Godot's animated and large tiles and Unity's `AnimatedTile`s imported
- [x] The rest of the tile set: custom data layers of seven types read with `tilemap.get`'s
      `cells` and `TileSet::custom_data`, and occlusion layers whose tiles' occluders cast
      shadows, turn with their cells and switch off with `occlusion_enabled`, both imported from
      Godot; tile navigation polygons came with navigation in milestone 7
- [x] 2D lights, occluders and normal-mapped sprites: `PointLight2D` (textured,
      with a height for normal maps), `SunLight2D` and `AmbientTint2D`, with light masks,
      z ranges and add, sub and mix blending; `Occluder2D` shadows with cull modes and PCF
      filters; `Sprite2D` normal and specular maps; and materials' `light_mode`. The material
      shader lights every lit draw, the CPU casts shadows into a shadow map, and `light.sample`
      returns how lit points are without a screenshot
- [x] Normal and specular maps on tile set atlases, and lights' `range_layer_min`/`range_layer_max`
      over canvas layers, each canvas with its own `AmbientTint2D`
- [x] 2D physics on Box2D v3: `StaticBody2D`, `MovingBody2D`, `RigidBody2D`
      and `CharacterMover2D` (`move_and_slide` with floors, walls, slopes, snapping, moving
      platforms and one-way platforms), `Zone2D` with enter and exit events, rectangle, circle,
      capsule, segment and convex shapes, concave `PolygonCollider2D`, collision layers and
      masks, pin, spring and track joints, and `physics.raycast`, `physics.overlap` and
      `physics.contacts`. Results are the same on every platform
- [x] Tile collision: collision polygons on tiles (one-way too), physics layers with a collision
      layer, mask, friction and bounce, each `TileLayer2D` a static body rebuilt when it changes,
      and `physics.raycast` reporting the cell it hit
- [x] More 2D physics: `Zone2D` gravity and damping overrides, `StaticBody2D` constant velocities,
      and `CharacterMover2D`'s `floor_block_on_wall`, `floor_constant_speed`, `wall_min_slide_angle`
      and `safe_margin`
- [x] CPU particles (`Emitter2D`): emission shapes, directions and spread, gravity, linear, radial
      and tangential acceleration, orbits, damping, angles and spin, scale, color ramps and hue
      variation, each a random range with a curve over the particle's life; sprite sheet animation,
      one-shots with a `finished` event, preprocess, explosiveness, local coordinates and draw
      orders. Seeded by entity ID, so the same scene makes the same particles on every platform, and
      `particles.eval` checks them without a screenshot
- [x] GPU particles (`GpuEmitter2D`): `.particles.json` files of particle properties, stepped
      in fixed steps (emission cycles, `fixed_fps` with interpolation, preprocess, one-shots with a
      `finished` event) and run by a compute shader on Metal, Direct3D 12 and Vulkan, for many
      thousands of particles; the same steps make the same particles on every device and on
      the CPU, where `particles.eval` lists them. Godot's `GPUParticles2D` nodes and
      `ParticleProcessMaterial` resources import
- [x] Particle graphs in text (`start` and `process` node graphs in process materials, run on the
      GPU and the CPU alike), turbulence, collision with `Occluder2D`s and tile occluders,
      sub-emitters (chains of up to 8 emitters stepping together) and trails (ribbons through copies
      that follow each particle's path). Attractors come with the 3D particles in milestone 7
      (`Emitter3D` is done)
- [x] Text with FreeType, HarfBuzz and MSDF fonts, and the `Widget`, `Label` and `ColorFill`
      controls: anchors, offsets and grow directions, rotation, scale and modulate, labels that
      wrap, align, trim with an ellipsis and draw outlines and shadows, theme overrides and
      `.font.json` font settings, drawn above the world. `ui.layout` and `text.measure` check a
      screen without a screenshot, and `scene validate` and exports catch controls that don't lay
      out
- [x] UI layout and themes: containers (box, grid, margin, center, flow and panel),
      `.theme.json` themes with type variations and a project theme, flat style boxes (rounded
      corners, borders, shadows, skew and anti-aliasing) and texture style boxes, and `Panel`,
      `Picture`, `NineSlice` and `ProgressBar`. `ui.theme` says where each of a control's
      theme items comes from
- [x] Input: keyboard, mouse, touch and gamepad events from SDL, rebindable action
      maps in `project.json` over the built-in `ui_*` actions, deadzones and strengths, touch that
      clicks the mouse, and `input.inject`, `input.state` and `input.actions` so agents press
      keys and actions and see what the game saw
- [x] Buttons, focus and hover: `Button` and `ImageButton` pressed by clicks,
      taps, `ui_accept` and shortcuts, toggle buttons and button groups, mouse filters, focus
      moved by the arrow keys, Tab and gamepads, and UI events (`pressed`, `toggled`,
      `mouse_entered`, `focus_entered` and the rest). `ui.press` and `ui.focus` drive them, and
      `ui.layout` reports each button's draw mode and which control has focus and is hovered
- [x] Check boxes and sliders: `CheckBox` (radio buttons in a group) and `ToggleSwitch`, `Slider`
      (horizontal or vertical) dragged, clicked, scrolled and stepped by keys and gamepads with
      `value_changed`, `drag_started` and `drag_ended`, and theme icons with default ones drawn by
      the engine (`builtin:` names)
- [x] Scrolling: `ScrollBar` and `ScrollBox` dragged, clicked and scrolled by the wheel, touch and
      focus, with `clip_children`; `ui.layout` and `frame.summary` report scrolls and what a clip
      cuts off
- [x] Drop-down lists and menus: `Dropdown`, `MenuButton` and `PopupList` picked by clicks, held
      clicks, taps, the arrow keys and typing, menu bars that switch on hover, check and radio items
      and separators; `ui.popup` and `ui.select` drive them, and `ui.layout` and `frame.summary`
      report the lists open and their items
- [x] Tooltips and drag and drop: `tooltip_text` shown after a pause (and menu
      items' tooltips), controls dragged and dropped onto others with a preview through the
      `DragAndDrop` component or C++ drag forwarding, and text fields' selections dragged
      between them; `ui.drag` and `ui.tooltip` drive them, and `ui.layout` and
      `frame.summary` report them
- [x] Text in every language: BiDi (SheenBidi) so right-to-left and left-to-right text mix in one
      line, right-to-left layout of controls (`layout_direction`), `text_direction` and `language`
      on labels and buttons, fallback fonts in `.font.json` files picked by language and script, and
      fonts installed on the machine for the rest, counted in `system_glyphs`
- [x] Text input in every language (`TextField`): typing, the caret, selection by
      keys, clicks and drags, undo and redo, the clipboard, secret text and `max_length`; IME
      composition for Japanese, Chinese and Korean with the candidate window placed at the
      caret; on-screen keyboards on phones by `virtual_keyboard_type`; text editing
      actions with Mac and PC shortcuts; and `input.inject` `text` and `ime` events,
      `ui.clipboard` and the text field's caret and selection in `ui.layout`
- [x] `TextArea`: text fields of several lines: typing and new lines, word wrapping, scrolling by
      wheel, finger and keys with the view following the caret and scroll bars drawn, undo history,
      the caret by character, word, row and page, selection by keys, clicks, double and triple
      clicks and drags, copying and pasting whole lines, tabs, typing over, IME composition, and the
      caret, selection and lines in view in `ui.layout`
- [x] Syntax highlighting, search and scroll bars that can be dragged in a `TextArea`: `search_text`
      and `highlight_all_occurrences` marked, `ui.search`, and grabbers in `ui.layout`
- [x] Line numbers and other gutters (`CodeEditor`): breakpoints, bookmarks and
      executing lines that move with their lines, clicks in gutters, line length guidelines
      and a `TextArea`'s own gutters of text or icons, with their rects in `ui.layout`
- [x] Audio on miniaudio's decoders: `.wav`, `.ogg` and `.mp3` sounds, `.audio.json` loops and
      randomizers, `SoundPlayer` and `SoundPlayer2D` with polyphony, pitch, pausing, distance and
      panning from an `Listener2D`, `.bus_layout.json` buses with volume, mute, solo, sends and 20
      effects (filters, EQs, delay, reverb, chorus, phaser, distortion, compressor, limiter, panner
      and stereo enhance), mixed by the fixed ticks so runs sound the same. `audio.state`,
      `audio.play`, `audio.stop`, `audio.set_bus` and `audio.capture` (levels in dB, or a `.wav`
      file) let agents hear a game without speakers
- [x] `Zone2D` audio bus overrides: 2D players inside an area whose mask they match play on its bus.
      Pitch shift, spectrum analyzer, capture and record effects (24 effects now), read and driven
      with `audio.spectrum` and `audio.record`; Godot's and Unity's pitch shifters import. (Reverb
      overrides are `Zone3D`'s, and come with 3D audio.)
- [x] Interactive music: `.audio.json` playlists (in turn, with fades and shuffle), synchronized
      layers and interactive clips with transitions (on the beat or bar, fades, filler clips, auto
      advance and hold and return), steered by a player's `parameters` (`switch_to_clip`,
      `stream_<index>_volume_db`), with the clip playing in `audio.state`
- [x] More audio: generated and polyphonic streams
- [x] More audio: microphone input
- [x] `frame.capture`: the frame the window shows, drawn on the CPU by a software render
      device that shades as the GPU device does, so the pixels are the same on every machine;
      returns pixel colors, a PNG (an image block over MCP) or a file, for a region and at a
      scale
- [x] Replays: `replay.record` (or `slash-cli run --record`) writes a `.replay.json` file of a
      run (the start, the ticks stepped, input and commands, with hashes along the way);
      `replay.run` plays it back exactly in any session, stops at a tick, and reports the first
      tick a changed game goes another way and what differs at the end. 2D physics steps the
      same in every session that holds the same world
- [x] Time travel: `replay.seek` jumps a recorded run to any tick, by a number of ticks or to
      the first tick a condition holds, where every query command works, so a bug can be
      reproduced and inspected at the moment it happened. Forward goes on from where it is;
      back plays from the start
- [x] Debug overlay, drawn with the UI and text above: F3 in `slash-cli run` shows frame stats, the
      tick, what was drawn and the bodies under the mouse, with Pause, Step and Shapes buttons that
      run the same commands an agent would; collision shapes drawn (`--debug-collisions`,
      `frame.capture`'s `collisions`), and `debug.overlay` for agents
- [x] A test command that steps a game headless and returns only the checks that failed:
      `test.run` (and `slash-cli test`) runs `.test.json` tests, each a scene and command calls
      with what their replies must hold, in sessions of their own that can't write files, and
      returns each failed check (a failed command, a reply that doesn't match, a warning or error
      logged) with a JSON Pointer into its file; a whole-project run adds `storyboard.check`, and
      games made by `slash-cli init` start with a test their CI runs
- [x] Watch conditions: `run.until` steps a game headless until a condition on component
      fields holds (say, the player below the floor) or a tick limit passes, and returns the
      tick and the matching entities
- [x] Frame summaries: `frame.summary` says what the window shows as data instead of an image:
      each sprite, tile map layer, particle emitter and control that shows, in drawing order,
      with its rect, its text and how much of it shows; what is covered, offscreen or clear;
      what can't draw; and, with `map`, a text picture of the frame
- [x] Importing games made with other engines: `project.import` (and `slash-cli import`)
      converts another engine's project into this one in one call and reports what didn't
      convert and why. Godot first, then Unity; Unreal follows the 3D work in milestone 7
  - [x] Godot 4 projects: scenes (nodes to entities and components), `SpriteFrames`, textures, sounds and fonts, the input map and
        project settings. Each GDScript or C# script becomes a storyboard task to port it to
        C++, and a report keeps what the port needs: the values each node gave its exported
        variables, signal connections, groups, autoloads and the entity of every node path
  - [x] Godot scenes that instance other scenes stay instances, holding only their overrides
  - [x] Godot's `TileSet` resources, `TileMapLayer` nodes and the old `TileMap`'s layers,
        themes, `LabelSettings` resources and audio bus layouts, with the project's theme and
        buses
  - [x] Godot's tile physics layers, collision polygons, alternative tiles and flipped or
        transposed cells
  - [x] Godot's `AnimationPlayer` nodes and their animation libraries, with value, bezier and
        method tracks, through track targets
  - [x] Godot's music and sound settings: `AudioStreamRandomizer`, `AudioStreamPlaylist`,
        `AudioStreamSynchronized` and `AudioStreamInteractive` resources, and the loops and
        beats sounds' `.import` settings give them (a WAV file's own `smpl` loop included)
  - [x] Unity projects: 2D scenes, prefabs (nested prefabs and variants staying instances),
        sprites, cameras, 2D physics, sounds, both input systems and project settings, measured
        in pixels. Each C# script becomes a storyboard task, with the values each object gave
        it in the report
  - [x] Unity's rectangular tile maps: a tile set from the sprites cells show, with polygons
        from sprites' physics shapes, alternatives for cell colors and turns from cell matrices
  - [x] Unity's Animator controllers and animation clips: an animation library per
        controller, an animation per state, curves keyed for SlashEngine's tracks, and the state
        machine as a storyboard task
  - [x] Unity's audio mixers and 2D joints: one bus layout from every mixer's groups, with
        their effects and Duck Volume sends as sidechains, and hinge, spring and slider joints as
        pin, spring and track joints
  - [x] Unity's uGUI and TextMesh Pro: canvases and their scalers, rects as anchors and
        offsets, images, text, buttons, toggles, sliders, scroll bars, input fields, scroll
        views, masks and layout groups as controls and containers, with UI events'
        calls in their scripts' tasks
  - [x] Unity's 2D lights: the global light as a `AmbientTint2D`, spot, freeform and sprite
        lights as `PointLight2D`s through textures of their shapes and falloff, sorting layers as
        z ranges, shadow casters as occluders and sprites' normal maps
  - [x] Unity's isometric and hexagonal tile maps: each Grid's cell layout and swizzle as a tile
        set's shape, layout and offset axis, layers moved so their cells stay where Unity draws
        them, and tile anchors and sprite pivots as `texture_origin`
  - [x] Godot games exported as a `.pck` file or an executable unpacked back into their
        projects and imported: binary scenes and resources as text, script tokens as source,
        `project.binary`, textures, sounds and fonts, for games the user made or has the rights
        to. Encrypted packs are refused, never decrypted
  - [x] Unity builds unpacked back into a project, the same way: Windows, macOS, Linux, web,
        Android and iOS builds, Mono or IL2CPP, rebuilt by AssetRipper (GPL, so run as a program
        of its own and installed on first use), with Unity's package scripts given their GUIDs
        back and sprites saved as assets kept on their atlases. Encrypted bundles are refused,
        never decrypted

Exit: an agent builds a sample game (`samples/paddle-rally`) end to end and exports it to all six platforms.

### Milestone 6: Hot reload, AI and profiling (Done)

- [x] Gameplay as a C++ shared library that reloads on rebuild and keeps world state: a game's
      code in `project.json`'s `gameplay.sources`, registered with `SLASH_GAME_MODULE`, linked
      into exports for every platform and loaded by the tools on macOS and Linux.
      `gameplay.build` and `slash-cli build` compile it and return compiler errors with file and
      line; the new code swaps into the running world, keeping each entity and the fields the
      code still has and reporting what it dropped. Libraries built against other engine headers
      or with another compiler are refused, and scenes are checked by the components the sources
      declare when the code isn't built
- [x] SDK packages, so a game adds a closed vendor SDK (an ad network, DLSS, Steamworks, a store or
      analytics service) without touching the engine. Nothing from the SDKs enters this repository
  - [x] An `sdk.json` file per SDK (`$cli schema sdk`): for each platform the static or dynamic
        libraries, Apple frameworks and xcframeworks, Java `.jar` files, the files shipped
        beside the game, and the Info.plist, entitlement and Android manifest entries it needs.
        Binaries come from the vendor's URL pinned by SHA-256, or from a path the developer
        gives; API keys are named environment variables, as signing secrets are
  - [x] Exports fetch, check and link each preset's SDKs on all six platforms, Apple frameworks
        without CocoaPods, and list the SDKs each build includes, shipping their license files
        with the game so they stay visible
  - [x] Android `.aar` files and Maven packages, their dependencies resolved without Gradle
        (`sdk lock` pins them in `sdk.lock.json`) and their manifests, resources and native
        libraries merged into the APK
  - [x] Engine interfaces that SDK glue code implements for ads, analytics and purchases
        (`engine/services`: `AdsBackend`, `AnalyticsBackend` and `PurchasesBackend`), with a
        test backend sessions run on, so headless runs and CI need no vendor binary
  - [x] Glue code in SDK packages that registers backends when the game starts (`sources`,
        `register`), and bridges for backends written in Java or Objective-C (`java`,
        `backends`), with analytics flushed when the game goes to the background
  - [x] `render::Upscaler`, the interface glue code adds a vendor's upscaler through, with the
        render scale for the 2D world, bilinear and FSR 1 built in (`rendering.scaling`)
  - [x] Achievements, leaderboards and sign-in, behind an interface of their own
        (`GamesBackend`, with Java and Objective-C bridges and sdk.json's `backends.games`),
        on the test backend in sessions
  - [x] `sdk.add` (from a folder, a git repository or a URL) and `sdk.check` (missing files,
        keys and platforms), with an example SDK package built in CI from a stand-in library
- [x] Imported scripts as C++ skeletons: `project.import` writes a component for each script's
      exported variables, events for its signals and a system with its functions for the agent
      to fill in, beside the storyboard task (GDScript, Godot's C# and Unity's C#)
- [x] `build.check`: compiles only the changed gameplay files and returns errors as data (file,
      line, message and the compiler's suggested fix), with no build log to read
- [x] Job system, so systems run in parallel before the 3D work in milestone 7 needs it
- [x] Profiling
  - [x] Tracy (the `tracy` build preset) and per-system timings in `perf.stats`, which reports
        frame pacing since milestone 5, in every session
  - [x] A per-system memory report: `perf.stats`'s `memory` gives the process's memory and what
        the world, components, assets, physics, audio, particles and glyph atlases hold, and a
        running game's GPU textures
- [x] `ai::Provider` with OpenAI-compatible, Anthropic and Gemini adapters
  - [x] The interface and the three adapters (tools, structured output, images, streaming and
        the providers' reasoning kept between turns), roles in `providers.json`, engine commands
        as a model's tools, and `ai.providers` and `ai.complete` with the `network` capability
  - [x] TLS for hosted providers' `https://` APIs, checked against the system's certificates on
        every platform, and proxies as curl reads them
  - [x] Games calling models: `ai::ask` from gameplay code with replies as world events, the
        same replies at the same ticks in headless runs, and exports that ship `providers.json`
  - [x] Web exports calling models through the browser's `fetch`, streaming, with retries on
        the browser's timers
- [x] `ReplayProvider` so tests that use a model run offline
- [x] A benchmark of standard agent tasks that counts calls and tokens
  - [x] Scripted tasks played through MCP with checks, an estimate of tokens written and read,
        and a baseline `ctest` holds every pull request to (`slash-cli bench`)
  - [x] Live runs on a schedule: a model through `ai::Provider` does each task from its prompt
        (`slash-cli bench --live`, weekly in `.github/workflows/bench.yml` once a model is set)
- [x] Storyboard review: a model through `ai::Provider` reads new text and assets against the
      storyboard and reports likely contradictions as advisory findings (`storyboard.review`)
- [x] `project.map`: a generated map of the project's systems, components, scenes and source
      files, linked to the storyboard, so agents in a large codebase find code without guessing
- [x] `api.search`: finds engine and project C++ functions and types by name or purpose and
      returns their signatures, docs and the verified examples that use them
- [x] Playtests and tuning sweeps: `playtest.run` runs many headless copies of a game at once,
      driven by simple scripted bots and each with different values (jump height, enemy speed),
      and returns a summary of the results per value
- [x] Autopilot playtests: [Autopilot](https://github.com/ramenvr/autopilot) (Apache 2.0), an
      agent that plays a game to explore it for bugs, verify a claim or reach a goal, plays
      SlashEngine games through `slash::autopilot::Bridge`, a port of its Godot plugin's game side
      (`slash-cli run --autopilot-run`, with the run's verdict as the exit code and its report in
      the project; [reference](reference/autopilot.md))
  - [x] SlashEngine's own playtest agent, which plays the same runs through the bridge with any
        model providers.json names, so no Autopilot install or paid plan is needed
        (`--autopilot-agent <role>`; [reference](reference/autopilot.md#slashengines-own-agent))
- [x] Asset library and generator, so agents reuse generated assets instead of making them again
      ([design](design.md#asset-library-and-generation))
  - [x] A library shared by every project on the machine: each asset stored once by content
        hash, with the request that made it, its generator, model, seed, license, tags and a short
        text description agents can read instead of the file
  - [x] `asset.search` by text, tags and type; agents search before they generate
  - [x] `asset.generate` through generator adapters for hosted and local image and audio
        models, behind the same interface style as `ai::Provider`; an exact repeat of an earlier
        request returns the stored asset with no model call
  - [x] Iteration: `asset.refine` makes a new version linked to its parent, so every asset keeps
        its history and can be rolled back
  - [x] Ready-to-use forms: imported and compressed for each platform once, then cached
  - [x] Feedback: agents record results with `asset.feedback`, by hand or automatically from
        the storyboard's palette and budget checks; feedback ranks search results, picks between
        candidates and is passed back into later prompts, with the storyboard's style
  - [x] Automatic feedback from the headless test command and frame summaries: `asset.check`
        (run by `test.run`) looks at every scene that draws a library file and records what it
        finds, with `frame.summary`'s `contrast` for what is hard to see
  - [x] Team sharing: the library syncs with a store the team hosts, such as a shared folder or
        a library server that `slash-cli` runs, so a teammate's request finds assets someone
        else already made
  - [x] A test generator, so agents and CI can use the library headless with no model or key
- [x] Soundtracks: agents plan, write, arrange and check a game's music, played by the
      interactive music already built in milestone 5 ([design](design.md#soundtracks)). The
      parts that need no model (scores, analysis, arranging and checks) can come first
  - [x] Music in the storyboard: themes for characters, places and factions (key, tempo,
        instruments, mood), a loudness target, and a cue sheet saying which cue plays in each
        scene, story beat and game state; `soundtrack.plan` drafts the cue sheet from the
        storyboard and the project's scenes
  - [x] Scores as text: `.score.json` tracks of notes in beats, with tempo, meter, key and named
        sections, plus MIDI import and export, so an agent can change one bar or one instrument
        exactly instead of making the whole piece again
  - [x] `soundtrack.render`: scores played through a SoundFont synth (TinySoundFont) into one
        `.ogg` stem per track, with `bpm`, `beat_count` and `bar_beats` filled in
  - [x] Generated and imported music: music models through the asset library's generator
        adapters, and composers' tracks and stems imported as library assets, each with its
        generator or author and license recorded
  - [x] `soundtrack.arrange`: turns a cue sheet into `.audio.json` files the runtime already
        plays: cues become interactive clips, intensity levels become synchronized layers,
        and transitions land on the bar, with filler clips as stingers
  - [x] `audio.analyze`: tempo and beat grid, key, loudness (LUFS) and true peak, clipping,
        silence, frequency balance and how cleanly a loop joins, so agents judge music without
        listening
  - [x] `soundtrack.check`: missing cues, beat counts that don't match a file's length, loops
        that click, transitions off the bar, keys that clash across a transition and
        loudness off target; run by the headless test command and CI
  - [x] A music timeline: `run.until` and `playtest.run` report which clip played when and
        every transition, so agents can check the music follows the game

### Milestone 7: 3D feature set (Done)

- [x] Clustered renderer with PBR materials, plus a low-end path for web and mobile
  - [x] Meshes, a depth buffer and `Surface3D`'s PBR inputs lit by up to 64
        directional, omni and spot lights in every render device by the compatibility
        renderer (the low-end path), with the software device's CPU twin
  - [x] The clustered renderer's lights: 8 directional and 512 omni and spot lights
        sorted into screen tiles and depth slices on the CPU, read from storage buffers on
        Vulkan, Metal, Direct3D 12 and WebGPU and by the software device's twin;
        `rendering.renderer` picks `clustered` or `compatibility`, which the
        OpenGL drivers always draw
  - [x] 3D nodes in scenes: `Transform3D` trees, `Model3D` with eight primitive meshes, `Surface3D`,
        `Camera3D`, `SunLight3D`, `PointLight3D`, `SpotLight3D` and `Environment3D`, drawn under the
        canvas by every game and by `frame.capture`
- [x] A game's own 3D shaders (`shader_type spatial`)
  - [x] `fragment()` gives a mesh's surface (`ALBEDO`, `ROUGHNESS`, `NORMAL_MAP`, `EMISSION`,
        `ALPHA` and the rest, built-ins in view space), lit by the engine's 3D
        lighting: compiled into the mesh shader's compatibility, clustered and prepass stages for
        Vulkan, Metal, Direct3D 12, WebGPU and OpenGL and run by the software device on 2x2
        quads; `.material.json` files with `"shader_type": "spatial"` and render
        modes, drawn through `Model3D.material`
  - [x] `vertex()` moves a mesh's corners (built-ins in the mesh's space, or the
        world's with `world_vertex_coords`), in the motion prepass with the frame before's
        place and time, and the shadow pass reads the shader: its `vertex()`, and its
        `fragment()` where it cuts out with `ALPHA_SCISSOR_THRESHOLD`
  - [x] `light()` lights a mesh once a light in place of the engine's light model, with
        light built-ins (`LIGHT`, `LIGHT_COLOR`, `ATTENUATION`, `DIFFUSE_LIGHT`,
        `SPECULAR_LIGHT` and the rest), in the compatibility and clustered stages and on the
        software device
- [x] Cascaded, omni and spot shadows
- [x] Post-processing: tonemap, bloom, SSAO, SSR, depth of field, auto exposure, color grading
  - [x] The compatibility renderer's tonemappers (linear, Reinhard, filmic, ACES, AgX),
        exposure, glow, brightness, contrast, saturation and 1D or 3D color correction LUTs in
        every render device, set by `Environment3D`
  - [x] The clustered renderer's HDR world: sky and meshes drawn linear in half floats, glow
        through up to seven levels with weights, strength, normalization and five blend
        modes, tonemappers and whites (AgX's own white and contrast), on Vulkan,
        Metal, Direct3D 12, WebGPU and the software device
- [x] Auto exposure and the exposure multiplier (`CameraLens` on a camera or `Environment3D`):
        clustered renderer frames measured in blocks of 8 down to one brightness, adapting over game
        time, on every clustered-renderer device
- [x] Depth of field: `CameraLens`'s far and near blur by depth, with the box, hexagon and circle
        bokeh shapes at every quality, on every clustered-renderer device
  - [x] SSAO: a normal prepass and Intel's ASSAO passes at every quality (deinterleaved depth,
        adaptive samples at ultra, edge-aware blur), set by `Environment3D` and `rendering.ssao`, on
        every clustered-renderer device
  - [x] SSR: a Hi-Z trace reading the frame before, blurred levels by roughness and a resolve at
        half size, set by `Environment3D` and `rendering.ssr`, on every clustered-renderer device
- [x] Baked lightmaps and probe-based global illumination
  - [x] Reflection probes (`ReflectionProbe`): cubes captured into one atlas, box projection,
        blending where probes overlap and their ambient modes, on every clustered-renderer device,
        imported from Godot and Unity scenes
- [x] Baked lightmaps (`BakedLighting3D`): meshes unwrapped with xatlas, direct light, soft shadows,
        bounces and the environment traced on the CPU, denoised, and drawn on every device;
        `lightmap.bake`, imported from Godot scenes
  - [x] Light probes for meshes that move (`BakedLighting3D`): placed on an octree
        over the static meshes and at `LightProbe3D`s, traced with the lightmap, joined into
        Delaunay tetrahedra with a BSP tree, and drawn on every device as moving meshes'
        ambient light
  - [x] VoxelLighting3D: static meshes voxelized into an octree by `voxel_lighting.bake`,
        lights injected into its cells on the CPU as they change (shadows, two bounces,
        propagation up the octree), and cones traced for ambient light and reflections on
        every clustered-renderer device
  - [x] Moving meshes lighting `VoxelLighting3D`: plotted into the cells' light from six sides each
        frame they move, lit by the same lights
  - [x] VoxelGIs imported from Godot scenes: their settings, camera attributes and baked cells
        (`.tscn`, `.tres` or `.res`) as `.voxellight.json` files, and the cones setting
- [x] Render scale and upscalers: bilinear, FSR 1 and FSR 2/3 (AMD's FidelityFX code, MIT) on every
      backend and MetalFX on Apple, set in `project.json` and changeable while a game runs; a
      `render::Upscaler` interface lets a game add DLSS, XeSS or FSR 4 with its vendor's SDK,
      outside the repo, since those ship only as closed binaries
  - [x] Bilinear and FSR 1 on every backend and the software device, the `render::Upscaler`
        interface and `display.set`'s `scaling`, scaling the 2D world under the UI
  - [x] Temporal antialiasing: a jittered camera, motion vectors from the clustered renderer's
        prepass (transforms, skins and the camera) and a TAA resolve, on every clustered-renderer
        device
- [x] FSR 2.2: the 3D world drawn at the render size with a jittered camera and rebuilt at the
        window's size by AMD's passes, on every clustered-renderer device, with Godot's `scaling_3d`
        settings imported
  - [x] The sky's motion vectors worked out from the depth in FSR 2, and the sky jittered with
        TAA and FSR 2
  - [x] FSR 3.1's upscaler, the scaling mode `fsr3`: AMD's passes over the depth, motion vectors
        and jittered camera that FSR 2 uses, on every clustered-renderer device
  - [x] MetalFX on Apple's GPUs: Apple's spatial scaler over the world, and its temporal one over
        the depth, motion vectors and jittered camera that FSR 2 uses, falling back where Metal has
        neither
  - [x] Temporal upscalers through `render::Upscaler`, on the depth, motion vectors and jittered
        camera that FSR 2 uses: a game's `render::TemporalUpscaler` runs in FSR 2's place with
        the native API's device, command buffer and textures
  - [x] FSR 3 frame generation, once the render device controls presenting frames
    - [x] AMD's optical flow and frame interpolation as a CPU twin, and
          `RenderDevice::generate_frame` on the software device, from the prepass's depth and
          motion vectors (`Scene3D::frame_generation`)
    - [x] The GPU and WebGPU devices, held to the CPU twin
    - [x] Presenting and pacing generated frames between a running game's frames
- [x] Hardware ray tracing: acceleration structures and ray queries in `render::RenderDevice`,
      native on Vulkan, Direct3D 12 and Metal beside SDL3's GPU API (which has none), with a CPU
      twin on the software device; ray-traced shadows, reflections, ambient occlusion and GI,
      falling back to the raster and probe paths where the hardware has none (the web, older
      phones)
- [x] Ray-traced shadows on the software device: `rendering.ray_tracing`, rays from the clustered
        renderer's prepass toward the first 8 shadowed lights, soft by the lights' sizes, shadow
        maps where a device can't trace rays (`RenderDevice::ray_tracing`)
  - [x] Acceleration structures and ray queries on Vulkan: the GPU device asks for
        `VK_KHR_acceleration_structure` and `VK_KHR_ray_query` where the GPU has them and
        records the structures and a ray query compute shader into SDL's command buffer
  - [x] Direct3D 12 and Metal: Metal's encoders run the shaders as MSL on Macs whose GPU
        supports ray tracing (macOS 13 or later), and Direct3D 12 runs them as DXR 1.1's inline
        ray queries, compiled to DXIL by DXC in CI, every effect above and the GPU's lightmap
        bakes on each
  - [x] Ray-traced reflections on the software device: `rendering.ray_tracing.reflections`
        traces the environment's SSR by rays reflected about GGX's microfacet normals, lit as
        the path tracer's bounces, with SSR where a device can't trace them
  - [x] Ray-traced reflections on Vulkan: a ray query compute shader shades what rays meet from
        the draws' materials, the copies of their vertices the structures are built from, and
        their textures, lit by the frame's lights through traced shadows and the sky's radiance
  - [x] Ray-traced ambient occlusion: `rendering.ray_tracing.ambient_occlusion` traces the
        environment's SSAO by rays over each pixel's half of the sphere, on the software device
        and Vulkan, with SSAO where a device can't trace rays
  - [x] Ray-traced global illumination on the software device:
        `rendering.ray_tracing.global_illumination` traces each pixel's ambient light by
        cosine-weighted rays lit as the path tracer's bounces, smoothed across its surface
  - [x] Ray-traced global illumination on Vulkan: the reflections' ray query shader traces each
        pixel's light rays, then smooths them across its surface, into the screen texture the
        meshes take their ambient light from
  - [x] DXC for Direct3D 12's ray tracing shaders (shader model 6.5): a CI workflow builds
        Microsoft's DXC (NCSA) from pinned source and compiles their HLSL to signed DXIL, which
        is committed, so no machine needs DXC and games ship none
- [x] Path tracing: a GPU path tracer that bakes the lightmaps above, and renders progressive
      reference stills that `frame.capture` can return, so agents compare the real-time frame with
      ground truth
  - [x] Progressive reference stills on the CPU: `frame.capture`'s `path_trace` traces paths
        through a bounding volume hierarchy of the frame's triangles, shaded as the live frame
        shades them, and adds samples up over captures
  - [x] The same tracer on the GPU, through the ray queries above: Vulkan traces each frame's
        paths with the software device's code and random numbers, and `display.set`'s
        `path_trace` path traces a running game's window
  - [x] Lightmaps baked on the GPU: `lightmap.bake`'s `device` `"gpu"` traces the direct light,
        bounces and light probes with Vulkan's ray queries, ported from the CPU lightmapper with its
        random numbers
- [x] Procedural, physical and panorama skies and fog, and the sky's light on meshes (ambient
      light and reflections), in the compatibility renderer
- [x] Volumetric fog
- [x] Volumetric fog in the clustered renderer: froxels lit by every light through its shadows, the
        ambient light and the sky, reprojected from frame to frame, blurred and gathered, over the
        meshes and the sky, on every clustered-renderer device and its CPU twin, imported from Godot
  - [x] `FogVolume` and `FogVolumeLook`: box, ellipsoid, cone, cylinder and world volumes added in
        fixed point, with density, height falloff, edge fade, albedo and emission,
        imported from Godot
  - [x] VoxelLighting3D's light in the fog (`gi_inject`), taken in the density pass
- [x] Clustered decals (`Decal`): albedo, normal, ORM and emission textures in one atlas, fades,
      cull masks and the project's decal filter, imported from Godot
- [x] 3D particles
  - [x] `Emitter3D`: emission shapes (ball, box, points, ring with its cone), cone
        spread with flatness, forces, damping, curves, color ramps and the align, rotate and
        disable-z flags, drawn as the entity's mesh at each particle with `Surface3D`'s
        billboard modes and particle frames, sorted by view depth; the same particles on every
        platform and thread count, `particles.eval` in 3D, and Godot's `CPUParticles3D` nodes
        imported
  - [x] `GpuEmitter3D` with process materials, attractors and collision shapes, imported
        from Godot
    - [x] `GpuEmitter3D` stepped in fixed steps (emission cycles, `fixed_fps`, preprocess,
          one-shots), process materials read with 3D fields (ring emission, flatness,
          directional velocity, scale over velocity, per-axis curves), up to four draw passes
          with draw orders, transform alignment and visibility boxes, and `particles.eval`
    - [x] The steps, the view depth sort and the draw passes' meshes in compute shaders on
          Metal, Direct3D 12, Vulkan and WebGPU, with the CPU twin on the software and OpenGL
          devices
    - [x] Attractors (sphere, box and vector field), paired with the emitters whose visibility
          boxes and layers they meet
    - [x] Collision shapes (sphere, box, SDF, height field)
      - [x] Spheres and boxes, with rigid and hide-on-contact collision and
            `collision_size`
      - [x] Signed distance fields baked by `particles.bake_sdf` and height fields drawn from
            above, following the camera
    - [x] Godot's `GPUParticles3D` nodes and 3D process materials imported, with their
          attractors and colliders
- [x] Generated LODs with meshoptimizer and occlusion culling
  - [x] Generated LODs, made with meshoptimizer, which the renderers pick by distance, `lod_bias`
        and the project's threshold, imported from Godot
  - [x] Occlusion culling (`Occluder3D` and a raycast culler): quad, box, sphere, polygon and baked
        shapes, `occluder.bake` and the project's settings, imported from Godot
- [x] 3D physics on Jolt: rigid bodies, joints, character controller, vehicles
  - [x] Static, moving, rigid and character bodies, zones with gravity and damping
        overrides, every shape, `move_and_slide` and the queries
  - [x] Pin, hinge, slider, cone and six-axis joints, and `WheeledBody3D` with
        `Wheel3D`
  - [x] Ragdolls: `SimulatedBone3D` bodies and joints that follow a model's bones or move them
- [x] Skinned meshes, animation blending, state machines, root motion, two-bone and FABRIK IK
  - [x] glTF skins skinning meshes, model animations played by `Animator` (alone or
        `from` a `.anim.json` animation) and `Skeleton3D` bone poses; `skeleton.get`
  - [x] FBX skins and animation stacks
  - [x] Blend trees, one-shots, transitions and blend spaces with root motion (`AnimationGraph`
        and `.animtree.json`); `animation.tree` and `animation.set_parameters`
  - [x] State machines with travel, conditions and grouped and nested machines
  - [x] Advance expressions over a tree's variables and triggers
  - [x] Two-bone, FABRIK, CCD and Jacobian IK with joint limits (`TwoBoneIK3D`,
        `FabrikIK3D`, `CcdIK3D` and `JacobianIK3D`)
  - [x] Bone sockets (`BoneSocket3D`): entities that follow a bone after the
        animations and IK, carrying what hangs under them
- [x] Navigation in 2D and 3D
  - [x] Navigation meshes and polygons (`.navmesh.json`, `.navmesh2d.json`), regions, links,
        layers, edge connections and agents' paths, found by A* over polygons;
        `navigation.path`, `navigation.closest`, `navigation.random`, `navigation.map` and
        `navigation.agent`
  - [x] Baking navigation meshes from a scene's geometry on Recast in 3D, and polygons on
        Clipper2 and polypartition in 2D (`navigation.bake`)
  - [x] Avoidance on RVO2 for agents and obstacles, and obstacles cut out of bakes
  - [x] Navigation layers on tile sets: each cell a region of its tile's navigation polygons,
        and tiles' outlines and collision polygons in 2D bakes (`TileLayer2D`);
        imported from Godot
- [x] 3D audio (`SoundPlayer3D` and `Listener3D`)
  - [x] Attenuation models, panning, the high shelf that muffles distant sounds, emission
        angles, Doppler and `Zone3D` bus and reverb overrides, in stereo
  - [x] Up to 7.1 speakers: a buffer and effects per speaker pair, Spcap panning for 3D sounds, mix
        targets, and `audio.state` and `audio.capture` per speaker
- [x] Level geometry and terrain
  - [x] Solid shapes on Manifold: boxes, spheres, cylinders and cones, tori,
        polygons pushed or spun, meshes and combiners; drawn, colliding and baked into
        navigation meshes, with `solid.get`
- [x] `Spline2D`, `Spline3D`, `SplineFollower2D`, `SplineFollower3D` and `SolidExtrusion3D`'s path
        mode: curves baked with up vectors and tilt, followers placed each tick, and `path.get`
  - [x] `BlockMap3D` and `MeshLibrary` for grid-based tile placement: items of a
        `.blocks.json` library in cells written as rows of legend keys, turned the 24
        ways, drawn and colliding by octant, navigation regions per cell, with `blockmap.set`,
        `blockmap.get` and the cell a ray hits
  - [x] Heightmap terrain with splat materials and LOD: `Terrain3D` heights from 16-bit
        `.height.png` files, drawn in chunks by its quad tree with seams stitched, four textures by
        splat map, a color map with holes, colliding as a height field and walked by navigation
        bakes, with `terrain.generate`, `terrain.brush` and `terrain.get`
- [x] glTF 2.0 models (`.gltf` and `.glb`: meshes, materials and textures) on `Model3D`,
      and JPEG textures
- [x] OBJ models (`.obj` with their `.mtl` libraries) on `Model3D`
- [x] FBX models through ufbx
- [x] Blender `.blend` files: the engine runs the artist's own Blender in the background to convert
      them to glTF, so no Blender code is linked or shipped
- [x] 3D scenes in `project.import` from Godot and Unity projects, and Unreal Engine projects
      imported through the user's own Unreal Editor: its project files are a closed binary
      format, so the editor exports the levels and assets and the importer converts what it
      writes. GameMaker and RPG Maker projects come after
  - [x] Godot's 3D nodes: transforms, primitive meshes and materials, instanced and mesh model
        files, cameras, lights, `Environment3D` and skies, 3D bodies and collision shapes, 3D
        sound and the 3D project settings
  - [x] Godot's CSG shapes, paths, `BlockMap3D` and mesh libraries (text and binary), joints,
        vehicles and navigation nodes, meshes and polygons
  - [x] Godot's `AnimationTree`: blend trees, blend spaces, transitions, state machines and
        their parameters and advance expressions, on a model's own animations or a player's
        libraries
  - [x] Godot's 3D animation tracks, as node tracks on a model's bones and `Transform3D` tracks
        on a scene's 3D nodes
  - [x] Godot's skeletons: a model's bone poses, IK modifiers, ragdolls and bone attachments
  - [x] Godot's HTerrain data: heights, splat and color maps, texture sets and shader settings
  - [x] Unity's 3D scenes: transforms mirrored into the engine's axes, built-in meshes, model
        instances, Standard and URP materials, cameras, lights, 3D bodies and colliders,
        character controllers, 3D sound, LOD groups, skyboxes, ambient light and fog
  - [x] Unity's meshes picked out of models, as glTF files of their own, and mesh colliders of
        models
  - [x] Unity's Animator state machines as `AnimationGraph` state machines: sub-state
        machines, Any State, entry and exit, muted and solo transitions, exit times and
        durations, with conditions as advance expressions and parameters as the tree's
        variables and triggers
  - [x] Unity's blend trees as blend spaces: 1D and 2D, nested, their positions set from the
        controller's parameters
  - [x] Unity's terrains as `Terrain3D`s: heights, alpha maps, layers, holes and the collider
  - [x] Unity's 3D animation: Animators on 3D objects and on models' instances, clips moving
        `Transform3D` and the models' nodes, and model clips played from the converted models
  - [x] Unity's humanoid animation, retargeted from one model's Avatar to another's, and root
        motion taken out of the pose by the `AnimationGraph`
  - [x] Unity's skinned meshes: nodes posed in a scene as the model's `Skeleton3D`, objects on
        nodes as `BoneSocket3D`s, and models unpacked into objects folded back into one
  - [x] Unity's particle systems in 3D scenes as `Emitter3D`: shapes, emission and bursts,
        start values, gravity and force, color, size and rotation over each life, texture
        sheets, billboards and mesh particles, with Unity's default particle material
  - [x] Unreal Engine levels and assets through the user's own Unreal Editor: a Python script
        the editor runs headless exports each level's actors and components, Enhanced Input,
        static meshes as glTF and sounds as WAV; the importer converts meshes with their
        collision, lights in Unreal's units, the sky and fog, cameras and spring arms, bodies,
        shapes, volumes, sounds, both input systems and the settings, and makes a task per
        Blueprint and C++ class
  - [x] Unreal's materials and their overrides (a copy of the mesh drawn with them) and skeletal
        meshes playing their animation sequences
  - [x] Unreal's C++ classes as skeletons, as Unity's scripts are: properties as a component the
        level's actors fill in, delegates as events and functions as stubs the system calls
  - [x] Unreal's landscapes as `Terrain3D`s, their heights exactly as Unreal keeps them
  - [x] Unreal's Animation Blueprints' sequences as an `AnimationGraph` state machine for their
        task to join
  - [x] Unreal's Niagara particles as `Emitter3D` and `GpuEmitter3D`, read from the text
        Unreal writes of a system
- [x] 3D in the asset library and generator ([design](design.md#3d-assets))
  - [x] Parametric models: agents write a `.model.json` recipe of shapes, CSG on Manifold,
        extrusions, lathes, bevels and arrays, and the engine builds the mesh; the library keeps
        the recipe, so refining means changing a number
  - [x] Concept image first: generate and review a cheap image, then make the 3D model from it,
        with the image kept as the model's parent: `asset.generate`'s `image` (Stability AI's
        image to 3D, or the test generator's reliefs), and `review` makes it again with what was
        wrong until it is accepted
  - [x] Game-ready cleanup for every generated or imported mesh: real-world scale, pivot and up
        axis, a triangle budget with meshoptimizer, UVs with xatlas, PBR textures with baked-in
        lighting removed, LODs and collision hulls: `model.cleanup` turns, delights, sizes,
        pivots, simplifies to the storyboard's budget, makes LODs, unwraps, makes collision
        (trimesh, convex hull or V-HACD convex decomposition) and writes a `.glb` file,
        and models collide by import hints
  - [x] Automatic review: headless turntable renders, geometry checks (budget, scale, holes,
        texel density) and a vision-capable model comparing the views with the request, all
        recorded as feedback (`asset.review`), and a rejected model made again within a call
        budget (`asset.generate`'s `review`)
  - [x] Text descriptions of 3D assets: size, pivot, parts, materials, triangle count and
        attachment points, so agents place models without loading images
  - [x] Named parts and attachment points, so wheels turn, doors open and parts from different
        models combine
  - [x] Auto-rigging through a generator adapter, retargeted to one standard humanoid skeleton
        so every library animation works on every character
    - [x] Retargeting rigged humanoids to the standard humanoid skeleton: `model.retarget` guesses
          the bone map, renames the bones and turns their rests (overwriting the axis, optionally
          fixing an A-pose's silhouette), and animations play across models in proportion to their
          heights
    - [x] Rigging an unrigged mesh through a generator adapter: `asset.refine`'s `rig` with
          Meshy's rigging (`meshy-rig`) or the test generator's placeholder rig, retargeted
          before the library keeps it
  - [x] The storyboard's style section (palette, reference images, triangle and texel
        budgets), refined from accepted assets and sent with every request so a game's assets
        match
  - [x] Tileable PBR materials from the 2D generator, shared through the material graph instead
        of a unique texture per model: `asset.generate`'s `material` type makes the image tile,
        works out normal and roughness maps and writes a `.standard_material.json` file that
        recipes name or `extends`
  - [x] Imported assets: files from Blender and other tools, asset stores or a team's own
        artists go into the library like generated ones, with the same cleanup, text
        description, review, versions and a license the importer records; editing the source
        file makes a new version
  - [x] A Blender bridge: agents build assets by running Blender headless with Python scripts
        as a generator; the script is saved with the result, so the asset can be rebuilt or
        tweaked later
  - [x] Complex assets: an asset made of other library assets (a building of walls, doors and
        props, a character with outfits) that references its parts by hash, so shared parts
        are stored once and updating a part offers new versions of everything that uses it
  - [x] Variants: one asset with named options (clean or damaged, seasons, team colors) and
        quality tiers per export preset (phone, desktop), all built from the same source
  - [x] Checks for complex assets: scale, material slot names, rigs, animation clips and every
        part present, run before an asset is saved and again in CI
  - [x] Scene assembly: agents place library assets with constraints (on the ground, not
        overlapping, along a path) instead of generating a scene as one mesh

Exit: an agent builds a small 3D sample end to end.

### Milestone 8: Systems and platform services (Done)

- [x] Networking: ENet transport, replication driven by reflection, WebSocket for web
      ([reference](reference/networking.md))
  - [x] Peers: the ENet transport (`net::ENetPeer`) and an offline peer
  - [x] A world's multiplayer: peers announced through the server, relayed packets, authentication
        and raw packets
  - [x] Remote procedure calls on entities, with modes (authority or any peer, call
        local, transfer mode and channel)
- [x] Replication driven by reflection: spawners and synchronizers of component fields (`NetSpawner`
        and `NetSync`)
  - [x] WebSocket for the web: servers and clients natively, clients on the web through the
        browser's WebSocket
  - [x] `wss://` natively
  - [x] Commands that host, join and inspect a game's network, and examples that play a game on
        several sessions at once
- [x] XR through OpenXR
  - [x] The XR server: interfaces, trackers with poses and inputs, the world scale and
        `center_on_hmd`; `XROrigin3D`, `XRCamera3D`, `XRController3D` and `XRAnchor3D` placed by
        their trackers, with their signals as events; a test headset agents move with `xr.set`
  - [x] Stereo rendering: each eye's view and projection through `XRCamera3D` (`render::frustum`),
        drawn by `frame.capture`'s `xr_view`
  - [x] OpenXR through the Khronos loader
    - [x] Sessions, the play space, the default action map, poses, views and haptics, with a
          stand-in runtime for tests; `xr.set`'s `interface` switches sessions to it
    - [x] Swapchains on Vulkan and Direct3D 12, so windowed games draw each eye into the headset
    - [x] Swapchains on OpenGL, on WGL, GLX and EGL contexts
    - [x] The loader on Android, started with the app's Java VM and activity, Vulkan and
          OpenGL ES swapchains, and the manifest entries that start a game in the headset
    - [x] Swapchains on Metal, with the MTLDevice the runtime names
- [x] Localization ([design](design.md#languages))
  - [x] Translation tables as CSV or gettext `.po` files, with plural forms, placeholders and a
        fallback chain (`es-MX`, then `es`, then the source language)
  - [x] Any language as the source: a game can be written in Japanese and translated to English
  - [x] A language setting: the player's OS language by default, changeable in a game's options
        menu while it runs, with per-language fonts and right-to-left layout
  - [x] `l10n.extract`: every player-facing string in scenes and C++ (`tr("...")`) collected
        into the tables, so no text is missed
  - [x] `l10n.translate`: draft translations through `ai::Provider`, using the storyboard's
        glossary and characters so names and tone stay consistent, marked for review
  - [x] `l10n.check`: missing or stale keys, placeholders that don't match, text that overflows
        its UI box in a given font, and glyphs a font lacks; run by the headless test command
        and CI
  - [x] Pseudo-localization: a fake language with longer, accented text that shows untranslated
        or clipped strings before any real translation exists
- [x] Video playback with dav1d (AV1): `Video` in controls, `video:<id>` textures
      on sprites and materials, and the engine's own palette AV1 encoder for tests
  - [x] Sound in videos: WebM and Matroska files, their PCM audio played on a bus with the picture
  - [x] Opus audio in videos, decoded by libopus as fixed point, the same samples everywhere
  - [x] Lossy AV1 for the tools and tests with libaom (`video::encode_lossy`): key frames at an
        interval and predicted frames between
  - [x] A `video.encode` command, so agents turn captured frames into cutscenes
- [x] Accessibility through AccessKit
  - [x] The accessibility tree from controls (roles, names, values, states, actions,
        related controls, open menus), `focus_mode` `accessibility`, `ui.accessibility_support`,
        `ui.accessibility` and `ui.accessibility_action`
  - [x] The platform backend on Windows, macOS and Linux: AccessKit's adapters hand the tree to
        Narrator, VoiceOver and Orca, built by cargo from accesskit-c's pinned crates
  - [x] The web's screen readers: the tree as hidden WAI-ARIA elements over the canvas, kept up
        to date each tick, with the clicks and focus they get run on the controls
  - [x] TalkBack on Android and VoiceOver on iOS: virtual views of an `AccessibilityNodeProvider`
        and `UIAccessibilityElement`s made from the tree, with their gestures run on the controls
- [x] Procedural generation ([design](design.md#procedural-generation))
- [x] Noise for gameplay code (`procedural::Noise`, on Auburn's FastNoiseLite) and procedural
        textures as `.texture.json` files (noise and gradients in one and two dimensions), usable
        wherever a texture path is; `texture.generate` measures, samples and bakes them
  - [x] Textures and meshes made by gameplay code while a game runs
  - [x] Scatter rules agents write: prefabs or meshes placed over terrains, meshes, tile maps and
        areas by noise, density, slope and spacing, seeded so they repeat, as entities or as one
        multi-mesh
  - [x] Tile maps and terrains from noise: terrains painted by noise thresholds, and Terrain3D's
        generator taking a noise file
  - [x] Procedural content from other tools: Godot's noise and gradient resources, glTF instances
        (`EXT_mesh_gpu_instancing`) from Blender's geometry nodes and Houdini, and heightmaps
        from World Machine, Gaea and World Creator (16-bit PNG, RAW and EXR). Substance's
        `.sbsar` is closed, so its exported maps come in as textures
- [x] Platform services, like Unity's Analytics, Ads and In-App Purchasing: one cross-platform C++
      API and command set, with the store or network chosen per export preset
  - [x] Analytics: custom events, sessions and funnels, batched and sent as JSON to an endpoint
        the developer chooses, such as a self-hosted open-source server
  - [x] In-app purchases: products, purchase, restore and receipts, on StoreKit for iOS and
        macOS and Google Play Billing for Android (the `storekit` and `play-billing` packages)
  - [x] Ads: banner, interstitial and rewarded placements behind one interface, banners placed
        as Unity's `BannerPosition`; each ad network is an adapter (see the note below)
  - [x] Consent and privacy: one consent state that gates analytics and ads, with Apple's App
        Tracking Transparency prompt on iOS
  - [x] A test backend for all three, so agents and CI can run purchases, ads and events
        headless with no store account, plus commands to inspect and drive it
        (`services.state`, `services.test`)

Ad network SDKs (AdMob, Unity Ads, AppLovin and others) are proprietary, so, like console ports,
their adapters live outside this repository. StoreKit is an OS framework, and Google Play Billing
is fetched at export time like the rest of the Android SDK, so neither is committed here. The owner
chose this split.

### Milestone 9: Launch (In progress)

- [x] Every Launch row of the [feature table](#features-by-area) done
- [x] Plugins with a stable C ABI: libraries built apart from the engine, in any language that calls
      C, that add components and systems to a game
  - [x] `slash_plugin.h`, a C interface that only grows: an entry function handed `get_proc`,
        components as C structs described by their fields (stored, saved, validated, undone and
        described as the engine's own), systems, entities, world events, any component as JSON
        and input actions. `.plugin.json` files (`$cli schema plugin`) name the entry and the
        library per platform, project.json's `plugins` lists them, and slash-cli, slash-mcp and
        desktop games load them before scenes open (`examples/plugins`)
  - [x] Exports ship each platform's library (the data folder on Windows and Linux, the bundle's
        Frameworks on macOS, `lib/<abi>/` on Android), link static ones into iOS and web games,
        or compile a plugin's `sources` into the game on every platform; CI exports a game with
        the example's plugin for all six
- [ ] The engine and tools released for macOS
  - [x] An install a Mac can use with no checkout: `cmake --install` puts `slash-cli`, `slash-mcp`
        and `slash-game` in `bin/` and the engine's sources, examples, docs and a relocatable
        gameplay SDK in `share/slashengine/`, where the tools find them. Games' C++ builds with
        the compiler on `PATH`, matched by compiler family and library ABI rather than version;
        exports fetch dependencies once per machine. CI packages it as `slashengine-macos.tar.gz`,
        then builds a game's code and exports the game from the unpacked copy
  - [ ] A published release: a version tag, the archive attached and the tools notarized with a
        Developer ID. A `v*` tag drafts the release with every package and notarizes the macOS
        tools when the `APPLE_*` secrets exist; the tag and the secrets remain
- [x] Exports for all six platforms: CI exports and runs a game for macOS, Windows, Linux, the
      web, Android (on an emulator) and iOS (in the Simulator) on every pull request
- [x] Reference docs generated from `engine.describe`: `slash-cli docs` writes every component's
      fields (the structs inside them too), every command's params and the systems as Markdown;
      `--strict` fails on anything without a description, which a test holds the tools to, and CI
      uploads the pages

## After launch

Once the macOS release ships:

1. **Windows and Linux hosts.** The engine and tools run on Windows and Linux, not only export to
   them. Done: CI builds, tests and packages the tools on both, and the tools build and hot
   reload a game's own C++ on Windows too, as a DLL calling the engine the program exports.
2. **After-launch features**, in no fixed order:
   - [x] Large worlds: double-precision transforms and world streaming
     - [x] World streaming: `StreamedScene3D` cells of scene files loaded and unloaded around
           `StreamingSource3D`s, as Unreal's World Partition, and the `streaming.state` command
     - [x] Double-precision transforms: a precision build option (`SLASH_PRECISION=double`,
           the `double` preset), with positions in doubles (`slash::real_t`), Jolt in double
           precision, 3D drawn around a render origin near the camera, gameplay libraries matched
           by precision, and a CI job that builds and tests it
   - [x] Cinematics: timeline tracks for cameras and events
     - [x] Bezier and animation playback tracks, camera cuts, markers, the Godot importer's
           conversion of them and the `animation.seek` command
     - [x] Audio playback tracks, on players and animation trees, and the importer's conversion
           of them
   - [x] Cloth and soft bodies on Jolt: `SoftBody3D` on Jolt's soft bodies,
         with pinned points, attachments, pressure and the `physics.soft_body` command
   - [x] Destruction: fracture and debris on Jolt: `Destructible3D` bodies cut into Voronoi
         pieces with Manifold, broken by impacts past a threshold or `physics.break`, with
         debris lifetimes
   - [x] Mesh blending, as UE5's MeshBlend plugin (the owner, 2026-12-09; Godot and Unity have
         none built in, so it follows the 3D renderer here): `MeshBlend3D` softens the seams where
         any blending meshes cross in the clustered renderer, by per-entity profiles of size,
         sharpness, noise, bias and strength, groups and blend layers, with
         `rendering.mesh_blend`'s search quality, size rule, slope narrowing, world-space noise,
         distance fade, frame dither and debug views, on every device

## Research

These are UE5-class systems with no committed plan to ship. Work on them happens only after the
launch rows and the after-launch features above.

- Virtualized geometry in the style of Nanite (meshlet rendering). Spike: cluster hierarchies
  built with meshoptimizer's cluster LOD builder, crack-free, behind `Model3D.virtualized`, with
  fixed-point cluster selection and culling (frustum planes and backface cones) plus two-pass
  reverse-Z HZB occlusion (conservative floating-point interval bounds via `hzb.hlsl` and
  `cluster_cull.hlsl`) run in compute shaders with indirect draws on Vulkan, Metal and WebGPU.
  Direct3D 12 uses CPU cluster selection and culling with indirect draws. The CPU twin also
  handles direct `SoftwareDevice::draw_cluster_mesh` calls while software
  `scene3d` draws, `frame.capture`, and OpenGL use the CPU cut path, and pages compressed with
  meshoptimizer (`SLCP` v2, paging per-cluster local vertices and indices) streamed within a shared
  global `ClusterStreamPool` driven by zero-atomic GPU feedback (`read_cluster_feedback` and paged
  `update_cluster_mesh_pages`, synchronous for headless captures and optional non-blocking
  `async_reads` interactively) as cuts need them, plus a Forward+ visibility buffer and material
  pass (`R32G32_UINT` with portable indirect draws, analytic barycentric `SampleGrad`, prepass
  normal/roughness/velocity resolve, decals, SSAO, SSR, subsurface, mesh blending, and two-pass
  HZB integration across `SoftwareDevice`, `GpuDevice`, and `WebGpuDevice`; Compatibility,
  OpenGL, transparent/cutout/hashed, custom-shader, terrain, probe, shadow, SDFGI, ray-traced,
  and path-traced draws keep the forward path)
  and a [small-triangle rasterizer](reference/virtualized-geometry.md#small-triangles-in-the-visibility-buffer)
  with fixed-point coverage and 64-bit atomic winners on supporting Metal, Vulkan and Direct3D 12
  devices, plus [light-specific shadow cuts](reference/virtualized-geometry.md#light-specific-shadow-cuts)
  shared per directional clipmap level and per point/spot light across `SoftwareDevice`,
  `GpuDevice` and `WebGpuDevice` with merged light-only streaming feedback.
- Fully dynamic global illumination at Lumen quality, after probe GI ships. Spike: field lighting
  on the CPU (cascades of distance fields that follow the camera, lit cells and
  probes with spherical harmonics history), behind `Environment3D.field_lighting_enabled` on the
  software device ([sdfgi.md](reference/sdfgi.md)), its cascades scrolling and its probes
  occluded by walls, its cells, field, light and probes kept as GPU-ready words with every sum
  and rounding in whole numbers, and run in compute shaders on Vulkan, Metal, Direct3D 12 and
  WebGPU
- GPU-driven rendering, after Unity 7's Graphics Kernel (2026-11-17, queued after the field lighting
  spike): skinning on the GPU (done: skin.hlsl on Vulkan, Metal, WebGPU, and Direct3D 12 via copy
  pass so 3D mesh vertex buffers never carry unordered-access usage; verified on Windows Direct3D
  12 CI; its CPU twin elsewhere),
  3D particle meshes on the GPU (done: particles_mesh_3d.hlsl on Vulkan, Metal, WebGPU, and
  Direct3D 12 via copy pass for boxed draws, with unboxed draws still placed on the CPU; verified on
  Windows Direct3D 12 CI),
  culling in compute with indirect draws (done: multi-pass mesh_cull.hlsl on Vulkan, Metal,
  Direct3D 12 and WebGPU, its CPU twin on the software device and OpenGL), instanced multi-draws
  (done: runs of one mesh and material drawn as instances of one indirect draw, culled per
  instance), shadow culling on the GPU with instanced shadow draws (done: directional cascades, spot
  and omni shadow faces share one draw-record table of model transforms in mesh_cull.hlsl with no
  near plane and no margin, drawn with shadow_instanced.hlsl indirect draws on Vulkan, Metal,
  Direct3D 12 and WebGPU, while custom spatial shaders and clustered meshes keep their direct
  paths), a persistent GPU scene (done: `MaterialId` and `MeshInstanceId` handles keep draws and
  `ModelInstances3D` instances on the GPU between frames with delta span uploads in `GpuDevice` and
  `WebGpuDevice`, split persistent/per-frame cull buffers in `mesh_cull.hlsl`, `scene3d::Renderer`
  entity-keyed handles with `previous` settling and double-precision `render_origin_` rebasing, and
  one draw per `ModelInstances3D` surface), LOD picks in compute (done: `mesh_cull.hlsl` and its
  division-free, FMA-free fixed-point CPU twin `pick_mesh_lod` pick per-instance LODs from
  `kAutoLod`, `lod_distances`, `lod_bias` and `Scene3D::mesh_lod_threshold` while grouping camera
  and shadow runs by mesh and material rather than index range, so camera moves trigger zero
  persistent uploads, every `ModelInstances3D` instance picks its own LOD in one run, and shadow
  maps reuse the camera's LOD even for camera-frustum-culled casters). Ordinary and clustered
  draws share a two-pass reverse-Z occlusion pyramid on Vulkan, Metal, Direct3D 12 and WebGPU.
  A second pass retests hidden geometry against current depth before replaying visible draws.
  Shadow casters keep their own visibility. The software renderer follows the same culling rules.
  One frame graph and transient texture pool on each GPU backend cover the mesh passes,
  prepass, SSAO, SSR, subsurface scattering, mesh blending, all seven compositor callbacks,
  TAA, FSR 2 and 3, and post-processing. Native devices also support external temporal
  upscalers. SoftwareDevice records the corresponding logical passes. Compatible textures
  with disjoint lifetimes share storage. Per-target histories persist across frames, and a
  barrier separates clearing the FSR reconstruction buffer from scattering into it.
  OpenGL indexed instancing is done (`mesh_plain_gl_instanced.hlsl`,
  `mesh_gl_instanced.hlsl`, `shadow_plain_gl_instanced.hlsl`, `shadow_gl_instanced.hlsl`,
  `src/gl_instancing.hpp`, 64-instance 14,336-byte uniform block with compact packing and a single
  trailing tail, `glDrawElementsInstanced` across camera, compositor-split, layer-filtered
  `mesh_pass`, and shadow passes with lazy scalar fallback, verified on live OpenGL 4.1: 6->1,
  8-instance MultiMesh->1, 4 mixed-LOD->2, 67->2 (`[64, 3]`), and 4 `mesh_pass` overrides->1;
  CPU culling/sorting, contiguous runs only, singletons and custom spatial shaders stay scalar)
- Scriptable pipelines on that frame graph, in the style of Unity's SRP: a `.pipeline.json` file an
  agent edits that turns built-in passes on and off, reorders them and adds its own compute and
  fragment passes in the game's HLSL at named points, with C++ callbacks for what JSON can't say; no
  scripting language (done: 19 built-in passes turned off over the environment's including
  shadows, sky, probes, ray tracing, motion blur and scaling, fragment passes in the game's
  HLSL at seven named points reading the screen, depth and the prepass's normals with `post_sky`
  running after the sky in the clustered renderer, `post_upscale` running at display resolution in
  linear HDR after upscaling and before tonemapping, `post_tonemap` running at display resolution
  in LDR after tonemapping, named and sized textures in `rgba16f`/`rgba8`/`rg16f`/`r16f`/`r8`
  with `linear`/`nearest` filtering, multiple outputs `COLOR`..`COLOR3`, double-buffered per-target
  history, the unified per-frame `FrameGraph` with cross-feature transient aliasing and dead-pass
  culling across software, Vulkan, Metal, Direct3D 12 and WebGPU, layer-filtered 3D mesh passes (`"kind": "mesh_pass"`,
  Unity RenderObjects style: `layer_mask`, `queue`, `depth_test`/`depth_write`/camera-distance
  `depth_compare`, `override_cull`, `.standard_material.json`/spatial `.material.json` overrides,
  named/history outputs, pass-0 GPU culling reuse, and interleaved execution with screen effects
  across software, Metal, Vulkan, Direct3D 12 and WebGPU), compute compositor effects (`void compute()`
  with `[numthreads(8, 8, 1)]` one-writer-per-texel storage writes, `PIXEL`/`TARGET_SIZE` built-ins,
  `COLOR`..`COLOR3` outputs, `ShaderVm` `GLCompute` CPU parity, storage-usage isolation in
  `GraphShape::key`, `Rgba16f` staging blit for non-`Rgba16f` / `post_tonemap` targets, WebGPU
  compute-group encoder merging, and clean skip on OpenGL), compatibility and OpenGL fragment
  compositor effects (all seven callback points, deferred sky, named/sized MRT textures, history
  ping-pong, layer-filtered `mesh_passes`, neutral `(0, 0, 1, 1)` normals, feedback-loop-safe
  color-only FBOs with a 2D `GL_DEPTH_COMPONENT32F` depth texture, and compute skip with warning on
  OpenGL), C++ callbacks by name and [relative ordering of built-in passes](reference/scene-format.md#ordering-built-in-render-passes)
  with dependency validation) (owner, 17 Dec 2026).
- Digital humans in the style of MetaHuman. Research note:
  [digital-humans.md](reference/digital-humans.md). Its parts are done (blend shapes, hair and eye
  shading, subsurface scattering and transmittance, face capture and alpha hash), the
  character, face, anatomy and hair tools ([items 13, 14 and 20](#agent-built-worlds-and-smart-npcs))
  went on to build such characters from recipes, and scan-based realistic characters continue under
  [item 32](#agent-built-worlds-and-smart-npcs)

## Agent-built worlds and smart NPCs

Ways for agents to build detailed 3D worlds and many smarter NPCs at a fraction of Unreal's
cost, from the research proposal of 2026-11-07 and the owner's later additions, in order. All
ship in the launch release; items 1 to 28 are done. Each works in 2D worlds as well as 3D ones,
on physics2d and the canvas where 3D uses physics3d and meshes: `WindSource2D` wind for canvas
shaders and 2D particles, the simulation's fields, materials and ragdolls on Box2D, foliage
scattered on tile maps and polygons, 2D lights and reflections, 2D strands and ribbons of hair,
characters and animals, vehicles on wheel joints, fracture of 2D polygons, and 2D effects:

1. [x] Planning NPCs: goal-oriented action planning as F.E.A.R.'s, with `.npc.json` brains of
       facts, goals and actions, `NpcAgent` components planned on the job system, go_to along
       navigation paths, and the `npc.plan` command
2. [x] Goals and brains written by a model from the storyboard, checked by `npc.plan`
3. [x] Lighting checks for agents: `lighting.check` measures a frame's exposure and what each
       light lights, and names the problems
4. [x] ReSTIR direct lighting for scenes of many lights (research: the software device; see
       [restir.md](reference/restir.md))
5. [x] Generated meshes for detailed scenery: the `fal-trellis` library generator makes textured
       `.glb` models from a concept image through Microsoft's TRELLIS (MIT), as fal.ai runs it
6. [x] Gaussian splats for detailed scenery (research: the software device; see
       [gaussian-splats.md](reference/gaussian-splats.md))
7. [x] Wind: `WindSource3D` directional and point sources with gusts and turbulence, as Unreal's
       WindDirectionalSource, and `Zone3D` wind fields, sampled by one world wind field
       that vegetation shaders (`WIND` built-ins), soft bodies, cloth and particles all read,
       and `WindSource2D` for canvas shaders and 2D particles (`slash/world/wind.hpp`,
       `wind.sample`, `examples/wind`)
8. [x] Style memory: the storyboard marks and remembers the look of what agents and people make
       or import, so weeks of autonomous work keep one look. `style.mark` keeps a 3D or 2D
       scene, the open world, an image, a model or a material as a `style/<name>` reference
       with what made it (files, material params, light, environment and post settings,
       camera) and a fingerprint measured from its frame: palette and its proportions, value
       range and contrast, saturation, warmth, edge density and line weight, flatness and
       texel density (`slash/storyboard/fingerprint.hpp`). `style.check` captures what each
       governs the way it was captured and reports drift as numbers and the settings that
       changed, and, with a vision model, in words; `storyboard.brief` hands a task the
       references it touches, the asset generators are prompted with them, `test.run` fails
       work that drifts past a reference's tolerances, and a journal of fingerprints shows
       slow drift that no single change shows (`examples/style-memory`). Each world tool
       after this one marks and checks its output with them
9. [x] One simulation, as Unreal's Chaos Physics: everything every tool builds (foliage,
       hair and fur, cloth, characters' ragdolls, creatures, vehicles, destruction pieces,
       particles) simulates in physics3d's one space and step on Jolt, with one set of layers,
       queries and events. Shared `.physics_material.json` materials (friction, bounce,
       density, strength and the surface's sounds, effects and damage profile); physics assets
       of capsules per bone that ragdolls, cloth and hair all collide with; individual ragdolls
       for every character and creature (`.ragdoll.json` profiles: each bone's shape, mass,
       joint limits, stiffness and damping, muscle strength for active ragdolls that blend
       with animation as Unreal's Physical Animation component, per-bone hit reactions,
       balance and getting back up, made by the character and fauna tools and tunable per
       instance with `ragdoll.tune`); Chaos Fields as
       `PhysicsField3D` components (radial and directional force and velocity, falloffs by
       sphere, box and plane, noise, strain that breaks, anchors, kill and sleep volumes)
       acting on every kind of body at once, with `WindSource3D` one of them; skinned cloth
       on characters with painted max distances and backstops, as Chaos Cloth; substepped
       fixed-rate steps that stay deterministic; Chaos Cache's recorded simulations played back
       in cinematics; and a visual debugger's record of contacts, constraints and fields per
       step that `physics.debug` returns for agents. Each tool after this one builds on it.
       Done: shared `.physics_material.json` materials (friction, rough, bounce, absorbent,
       density, strength, surface) on 3D and 2D bodies, `PhysicsField3D` and
       `PhysicsField2D` fields on rigid bodies, bones, soft bodies and CPU particles, and
       `substeps` (`examples/physics-fields`); individual ragdolls in 3D and 2D, with
       `.ragdoll.json` profiles, muscles that drive bodies toward the animation, balance, hit
       reactions, knockdowns and getting back up, `ragdoll.generate`, `ragdoll.hit` and
       `ragdoll.tune` (`examples/ragdoll-profiles`); `physics.debug`'s per-step record of
       contacts, joints, fields and sleeping bodies, and `physics.cache` recordings played back
       as animations, in 3D and 2D (`examples/physics-debugger`); character cloth as Chaos
       Cloth, `Cloth3D` on a model's skin with max distance maps, backstops and long range
       attachments on Jolt and `Cloth2D` sheets on cut-outs (`examples/character-cloth`)
10. [x] Foliage: painted and scattered plants and ground cover as Unreal's Foliage tool, with
       `foliage.paint` and `foliage.erase` brushes over terrains and meshes and instances kept
       per cell: distinct kinds of grass, flowers, shrubs, bushes, trees, moss, rocks and
       pebbles (`.foliage.json` types made from recipes or library models, varied by seed),
       grass drawn in instanced batches with distance culling and fades, impostors for far
       trees, bending in the wind, and characters' interactions: plants that part, bend and
       spring back as they pass, trees and rocks that block and can be climbed or harvested.
       Done in 3D and 2D: `.foliage.json` types, `Foliage3D` and `Foliage2D` groups painted by
       `foliage.paint` (seeded, spaced, by slope and height) and tended by `foliage.erase`,
       `foliage.get` and `foliage.harvest`; wind bending with sway, characters and bodies
       parting plants that spring back, cull distances with alpha-hash fades and impostors,
       and instances that block on Jolt and Box2D and that `physics.raycast` names
       (`examples/foliage`)
11. [x] Light tools: `light_temperature` and physical light units, projector textures
       (`light_projector`), IES profiles and light functions as Unreal's, `light.tune`, which
       adjusts lights toward exposure and contribution targets from `lighting.check`, and
       screen-space reflections in 2D worlds: `Reflection2D` water, mirrors and polished floors that
       reflect the canvas above their line with ripples, fade and tint, beside 3D's clustered
       renderer SSR and ray-traced reflections, which are done. Temperature, physical light units,
       2D light temperature, `light.tune` over 3D and 2D, projectors, IES profiles and scrolling
       light functions (3D projectors, 2D light textures) (`examples/light-tools`) and
       `Reflection2D` (`examples/reflections-2d`) are done
12. [x] NPCs with stories of their own: questlines (`.quest.json` stages and objectives over
        facts, with rewards and journal text), movement scripts (patrols, daily schedules and
        routes per NPC), conversation scripts (`.dialogue.json` branching dialogue with
        conditions and effects on facts, translated through l10n) and behavior per NPC (brains
        that extend a shared one with their own goals, traits and priorities), with `quest.*` and
        `dialogue.*` commands and checks that every quest can be finished and every line reached.
        Done in 2D and 3D: `QuestLog`s moved by the `quests` system, `Conversation`s with
        `self.<name>` NPC facts, the npc clock's `hour` and `day` facts, `routes` and
        `follow_route`, `story.<name>` facts NPCs share with the player, brains with `extends`
        and `traits`, `quest.start`, `quest.set`, `quest.state`, `quest.check` (run by
        `test.run`), `dialogue.start`, `dialogue.choose` and `dialogue.state`
        (`examples/npc-stories`)
13. [x] Hair and fur: `Hair3D` groomed strands (`.groom.json` guides grown over a
        model's surface with length, density, clumping, curl and color maps) drawn as cards,
        strands or fur shells with the existing hair shading, and simulated as Unreal's
        Groom and Chaos hair: guide strands stepped with constraints, colliding with the
        body's capsules, blown by the wind and following the skeleton, for characters and
        animals. Done in 3D and 2D: `.groom.json` grooms, `Hair3D` grown over a model's
        section and carried by its skin, `Hair2D` grown along a root line, guides stepped by 3D
        and 2D physics with position-based dynamics (shape pull from root to tip, bending,
        follow-the-leader lengths, wind, fields and the body's spheres, capsules and boxes),
        drawn as strands, cards, fur shells and 2D ribbons, and `hair.get`
        (`examples/hair-and-fur`)
14. [x] Characters: a character tool that makes the player and NPCs as `.character.json` recipes
        (body proportions, face, hair, clothing and props, materials) built into rigged models, each
        distinct from the others in silhouette and color, following the storyboard's character
        design rules, which `character.check` enforces. Done in 3D and 2D: recipes that `extends`
        others, built into a skinned model with the standard humanoid bone names (so animations
        retarget onto it), clothing over the body with a cloth garment for `Cloth3D`, a groom's
        scalp for `Hair3D` and props at attachment points, or into a `Character2D` cut-out of
        `Polygon2D` bones; `character_rules` storyboard entries, `character.generate` (candidates
        kept by how unlike the cast they look), `character.check` (run by `test.run`) and
        `character.place` (`examples/character-design`)
15. [x] Fauna: a fauna tool for distinct animals (birds, fish, insects, grazers, predators,
        pets) as `.creature.json` recipes of body plans built into rigged, animated models with
        their own looks per species, NPC brains for flocking, grazing, fleeing, hunting and
        following, placed in habitats by the foliage tool's brushes, and characters'
        interactions: animals that notice, flee, attack, can be fed, ridden or tamed. Done in
        3D and 2D: recipes of four body plans that `extends` others, built into skinned models
        with idle, walk, run, eat, attack, fly and swim animations or `Creature2D` cut-outs,
        the `fauna` system (herds, flocks and schools, fleeing, hunting, attacking, taming,
        following and riding, with `NpcAgent` facts), `creature.place`, `creature.populate`,
        `creature.interact` and `creature.state` (`examples/fauna`)
16. [x] Vehicles: a vehicle tool that designs cars, bikes, trucks, tracked vehicles, boats and
        aircraft as `.vehicle.json` recipes (a body built from model recipes, seats and doors,
        wheels, tracks, hulls or wings) built into a rigged model with its collision, each with
        its own physics to tune as Unreal's Chaos Vehicles: mass and center of mass, engine
        torque curve, gears, differential, steering, brakes, suspension, tire friction,
        buoyancy and lift, which `vehicle.tune` changes while a game runs and `vehicle.check`
        holds to the design; characters get in, drive and get out through seats, and vehicles
        push, knock down and hurt characters and creatures by their contact impulses, in 3D
        (`vehicles_3d` on `WheeledBody3D`) and 2D (`vehicles_2d`, sprung wheels on Box2D
        joints) (`examples/vehicles`)
17. [x] Damage and destruction design: a tool that authors how each model and piece of the
        environment takes damage, past today's Voronoi fracture: `.damage.json` profiles by
        material (wood splinters, glass shatters, metal dents, stone crumbles, cloth tears)
        with health, damage states that swap meshes and materials, dents and holes cut into
        meshes, hand-placed or patterned fracture (radial, slices, clusters, levels of pieces
        as Chaos Destruction's geometry collections), anchored and connected pieces that fall
        when what holds them breaks, terrain craters and deformation, and the debris, dust,
        decals and sounds each break leaves. Damage simulates in real time, not only as
        authored: each hit fractures what it hits where and as hard as it hit (pieces fine
        near the impact and coarse away from it, cut while the game runs on the job pool
        within a time budget), pieces break again when hit, stress spreads through the
        connection graph so a weakened wall or bridge gives way under its own load, metal
        dents and bends by the impulse, cloth tears where it is pulled too far, and terrain
        and walls are carved where explosions reach, all deterministic so replays repeat;
        authored patterns are optional. `damage.apply` and `damage.check` drive and check it,
        for characters, creatures and vehicles alike
    - [x] Profiles, patterns, levels and connected pieces: `.damage.json` profiles by material
          (eleven materials' defaults, resistances by kind, damage states that tint and swap
          materials and meshes, `extends`), the voronoi, impact, radial, splinters, slices and
          clusters patterns, pieces fine near the hit that break again by level, linked pieces
          standing on anchors until `settle_stress` (the connection graph's load) breaks their
          links, in 3D (`Destructible3D`) and 2D (`Destructible2D`, cut with Clipper2 and drawn
          as `Polygon2D`s), with `damage.apply`, `damage.state`, `damage.check` and 2D
          `physics.break` (`examples/destruction-profiles`)
    - [x] Dents, holes and carving: profiles' `deform` settings; meshes dented, holed and
          carved by damage that doesn't break them (kept as `dents` and `carves`, carried into
          the pieces' cuts, carved bodies colliding as what is left), `Terrain3D` craters, 2D
          outlines carved, holed and dented with Clipper2 (parts cut off falling as debris),
          tile map cells blasted away, and `Cloth2D` and `SoftBody3D` torn by cuts, shots,
          blasts and stretching (`tear_stretch`, `torn`) (`examples/damage-deform`)
    - [x] Break effects and every body: profiles' `effects` (debris, dust, decals and sounds
          each hit and break leaves, as `DamageEffect` entities in 3D and 2D), characters,
          creatures, NPCs and ragdolls struck and killed and vehicles wrecked, NPC brains'
          `health` and `dead` facts, creatures running from or turning on whoever hurt them
          (`damage.apply`'s `by`), a break budget of pieces a tick (`break_budget`, counted so
          replays repeat) with 3D cells cut on the job pool, and `Cloth3D` tearing
          (`examples/break-effects`)
18. [x] VFX design: a tool that builds special effects as `.vfx.json` recipes, as Unreal's
        Niagara systems: emitters of CPU and GPU particles, ribbons, trails, mesh particles,
        flipbooks, decals, lights, distortion, screen flashes, camera shakes and sounds,
        timed and layered on one timeline with parameters (size, color, intensity) a game sets,
        spawned at a place or attached to bones and sockets, with level-of-detail and budget
        checks; `vfx.play`, `vfx.preview` (frames and numbers an agent reads) and `vfx.check`
        drive and check them, and the damage, foliage, character, fauna and vehicle tools play
        their effects through it; and an advanced real-time particle simulation under it, after
        Niagara's simulation stages: particles that collide with the scene's depth and its
        distance fields, attract, repel and flock by their neighbors (found by sorting along a
        space-filling curve, as the fluids are), follow curl noise, vector fields and the wind
        and physics fields of the one simulation, spawn and kill one another by events
        (collision, death, location), carry custom attributes a graph sets, light and cast
        shadows and sort and blend correctly, ported to every device's compute with a CPU twin
        that 2D worlds share
    - [x] Recipes, timeline and commands: `.vfx.json` files of layers (any components: CPU and
          GPU particles with their trails, mesh particles and flipbooks, decals, lights, sounds,
          screen flashes, `CameraShake`s) on one timeline with curves and expressions over
          parameters, played by `VisualEffect3D` and `VisualEffect2D` at a place, under an entity
          or on a bone, with levels of detail and budgets; `vfx.play`, `vfx.state`, `vfx.check`
          and `vfx.preview`; damage profiles' `vfx` (`examples/vfx-effects`)
    - [x] Particle simulation stages on the CPU, in 3D and 2D: `ParticleSimulation3D` and
          `ParticleSimulation2D` over CPU particles, with neighbors found along a Morton curve
          (flocking), curl noise, attractors, drag and speed limits, collision with particle
          colliders, the camera's depth and 2D occluders, attributes as Expressions, and
          collision, death and location events that spawn into other emitters and emit world
          events (`examples/particle-simulation`)
    - [x] The stages on every device's compute for GPU particles: a `ParticleSimulation3D`
          beside a `GpuEmitter3D` flocks, swirls, drags and limits its particles after each
          step, with keys sorted by the bitonic sort the draw passes use and neighbors found by
          binary search, and `run_particle_stages_3d` the CPU twin the software and OpenGL
          devices run; particles were already lit, shadowed and sorted by view depth
          (`examples/particle-simulation`)
    - [x] Distortion, and the foliage, character, fauna and vehicle tools' effects:
          `ScreenDistortion3D` and `ScreenDistortion2D` (heat, shockwaves, ripples and lenses,
          drawn through a grid of moved texture coordinates so every device matches), and the
          creature, vehicle, character and foliage recipes' `vfx` playing effects on their
          events, vehicles' `running` effects and `foliage_parted` (`examples/vfx-tool-effects`)
19. [x] Fluids and smoke: a real-time simulator with no grids (after Niagara's
        fluids and Unreal's water tools, built on particles instead of Niagara Fluids' grids):
        liquids as position-based fluid particles (density, incompressibility, viscosity,
        surface tension, vorticity) that pour, splash, fill containers and push and float the
        bodies of the one simulation; smoke, steam and fire as gas particles carrying
        temperature, density and fuel, with buoyancy, vortex particles for swirls, burning and
        cooling; neighbors found by sorting particles along a space-filling curve, not a grid;
        liquids drawn as screen-space surfaces (splatted depth, smoothed, refracted, with foam
        and spray) and smoke as lit, self-shadowed splats; oceans, lakes and rivers as summed
        Gerstner waves with shorelines, foam where waves fold (the surface's Jacobian), wakes
        and buoyancy, coupled to the particles near them; emitters, sinks and colliders from
        every tool's bodies, wind and physics fields; the same in 2D worlds (side-on liquids,
        smoke and water surfaces); `.fluid.json` recipes, `fluid.place`, `fluid.state`,
        `fluid.preview` and `fluid.check` (volume kept, particle and step budgets), and the VFX
        tool's effects can emit fluids
    - [x] The solver in 3D and 2D: `.fluid.json` recipes (liquids and gases, `extends`,
          budgets), `Fluid3D`/`Fluid2D` with emitters and sinks, position-based liquids, gases
          that rise, burn, cool and swirl, neighbors along a Morton curve, collision with and
          pushes on 3D and 2D bodies, wind on gases, the same bits on any number of threads;
          `fluid.place`, `fluid.pour`, `fluid.state` and `fluid.check`; particles drawn as
          discs (`examples/fluids`)
    - [x] Screen-space liquid surfaces (splatted depth, smoothed with edges kept, meshed on the
          CPU so every device draws them, clearer where shallow, foam and spray) and 2D surfaces
          by marching squares; lit, self-shadowed smoke splats; `fluid.preview`. Refraction
          (bending what is behind the water) needs the frame behind it and is left for later
    - [x] Oceans, lakes and rivers as Gerstner waves with shorelines, foam, wakes and
          buoyancy, coupled to the particles: `.water.json` recipes (waves, or waves raised by
          a wind), `Water3D`/`Water2D`, depth measured under lakes and rivers, rings from
          bodies and liquid falling in, rigid bodies floated and carried in 3D and 2D;
          `water.place` and `water.sample` (`examples/water`)
    - [x] VFX effects emitting fluids, physics fields and the other tools' bodies as emitters,
          sinks and colliders: effect layers that pour and linger while their fluid lasts,
          every field type on fluid particles, emitters on any body throwing particles with
          their motion, and soft bodies, `Cloth3D`s and `Cloth2D`s as colliders pushed back by
          the fluid
20. [x] Character anatomy and faces: the character tool's skeleton made whole and a face tool, after
        MetaHuman Creator and Chaos Flesh: the full humanoid profile (fingers, eyes and jaw) with
        twist bones, so hands grip and faces open; an anatomical layer of bones (skull, ribs,
        pelvis, limbs) and muscles sized from the body's measures, the bones colliding as ragdoll
        and hit bodies and the muscles bulging and sliding under the skin as joints bend; and a face
        tool that designs and carves faces as `.face.json` recipes: a sculpted head of regions
        (brow, eyes, nose, cheeks, mouth, jaw, ears) moved, scaled and carved by named controls,
        blends between face presets, skin detail (pores, wrinkles and makeup as maps) and skin marks
        placed on the face's landmarks (scars, freckles, moles, rashes, burns, bruises, wounds,
        tattoos and face paint), drawn in 3D and on 2D faces alike, teeth, tongue and eyes, and the
        52 ARKit expression shapes made from the sculpt so face capture drives any face; styles from
        realistic to stylized (toon, painterly, low poly) taken from the storyboard's style entries
        and design drafts, so every face fits the game's look; distinct faces kept apart by
        `face.check` against the cast and the storyboard's rules, `face.generate` drafting faces
        from a brief, and side-on 2D faces and portraits for 2D worlds
        - [x] The full rig: all of the humanoid profile with twist bones, turned as the profile's,
              smooth skin weights, hands and eyeballs, teeth and tongue, hand and jaw poses,
              `BoneLookAt3D` and `BoneCopy3D`, and a 2D jaw, eye and fingers posed by `Character2D`
        - [x] The anatomical layer: bones and muscles: 20 kinds of bone and 28 of muscle sized
              by the body's `muscle` and `fat`, XPBD flesh after Chaos Flesh that bulges and
              jiggles under the skin in 3D and 2D, `::skeleton` and `::muscles` model forms,
              `Flesh3D`, `Flesh2D` and `flesh.get`
        - [x] The anatomy's bones as the ragdoll's and hit reactions' bodies (`ragdoll.generate`
              fitting them, not the skin's capsules, in 3D and on 2D cut-outs, its `fit`)
        - [x] The face tool
              - [x] `.face.json` recipes: 46 sculpt controls, carves at 27 landmarks, blends of
                    presets, `extends` and a recipe's `from`, brows, asymmetry and styles; the
                    sculpted head with lids over the eyes and the lips' seam, drawn by 3D
                    characters and as 2D cut-outs' profiles
              - [x] ARKit's 52 expression shapes made from the sculpt: blend shapes on 3D
                    characters (lids, jaw, lower teeth and tongue included) and a
                    `Character2D`'s `expressions` on its profile
              - [x] Skin detail maps and skin marks (scars, freckles, moles, rashes, burns,
                    bruises, wounds, tattoos and face paint)
              - [x] `face.generate`, `face.check`, portraits and the storyboard's face rules
21. [x] Procedural worlds with every tool: the procedural generation tool (noise, gradients,
        scatter rules, `tilemap.generate`, `terrain.generate`) extended to drive everything this
        list adds, as Unreal's PCG graphs do, in 2D and 3D worlds: scatter layers that paint
        foliage types and grooms, populate fauna by habitat, place generated characters with
        their routes, schedules, quests and dialogue, park and route vehicles, set wind and
        physics fields, light places with the light tools and VFX, and place destructible props,
        fluids and smoke; `.pcg.json` graphs of those steps over noise, slope, height,
        distance and storyboard places, seeded so a world repeats, with `pcg.run`,
        `pcg.preview` and `pcg.check` (budgets, density, reachability by navigation)
22. [x] Animations agents fine-tune (2026-11-17): character, creature and vegetation
        animations an agent changes to its own liking, in 2D and 3D, and from `.pcg.json`
        graphs. Creatures done: a recipe's `motion` block (each animation's length, speed, loop,
        amplitude, bones' scale, shift and held angles, added waves, new animations `from` a
        built-in one), a `Creature3D`'s or `Creature2D`'s own `motion` over it,
        `animation.preview` (bones' turns and the gait as numbers, and a filmstrip) and
        `animation.tune` (feet planted by cadence or swing, bones' swings, written to the
        creature or its recipe). Foliage done: a type's sway (phases and rates spread over
        instances, gusts rolling downwind, flutter, a rock in still air) and `foliage.sway`,
        which measures it and tunes the type. Characters and any rigged model: `.anim.json`
        layers over a model's animation (speed, weights, bones' scale, shift and held angles,
        added waves), `animation.edit`, and `animation.preview` and `animation.tune` given a
        library; `.pcg.json` graphs reach all of them through their `command` nodes
23. [x] Textures agents author (2026-11-22), after Substance Designer and Painter, Houdini's COPs
        and Blender's shader nodes, in 2D and 3D, GPU first with a CPU twin held to every
        device ([design](design.md#procedural-generation)):
        - [x] Texture graphs: `.texture.json` files of `"type": "graph"`, nodes over parameters
              (generators, filters, height and normals, blends, PBR outputs), baked in compute
              on every device (the CPU twin on Direct3D 12 and OpenGL), with `texture.generate`
        - [x] `texture.inspect`, `texture.edit` and `texture.check` for graphs
        - [x] Live graphs: a graph compiled to a spatial or canvas shader, its parameters
              uniforms that animations and gameplay code drive
        - [x] Mesh map bakes: `model.bake_maps` (ambient occlusion, curvature, thickness, world
              normal and position, part and material IDs, sky exposure, high to low height and
              normal) on ray queries
        - [x] Layer stacks: `.paint.json` layers, masks over mesh maps and part names, strokes
              and decals as data, smart materials, and `paint.edit`, `paint.bake` and
              `paint.preview`, on models and sprites
        - [x] Weathering (`weather` layers: rain, rust, dust and moss by one `age`), `facing`,
              `streaks`, named `point` and `group` mask terms, text and logo stamps, stack
              seeds and seeded `variants`
        - [x] Wear from damage: a stack's `damage` block bakes a look per damage state into the
              profile, so `Destructible3D` and `Destructible2D` bodies wear as they are hit
        - [x] Drafts from a prompt: `paint.draft` has a model write or revise a stack, checked
              as `paint.edit` checks one and sent back with its problems
        - [x] Blender shader node import: `texture.from_blender` turns a material's node tree,
              written by the artist's own Blender, into a texture graph
24. [x] Watching agents work (2026-11-22): the person sees what any agent is doing, at any time,
        whichever vendor's agent it is:
        - [x] A work journal every session writes (`.slash/work/`), sessions that serve themselves
              on loopback, `slash-cli watch --text`, `work digest` and `work.feed`
        - [x] `slash-cli watch`: the agent's world in a window as it edits, touched entities
              outlined
        - [x] A watch page in the browser: frames, diffs, the plan and test results
        - [x] Checkpoints, a timeline, compare, `work restore` and the timeline as a video
        - [x] Steering: `work pause` and `work note`, and the agent's own `work.plan`
        - [x] Remote viewing through agents: `work.view`, `work.timeline`, `work.report` and
              `slash-mcp --watch`, so a person checks in from a phone by asking any agent
25. [x] Publishing to stores (2026-11-22): exports go to Steam, the Epic Games Store, GOG and
        itch.io with one command:
        - [x] `slash-cli publish` and the `publish` command: itch.io through butler (MIT, run as
              a program of its own), channels per preset, the API key from the environment
        - [x] Steam: SteamPipe app build scripts from the presets, depots per preset and a
              branch to set live, uploaded through steamcmd signed in from the environment
        - [x] Steam's services: a built-in `steamworks` SDK package (the developer's own copy of
              the SDK) backing achievements, leaderboards and the overlay, with cloud saves
              through Steam Auto-Cloud on the game's user folder
        - [x] The Epic Games Store: uploads through BuildPatchTool, a build version per platform
              and a label to set builds live, and a built-in `eos` SDK package (the developer's
              own copy of the EOS SDK) backing sign-in, achievements and leaderboards
        - [x] GOG: builds made and uploaded through GOG's Pipeline Builder (a project per
              build, to a private branch), and a built-in `galaxy` SDK package (the developer's
              own copy of the GOG Galaxy SDK) backing sign-in, achievements and leaderboards
26. [x] Vendor frame generation, latency and denoiser hooks (2026-11-22): interfaces a game's SDK
        package fills, as the temporal upscaler hook does, with no vendor code in the repository:
        - [x] Frame generation from a vendor's SDK (DLSS Frame Generation and Multi Frame
              Generation, XeSS Frame Generation, FSR's) at the point frames are shown, in place of
              the engine's own
        - [x] Latency markers for NVIDIA Reflex, AMD Anti-Lag 2 and Intel XeLL
        - [x] A denoiser hook with the ray-traced passes' inputs, for DLSS Ray Reconstruction
27. [x] Launch gaps (2026-11-22), from audits against Unreal Engine 5, last in the
        queue:
        - [x] Exports ship the engine's third-party notices (`licenses/slashengine/`)
        - [x] Save data for game code
        - [x] WebRTC peers: `WebRtcPeerConnection`, data channels and `WebRtcMultiplayerPeer`,
          natively over ICE, DTLS and SCTP and on the web through the browser
        - [x] Gamepad rumble, gyro and controller button glyphs
        - [x] HTTP requests from game code
        - [x] 2D skeletons: `Skeleton2D`, `Bone2D` and skinned `Polygon2D`; `skeleton.bind` rests
          the bones and weights the points, and `skeleton.get` lists a `Skeleton2D`'s bones
        - [x] Dedicated server exports: a preset's `dedicated_server` and `--server`; servers tick in
          real time with no window, GPU or sound, and ship without textures
        - [x] Sample games, checked by `sample_<folder>` tests: `samples/paddle-rally` and
          `samples/firefly-garden`
        - [x] Motion blur and lens effects (film grain, chromatic aberration, lens flares):
          `CameraLens`'s chromatic aberration, lens flares from glow, vignette, film grain and motion
          blur by the prepass's motion vectors
        - [x] Sky atmosphere and volumetric clouds: `SkyAtmosphere`, a planet's air marched for
          each pixel, and `VolumetricClouds`, a layer of noise clouds the wind moves, on every device
        - [x] AI perception: sight and hearing senses for NPCs, as Unreal's AI Perception
        - [x] Client-side prediction and lag compensation for multiplayer
        - [x] Shader pipeline warm-up, as Unreal's PSO caches: `rendering.warm_up` and
          `slash-cli run --record-warmup`
        - [x] Subtitles and captions: `Subtitles` and `SubtitleDisplay`, from `.subtitles.json`,
          `.srt` and `.vtt` files; `subtitles.check` and `subtitles.get`
        - [x] Spline meshes, as Unreal's `SplineMeshComponent`: `SplineMesh3D` and
          `spline_mesh.get`
        - [x] Virtual shadow maps: `directional_shadow_mode` `"virtual"`, a paged clipmap
        - [x] Motion matching, as Unreal's: `MotionMatcher3D` and `motion_matching.get`
        - [x] Sound graphs, as Unreal's MetaSounds: a `.audio.json` file's `graph`
        - [x] A gameplay ability system, as Unreal's: `AbilitySystem`, `.abilities.json` and
          `ability.activate`, `ability.apply` and `ability.get`
        - [x] Crowds of many agents, as Unreal's Mass: `Crowd3D` and `crowd.get`
        - [x] Online lobbies and voice chat through an SDK package (Epic Online Services first):
          `slash/services/online.hpp`, `online.state` and `online.test`, and the `eos` package's
          lobbies and voice rooms
        - [x] USD and Alembic import: `.usd`, `.usda`, `.usdc`, `.usdz` and `.abc` models,
              converted through the artist's own Blender as `.blend` files are
        - [x] Runtime virtual textures: `VirtualTexture3D` caches the ground of an area in a quad
              tree of tiles, baked from the terrain's layers and the decals under it, which
              terrains draw from in place of blending their layers
        - [x] Audio occlusion, as Unreal's: `SoundPlayer3D`'s `occlusion_enabled` and the rest
        - [x] Hierarchical LODs for far geometry: `VisibilityRange3D` draws meshes within a range
              of distances, and `hlod.build` merges a group's models into one coarse stand-in
              that takes their place further away
        - [x] Crash reports with automatic analysis: games catch crashes, write a report
              (stack, log tail, build and platform), and `crash.analyze` groups reports and
              names the likely cause in the game's code
        - [x] Sprite sheets: `sprite.sheet` generates an animation's frames of one character with
              the asset library's generators (each frame from the last and a reference, held to
              the same palette and outline), or slices a sheet, packs them into an atlas and writes
              the `.frames.json`, with `sprite.check` measuring frame-to-frame consistency
        - [x] Aseprite import: `.aseprite` and `.ase` files' layers, frames, tags (as animations
              with their directions) and slices read as textures and `.frames.json` files, and
              reloaded when the file changes
28. [x] Grains (2026-11-22): sand, mud, snow, rubble and flesh that stretches and tears, as
        glued grains on an XPBD solver, in 2D and 3D, GPU first with a CPU twin (after the feature
        list of Carnage Grains for Blender; none of its files):
        - [x] `.grains.json` recipes: grains filling a model's volume (size, packing), glue that
              breaks past a stretch, plasticity, clumping, friction and attachments to bones and
              bodies that break past a distance; physics bodies, particle SDFs and fields act on
              them, and torn glue raises events
        - [x] Activation by a sphere, a box mask (`GrainsActivator3D`, `GrainsActivator2D`),
              `damage.apply` or infection spreading grain to grain, so a hit turns part of a wall
              to rubble or a creature to torn flesh
        - [x] Upres and meshing: finer grains for drawing, the surface meshed with the source
              model's UVs and glued links as strands
        - [x] `grains.place`, `grains.state`, `grains.check` and `grains.preview`, with PCG and
              VFX hooks
29. [x] The editor (2026-12-07): a window where people select, edit and tune everything in real
        time, by hand, with text and image prompts or in code, after the workflow of prompt-driven
        world editors (an original design). It is built from the engine's own UI, as Godot's
        editor is; every edit it makes is a command through the game's session, so the tools stay
        one cohesive set that agents reach too. Everything else is Headless Mode, unchanged
        ([editor](reference/editor.md)):
        - [x] The shell: `slash-cli edit` with the game in a viewport, the scene's entities, an
              inspector for every field of every component, a console and a command bar that runs
              any command, Play, Stop, Step, Undo, Redo and Save, and `editor.state`,
              `editor.select`, `editor.play` and `editor.stop`
        - [x] The viewport's tools: picking, outlines, handles to move, turn and scale in 2D and
              3D, an editor camera that pans, zooms and orbits, and `editor.tool`,
              `editor.pick` and `editor.camera`
        - [x] Prompts: a panel that sends text and images to a model from `providers.json`, which
              edits the world through the engine's commands, one undo step a prompt, with the
              selection as context and the asset generators for models, textures and sounds
        - [x] Code: a panel for the game's C++ with `build.check`'s errors in the gutter and hot
              reload as it is saved, and code written from a prompt
        - [x] Every tool in reach: a palette of every command with a form made from its params'
              schema, and the asset library to search and place in the viewport, with
              `editor.place`
        - [x] Co-editing: agents connected to the editor's session edit with the person; the
              editor opens any time from Headless Mode on a running agent's session
              (`slash-cli edit --attach`, `editor.open`), mirroring its world as the agent's
              edits land and sending it the person's; a Scenes tab checks any project scene
30. [x] Project history: the engine's own field-level version control for a project, local or
        shared ([design](project-history.md), [reference](reference/history.md)):
        - [x] The store and recording (local): entries, changes, outside edits, `history.log`,
              `history.show`, `history.status`, `history.label`, and the `start` snapshot
        - [x] Revert and the merge module
        - [x] Snapshots and restore; checkpoints moved onto the store; `slash-cli history`
        - [x] The editor's History tab
        - [x] Shared history through files: applying teammates' entries, conflicts and `resolve`
        - [x] The history server, `history::Remote` and `history.sync`
31. [x] Character sheet and prop generators: a brief becomes a character or a prop saved as files
        that work in 3D and 2D ([design](character-and-prop-generators.md),
        [reference](reference/commands.md#charactersheet)):
        - [x] Character sheet: `character.sheet` and `character.generate`'s `brief`
        - [x] Motion and export: idle and walk cycles, sprite sheets, `model.export`, prefabs
        - [x] Prop recipes: `prop.generate`, 16 kinds, `parts` and `save_kind`
        - [x] Props in 2D: sprites and prefabs drawn from the 3D form, `prop.sheet`
        - [x] AI refinement: `ai.look`, `ai.paint`, `ai.images` and `ai.model`
32. [ ] Realistic characters: faces, then bodies, at MetaHuman's level from free scan-based models
        and a studio's own scans ([design](realistic-face.md),
        [reference](reference/realistic-faces.md)):
        - [ ] Milestone 1: a close-up face:
                - [x] Face data: `data.install`, FBX blend shapes, sparse morph targets, the stand-in head
                - [x] The joined base head: solvers, closest points, cut and bridge, cache
                - [x] The standard head and its layers: identity, regions, drags, sculpt, `face.inspect`
                - [x] Standard heads on characters and in exports
                - [x] Scan fitting: `face.fit`
                - [x] Learning and review: `face.learn`, `face.review`
                - [ ] Skin: two lobes, Burley scattering, cavity and pore detail in both renderers
                - [ ] Painted skin: melanin and haemoglobin, pores and lines at scale, age, marks
                - [ ] Eyes and mouth: refraction, the cornea's glass, painted irises, enamel and wet mouth
                - [ ] Brows, lashes and two-lobe hair gloss
                - [ ] The proof: `face.compare`, the example and the proof script
        - [ ] Milestone 2: the face in motion
        - [ ] Milestone 3: strand hair
        - [ ] Milestone 4: the body
        - [ ] Milestone 5: sewn cloth

Console ports are not on this roadmap and never will be in this repository.
PlayStation, Xbox and Switch support comes from licensed porting partners as private backends.

## Features by area

The design's feature table, with each row's milestone and status. The UE5 equivalents
are in [design.md](design.md#feature-coverage).

| Area | SlashEngine approach | Milestone | Status |
| --- | --- | --- | --- |
| Editor | The command API over MCP and REST (Headless Mode), debug overlay and frame capture, and an editor whose every edit is a command | 3, 5, Launch | Done: Headless Mode, and the editor (`slash-cli edit`): its shell, viewport tools, prompts, code panel, tool palette and co-editing |
| Gameplay code | C++ with hot reload; plugins as C++ modules with a stable C ABI | 6 | Done: game code in C++ that hot reloads in the tools and links into exports, and plugins with a stable C ABI that the tools load and exports ship for all six platforms |
| Scenes and prefabs | JSON scenes, prefabs and instanced scenes with overrides, on EnTT | 2, 5 | Done |
| 2D sprites and animation | Batched sprites, sprite sheets, flipbooks | 5 | Done |
| Tilemaps | Tilemap layers with terrain autotiling, stored as text | 5 | Done: square, isometric and hexagonal tiles, terrains, alternatives, turned cells, animated and multi-cell tiles, collision, navigation, custom data and occluders |
| 2D lighting | 2D lights, occluders, normal-mapped sprites | 5 | Done |
| 2D physics | Box2D v3: bodies, areas, joints, character movement and queries | 5 | Done: bodies, areas with gravity and damping overrides, joints, character movement, queries and tile collision |
| 3D physics | Jolt: rigid bodies, joints, character controller, vehicles | 7 | Done: bodies, areas, shapes, character movement, queries, joints, vehicles and ragdolls |
| 3D renderer | Clustered renderer with PBR, plus a low-end path for web and mobile | 7 | Done |
| Shadows | Cascaded, omni and spot shadow maps | 7 | Done |
| Post-processing | Tonemap, bloom, SSAO, SSR, DoF, auto exposure, color grading | 7 | Done |
| Materials and shaders | HLSL shaders plus a JSON material graph | 5, 7 | Done: canvas material graphs, a game's own HLSL canvas shaders, `Surface3D`'s inputs and material files, and spatial shaders' `fragment()`, `vertex()` and `light()` |
| Keyframe animation | Keyframe tracks on any reflected property | 5 | Done |
| Skeletal animation | Skinned meshes, blending, root motion | 7 | Done |
| Animation blending | Blend trees and state machines in text, two-bone and FABRIK IK | 7 | Done |
| Particles | CPU and GPU particles, particle graphs in text | 5, 7 | Done: CPU and GPU particles in 2D and 3D with process materials, particle graphs, turbulence, collision, sub-emitters, trails, attractors and colliders (sphere, box, SDF and height field), imported from Godot, Unity's particle systems and Unreal's Niagara |
| Soundtracks | Music planned in the storyboard, written as scores or generated, arranged into interactive music and checked by analysis, all through commands | 6 | Done |
| Audio | miniaudio: buses, effects, 3D spatial audio | 5, 7 | Done |
| Input | Rebindable action maps over SDL3, injectable by agents | 5 | Done |
| Refresh rates and frame pacing | V-Sync modes, frame cap, display refresh rates, variable refresh rate, rendering interpolated between fixed ticks | 5 | Done |
| UI | Retained UI with flexbox layout and themes, defined in text | 5 | Done |
| Text and fonts | FreeType, HarfBuzz, MSDF fonts, BiDi, IME input, fallback fonts | 5 | Done |
| Navigation | A navigation server, Recast baking, 2D and 3D, avoidance | 7 | Done |
| Asset import | glTF 2.0, FBX, OBJ, PNG, JPG, KTX2, WAV, OGG, MP3, and `.blend` through the artist's own Blender | 7 | Done |
| Profiling | Tracy, plus `perf.stats` over the command API | 5, 6 | Done: Tracy, and `perf.stats` reports frame pacing, tick and system times and memory by part of the engine |
| Asset generation and library | Generated assets saved once and shared by every project and teammate, searched before generating, ranked by agent feedback; 3D models as parametric recipes, cleaned-up generated meshes or imported files, combined into complex assets with variants, reviewed automatically | 6, 7 | Done: the library, search, refining, hosted and test generators, feedback, team sharing, ready-to-use texture forms, parametric model recipes, models' text descriptions and attachment points, imported .glb models and versions from edited files, scene assembly (`entity.place`) and complex assets (recipes built of other model files, kept in the library by their parts' IDs), variants and quality tiers, model checks, automatic review and models made from concept images |
| Global illumination | Baked lightmaps and probe-based GI | 7 | Done: reflection probes, baked lightmaps and their light probes, and VoxelLighting3D with its dynamic objects, all imported from Godot |
| Ray tracing | Acceleration structures and ray queries in the render device on Vulkan, Direct3D 12 and Metal: ray-traced shadows, reflections, AO and GI, with raster and probe fallbacks | 7 | Done: ray-traced shadows, ambient occlusion, reflections, GI, paths and lightmap bakes on the software device, Vulkan, Metal and Direct3D 12 (DXR 1.1's inline ray queries) |
| Path tracing | A GPU path tracer for baked lightmaps and progressive reference stills | 7 | Done: progressive reference stills and lightmap bakes on the CPU and on Vulkan's, Metal's and Direct3D 12's ray queries |
| Upscaling and frame generation | Render scale with FSR 1, FSR 2/3 and MetalFX built in, FSR 3 frame generation, DLSS, XeSS and FSR 4 as adapters outside the repo | 7 | Done: FSR 1, FSR 2, FSR 3, MetalFX, FSR 3 frame generation, and a game's own temporal upscaler from an SDK package |
| Sky and volumetrics | Physical sky, volumetric fog | 7 | Done: procedural, physical and panorama skies, their light on meshes, exponential, depth and height fog, and volumetric fog with fog volumes and VoxelLighting3D's light |
| Decals | Clustered decals | 7 | Done, imported from Godot |
| Networking | ENet transport, replication driven by reflection, WebSocket for web | 8 | Done: ENet and WebSocket peers (`wss://` too), RPCs, spawners and synchronizers, and the `net.*` commands |
| Terrain | Heightmap terrain with splat materials and LOD | 7 | Done, imported from Godot, Unity and Unreal |
| Level geometry | CSG and grid-based tile placement | 7 | Done: CSG shapes, paths, `BlockMap3D` and heightmap terrain |
| LOD and culling | Generated LODs with meshoptimizer, occlusion culling | 7 | Done, imported from Godot |
| XR | OpenXR | 8 | Done: XR server, nodes, stereo views, OpenXR sessions and drawing on Vulkan, Direct3D 12, Metal, OpenGL and Android |
| Localization | CSV and `.po` translation tables, any source language, a runtime language setting, and commands to extract, draft and check translations | 8 | Done: translation tables, the language setting, auto-translated controls, pseudo-localization, `l10n.extract`, `l10n.translate` and `l10n.check` |
| Video playback | AV1 through dav1d | 8 | Done |
| Accessibility | AccessKit | 8 | Done: the tree, and backends for Windows, macOS, Linux, the web, Android and iOS |
| Storyboard | Style, world, story, design rules and decisions as typed project files that agents query and checks enforce | 5, 6 | Done: files, commands and checks, palette, texture and triangle budget checks included, model review, the project map, and the style refined from accepted assets |
| Analytics, ads and in-app purchases | One API for analytics, ads and purchases; StoreKit, Play Billing and a developer-chosen analytics endpoint in the repo, ad networks as outside adapters | 8 | Done: the API and its backend interfaces, banner positions, analytics endpoints, consent with Apple's prompt, StoreKit, Play Billing and the test backend; ad networks are outside adapters |
| Closed vendor SDKs | SDK packages: an `sdk.json` per SDK that exports fetch, check and link on all six platforms, with JNI and Objective-C bridges and engine interfaces for the glue | 6 | Done: packages, exports, `sdk.add`, `sdk.check` and `sdk.lock`, Android libraries and Maven, services and glue code |
| One-command export | `slash-cli export` to macOS, Windows, Linux, iOS, Android and web | 4 | Done: every platform exports, and one Mac builds them all |
| Procedural generation | FastNoiseLite noise, noise and gradient textures, scatter rules agents write, and procedural content imported from other tools | 8 | Done |
| Texture authoring | Texture graphs baked or live, mesh map bakes and layer stacks agents write, after Substance Designer and Painter | Launch | Done: graphs, live graphs, mesh maps, layer stacks, weathering, text stamps, variants, wear from damage, drafts and Blender node import |
| Watching agents work | A journal of every session, a live window and page, checkpoints, pausing and notes, and remote viewing through agents | Launch | Done: the journal, `slash-cli watch`, the watch page, checkpoints, steering and remote viewing through agents (`work.view`, `work.timeline`, `work.report`, `slash-mcp --watch`) |
| Project history | Git for files, built-in undo only | The engine's own field-level log of every edit to scenes and project files, grouping a client's edits into changes, with outside edits, revert, snapshots and local or shared history | Launch | Done: store and recording, revert and merge, snapshots and `slash-cli history`, the editor's History tab, shared history through files with conflicts and `resolve`, and the history server with `history::Remote`, `history.sync` and `slash-cli history serve` |
| Character and prop generators | A brief becomes a character or a prop saved as files: `character.generate`'s `brief`, then a model sheet with `character.sheet`, and `prop.generate` | Launch | Done: the brief, the character sheet, motion and export (idle and walk cycles, sprite sheets, `model.export`, prefabs), prop recipes (`prop.generate`, 16 kinds, `parts` and `save_kind`), props in 2D (`prop.sheet`, sprites and 2D prefabs), AI refinement (`prop.draft`, `character.draft`, `ai.look`, `ai.recipe`, `ai.paint`, `ai.images`, `ai.model`) and `library: true` |
| Store publishing | Exports uploaded to Steam, the Epic Games Store, GOG and itch.io, with Steamworks, Epic Online Services and GOG Galaxy behind the services API | Launch | Done: `slash-cli publish` to itch.io, Steam, the Epic Games Store and GOG, and the `steamworks`, `eos` and `galaxy` packages |
| Vendor frame generation | Hooks for DLSS, XeSS and FSR frame generation, Reflex, Anti-Lag 2 and XeLL latency markers and DLSS Ray Reconstruction, filled by a game's SDK packages | Launch | Done: `rendering.frame_generator`, `rendering.latency_reduction` and `rendering.ray_tracing.denoiser`, each filled by `add_frame_generator`, `add_latency_reducer` or `add_denoiser` |
| Large worlds | Double-precision transforms, world streaming | After launch | Done: the double-precision build, camera-relative 3D drawing and world streaming |
| Cinematics | Timeline tracks for cameras and events | After launch | Done: bezier, animation and audio tracks, camera cuts, markers and `animation.seek` |
| Cloth and soft bodies | Jolt soft bodies | After launch | Done: `SoftBody3D` on Jolt, with pins, attachments and pressure |
| Destruction | Fracture and debris on Jolt | After launch | Done: Voronoi fracture of `Destructible3D` bodies, impact breaking, debris lifetimes and `physics.break` |
| Mesh blending | Screen-space seam blending between any meshes, by per-entity profiles | After launch | Done: `MeshBlend3D` and `rendering.mesh_blend` on the software, GPU and WebGPU devices |
| Virtualized geometry | Meshlet rendering research | Research | Research: cluster hierarchies behind `Model3D.virtualized`, with fixed-point selection/frustum/cone culling and conservative float two-pass reverse-Z HZB occlusion (`hzb.hlsl` + `cluster_cull.hlsl`) on GPU (Vulkan, Metal, WebGPU), CPU cluster selection and culling for Direct3D 12 and direct `SoftwareDevice::draw_cluster_mesh`, CPU cut path on software `scene3d`/`frame.capture`/OpenGL, compressed `SLCP` v2 page streaming with zero-atomic GPU feedback (`ClusterStreamPool`, `read_cluster_feedback`, `update_cluster_mesh_pages`), Forward+ `R32G32_UINT` visibility buffer and material pass (`vis_write`, `vis_resolve`, `vis_material`, `vis_mesh_blend`) with analytic barycentric `SampleGrad` across `SoftwareDevice`, `GpuDevice` and `WebGpuDevice`, compute small-triangle rasterization on supporting native GPUs, and light-specific clustered shadow cuts with merged light-only feedback across shadow atlases and directional virtual shadow maps. |
| Fully dynamic GI at UE quality | Research after probe GI ships | Research | Research: field lighting on the CPU, the GPU device and WebGPU (`Environment3D.field_lighting_enabled`) |
| Digital humans | Research; out of scope for releases | Research | Research |

## Agent efficiency

Features that make the engine cheaper for an agent to use than editing files by hand, measured in
calls and tokens ([design section 6](design.md#6-cheap-for-agents-to-use)).

| Feature | Milestone | Status |
| --- | --- | --- |
| `batch`: many commands in one call, all or nothing, one undo step | 3 | Done |
| Queries return IDs unless asked for components; edits return only changed fields; `omit_defaults` | 3 | Done |
| `engine.describe` lists components with defaults and command names in one short answer | 3 | Done |
| Errors carry the JSON Pointer of the bad value and a "did you mean" hint | 2, 3 | Done |
| `slash-cli init` and the MCP server's instructions point agents at the tools | 3 | Done |
| A test command that returns only the checks that failed | 5 | Done |
| Frame summaries as data instead of screenshots | 5 | Done |
| `storyboard.brief`: only the facts a task needs, and what changed since the agent last looked | 5 | Done |
| Dry runs: see what an edit would change before making it | 5 | Done |
| `world.snapshot` and `world.diff`: try something, see exactly what changed, roll back | 5 | Done |
| Verified examples for every feature, built and run in CI | 5 | Done |
| `run.until`: run headless until a condition holds instead of polling | 5 | Done |
| `replay.seek`: query any earlier tick of a recorded run | 5 | Done |
| `build.check`: C++ compile errors as data from an incremental build | 6 | Done |
| `api.search`: real signatures and examples instead of guessed function names | 6 | Done |
| `playtest.run`: many headless bot runs and tuning sweeps in one call | 6 | Done |
| Autopilot playtests: an agent plays the game and reports bugs and a verdict, as an exit code | 6 | Done |
| Built-in playtest agent: the same runs on any model from providers.json, no Autopilot plan | 6 | Done |
| `audio.analyze`: tempo, key, loudness and loop seams as data instead of listening | 6 | Done |
| `project.map`: where things are in a large project, without reading the source | 6 | Done |
| A scheduled benchmark of standard agent tasks counting calls and tokens | 6 | Done |
| The asset library: search before generating, and read a text description instead of the file | 6 | Done |

## Platforms

| Platform | Engine and tools run there | Games export there | Oldest supported version |
| --- | --- | --- | --- |
| macOS (Apple silicon and Intel) | At launch | Yes (4a) | macOS 11 Big Sur |
| Windows x64 | After launch (CI packages the tools, which build and hot reload a game's own C++) | Yes (4a) | Windows 10 version 2004 (May 2020) |
| Linux x64 and arm64 | Done: CI packages the tools for both, built for glibc 2.28 or newer | Yes (4a) | glibc 2.31 (Ubuntu 20.04, Debian 11, Fedora 32 or newer) |
| iOS | No | Yes (4b) | iOS 14 |
| Android | No | Yes (4b) | Android 11 (API level 30) |
| Web | No | Yes (4a) | Chrome and Edge 85, Firefox 79, Safari 15 |

A Mac builds every platform: macOS and iOS with Xcode's tools, and Windows and Linux with the
toolchains `slash-cli toolchain install` downloads. Linux machines build Linux and Windows the
same way, and Windows machines build Windows with MSVC. Web exports build on any host, with the
Emscripten that `slash-cli toolchain install web` downloads or an activated emsdk, and Android
exports on any host with the Android SDK, NDK and JDK that
`slash-cli toolchain install android --accept-android-sdk-license` installs, or an Android Studio
install.

SlashEngine supports operating system versions released in 2020 or later, and nothing older. Each
minimum above is the first release of its OS from 2020. SDL3's GPU API needs less than this on
every platform (Metal, Vulkan and Direct3D 12 all predate 2020), so the rule is the limit, not the
graphics API. On the web the minimums are the oldest browsers Emscripten supports, which also
fit the rule except Safari: Safari 15 is from 2021, and Safari 14 has no WebGL2, which the renderer
needs as its fallback. When an exporter sets a deployment target, it uses these versions.

## Keeping this file current

- A pull request that finishes an item ticks its box and, if it finishes a milestone, changes the
  milestone's status. The next milestone becomes **Next**, and the one being built is
  **In progress**.
- New work goes under the milestone that will build it. Launch work with no obvious home goes in
  the earliest milestone that builds what it depends on.
- Moving an item between milestones, or between Launch, After launch and Research, is a design
  change: update [design.md](design.md) in the same pull request.
- Never add dates.
