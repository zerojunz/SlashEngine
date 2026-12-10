# Importing Godot projects

[`project.import`](commands.md#projectimport) and [`slash-cli import`](cli.md#import) convert a
Godot 4 project into a SlashEngine project in one pass. Most of it maps one to one, because
SlashEngine's components already use Godot's names, fields and enums. Scripts don't convert,
since SlashEngine games are plain C++: each becomes a storyboard task to port it, with what the
port needs. [examples/import-godot](../../examples/import-godot/) imports a small platformer.

Status: current · Updated: 2026-11-22

Only Godot 4 projects import (`config_version=5` in `project.godot`). Open a Godot 3 project in
Godot 4 and save it there first; Godot converts it. A game exported with Godot 4 imports too,
from its `.pck` file or executable: see [Exported games](#exported-games).

## What an import writes

| File | From |
| --- | --- |
| `<scene>.scene.json` beside each `<scene>.tscn` | The scene's nodes, as entities and components |
| `<name>.frames.json` | Each `SpriteFrames` resource: a `.tres` file's beside it, a scene's own as `<scene>_<id>.frames.json` |
| `<name>.tileset.json` | Each `TileSet` resource, named the same way |
| `<name>.theme.json` | Each `Theme` resource, named the same way |
| `<name>.bus_layout.json` | Each `AudioBusLayout` resource, such as `default_bus_layout.tres` |
| `<name>.texture.json` | Each `NoiseTexture2D`, `GradientTexture1D` and `GradientTexture2D` resource, named as frames are, as a [procedural texture](scene-format.md#procedural-textures) that makes the same pixels when it loads; its `FastNoiseLite` and `Gradient` come with it |
| `<name>.particles.json` | Each `ParticleProcessMaterial` resource, named as frames are (see [particles](#particles)) |
| `<name>.audio.json` | Each `AudioStreamRandomizer`, `AudioStreamPlaylist`, `AudioStreamSynchronized`, `AudioStreamInteractive`, `AudioStreamGenerator`, `AudioStreamPolyphonic` and `AudioStreamMicrophone` resource, named as frames are, and `<sound>.audio.json` beside a sound whose import settings loop it or give it beats (see [sounds and music](#sounds-and-music)) |
| `<name>.blocks.json` | Each `MeshLibrary` resource, text or binary (`.meshlib`, `.res`), named as frames are (see [3D](#3d)) |
| `<name>.navmesh.json`, `<name>.navmesh2d.json` | Each `NavigationMesh` and `NavigationPolygon` resource, named as frames are |
| `<name>.anim.json` | Each `AnimationPlayer`'s animation libraries: one library's named as above, several together as `<scene>_<player>.anim.json` |
| `<name>.animtree.json` | Each `AnimationTree`'s `tree_root`: a resource file's beside it, a scene's own as `<scene>_<tree>.animtree.json` (see [animation trees](#animation-trees)) |
| `project.json` | `project.godot`'s settings and input map, merged into the project's own if it has one |
| `storyboard/work.json` | A task per script, merged into the project's own tasks |
| `import/godot.json` | The full report: every node's entity, what each script needs and everything that didn't convert |

Textures (`.png`, `.jpg`, `.bmp`), sounds (`.wav`, `.ogg`, `.mp3`), fonts (`.ttf`, `.otf`), 3D
models (`.glb`, `.gltf`, `.obj`, `.fbx`, `.blend`, with a `.gltf` file's buffers and images and an
`.obj` file's `.mtl` library) and data files (`.json`, `.txt`, `.csv`) are used as they are. When the Godot folder is inside the project,
they stay where they are and the converted files go beside the originals (`res://art/a.png` in
`godot/` is `godot/art/a.png`). When it is anywhere else, they and the scripts are copied in at
their `res://` paths. Godot's hidden folders (`.godot/`), `addons/` and `build/` are skipped.
`uid://` references resolve through the files' `.uid` and `.import` files and the scenes'
headers, so a resource that moved still resolves.

Importing again rewrites the converted files and keeps each task's status and the project's
other settings, so a project can be imported, ported for a while, and imported again after the
Godot version changes.

## Exported games

A game exported with Godot 4 imports from its `.pck` file, or from its executable with the pack
inside (Godot's "Embed PCK"). The game is unpacked back into the Godot project it was made from,
then converted as a project folder is. With `unpack_to` (`--unpack-to`) the unpacked project is
written to that folder of the SlashEngine project and the import uses its assets there; without
it, only the assets come along, at their `res://` paths. The report's `unpacked` says what came
back and lists what didn't. [examples/unpack-godot](../../examples/unpack-godot/) imports a
small shipped game.

| In the pack | Comes back as |
| --- | --- |
| Binary scenes and resources (`.scn`, `.res`), with the `.remap` files naming the text files they were exported from | `.tscn` and `.tres` text, as Godot's text saver writes it. External resources keep their paths and UIDs, numbered from 1, since the binary form keeps no IDs; groups are sorted, as Godot sorts them; empty object properties are left out |
| GDScript binary tokens (`.gdc`, versions 100 and 101: Godot 4.3 on), compressed or not | `.gd` source with every line and indent where it was, so errors still point at the right lines. Comments are gone, since tokens don't keep them, and numbers are written as their values (`0x1F` as `31`) |
| `project.binary` | `project.godot` |
| Imported textures (`.ctex`): PNG, WebP, or raw and S3TC (BC1 to BC3) pixels | PNG files. One imported from another format comes back as PNG under the new extension (`icon.svg` as `icon.png`), and references to it change to match |
| Imported sounds: `AudioStreamWAV` (8-bit, 16-bit, IMA-ADPCM and QOA), Ogg Vorbis and MP3 | WAV files with their loop, Ogg Vorbis files rebuilt from their pages, and the MP3 files |
| Imported fonts | The font files |
| `.godot/uid_cache.bin` | Each file's UID, in its scene or resource header or a `.uid` file |
| `.import` files | Kept beside the assets, so scenes still find them by UID |
| Anything else | As it is |

Packs of format 2 (Godot 4.0 to 4.4), 3 (Godot 4.5 and 4.6) and 4 unpack. A pack whose file list
is encrypted with the game's own key (Godot's "Encrypt Index") is refused, and a file encrypted
on its own is listed in `unsupported`: nothing here breaks encryption or DRM, so only the game's
maker, who has the key, can export it unencrypted. Godot 3 games and sparse packs, whose files
sit in a folder beside them, are refused too. Basis Universal, BPTC, ETC2 and ASTC textures, 3D
scenes imported from glTF or Blender files, translations and patch packs' changes to another
pack are listed. Unpack only games you made or have the rights to.

`slash/importer/godot_pack.hpp` also writes all of this as Godot's export does:
`export_project` turns a project's files into a pack's, `write_pack` lays out the pack (format 2,
3 or 4, in an executable or not), and `write_binary_resource`, `write_project_binary` and
`tokenize_gdscript` write the single formats. Checked against Godot 4.5's own exports, its script
tokens match byte for byte; textures are stored as PNG, as Godot's export does with
`rendering/textures/lossless_compression/force_png`. Tests and examples make exported games with
it, so no binary file is committed.

## Scenes

Each node becomes an entity named after it in snake case: `PlayerSprite` is `player_sprite`. A
name that is taken is prefixed with its parent's ID, then numbered. The nodes an instanced scene
brings keep their IDs from that scene's own `.scene.json` file under the instance's
(`Player/Camera2D` from `player.tscn` is `player/camera2d`). The report maps every node path to
its entity.

Node2D nodes nest through their parent's `Transform2D` `children`, controls through their
parent's `Control` `children` and Node3D nodes through their parent's `Transform3D` `children`, in
Godot's order, so they draw in Godot's order. A plain `Node` between two Node3D nodes breaks the
chain, as it does in Godot: the nodes under it are placed in the world. A root that is a
plain `Node`, and plain nodes under it or under a `CanvasLayer`, get a `Transform2D` to hold
their children in place. A `CanvasLayer` lists in its `children` the nodes that draw at the top
of its canvas, so they draw in it as in Godot. Controls in no `CanvasLayer` draw on the screen
above the world.

| Godot node | Components |
| --- | --- |
| `Node` | `Transform2D` under a plain root or a `CanvasLayer`, else none |
| `CanvasLayer` | `CanvasLayer` (its `transform` is its `offset`, `rotation` and `scale`, which convert as they are) |
| `Parallax2D` | `Transform2D` and `Parallax2D` |
| `ParallaxBackground`, `ParallaxLayer` | As Godot's Convert to Parallax2D: see [parallax](#parallax) |
| `Node2D`, `Marker2D` | `Transform2D` |
| `Sprite2D`, `Camera2D`, `CollisionShape2D`, `CollisionPolygon2D`, `PointLight2D`, `DirectionalLight2D`, `LightOccluder2D`, `CanvasModulate`, `CPUParticles2D`, `AudioStreamPlayer2D`, `AudioListener2D` | `Transform2D` and the component of the same name |
| `AnimatedSprite2D` | `Transform2D`, `AnimatedSprite2D` and `Sprite2D` |
| `GPUParticles2D` | `Transform2D` and `GPUParticles2D` (see [particles](#particles)) |
| `StaticBody2D`, `AnimatableBody2D`, `RigidBody2D`, `CharacterBody2D`, `Area2D` | `Transform2D` and the body, with its constant velocities, an area's gravity, damping and audio bus overrides and a character's floor, wall and platform options; its `CollisionShape2D` children are its shapes |
| `PinJoint2D`, `DampedSpringJoint2D`, `GrooveJoint2D` | `Transform2D` and the joint |
| `AudioStreamPlayer` | `AudioStreamPlayer` |
| `AnimationPlayer` | `AnimationPlayer`, on the entity that draws the model when its tracks move a model's bones (see [animations](#animations)) |
| `AnimationTree` | `AnimationTree`, on the entity that draws the model when it plays a model's own animations or moves its bones (see [animation trees](#animation-trees)) |
| `Control` | `Control` |
| `Label`, `ColorRect`, `Panel`, `TextureRect`, `NinePatchRect`, `ProgressBar`, `Button`, `CheckBox`, `CheckButton`, `TextureButton`, `LineEdit`, `TextEdit`, `ScrollContainer`, `MarginContainer`, `CenterContainer`, `PanelContainer`, `GridContainer` | `Control` and the component of the same name |
| `CodeEdit` | `Control`, `TextEdit` and `CodeEdit`: its text, gutters and guidelines |
| `HBoxContainer`, `VBoxContainer`, `BoxContainer` | `Control` and `BoxContainer` (`vertical` for `VBoxContainer`) |
| `HFlowContainer`, `VFlowContainer`, `FlowContainer` | `Control` and `FlowContainer` |
| `OptionButton`, `MenuButton` | `Control` and the component of the same name, with its `popup/item_<n>/` items |
| `PopupMenu` | `PopupMenu`, an entity of its own with no `Control`, with its `item_<n>/` items |
| `HSlider`, `VSlider` | `Control` and `Slider` |
| `HScrollBar`, `VScrollBar` | `Control` and `ScrollBar` |
| `TileMapLayer` | `Transform2D` and `TileMapLayer` |
| `TileMap` | `Transform2D` and `TileMapLayer`, and an entity per layer (see [tile maps](#tile-sets-and-tile-maps)) |
| `Node3D`, `Marker3D` | `Transform3D` |
| `MeshInstance3D` | `Transform3D`, `MeshInstance3D`, and its mesh's and material's components (see [3D](#3d)) |
| `SoftBody3D` | `Transform3D`, `MeshInstance3D` with its mesh's and material's components, and `SoftBody3D` with its fields of the same names; `pinned_points` and each `attachments/<i>/` become pinned points with their `attachment` and `offset` |
| `CPUParticles3D` | `Transform3D`, `CPUParticles3D`, and its mesh's and material's components (see [3D particles](#3d-particles)) |
| `Camera3D`, `DirectionalLight3D`, `OmniLight3D`, `SpotLight3D`, `AudioStreamPlayer3D`, `AudioListener3D` | `Transform3D` and the component of the same name |
| `XROrigin3D`, `XRController3D`, `XRAnchor3D` | `Transform3D` and the component of the same name |
| `XRCamera3D` | `Transform3D`, `Camera3D` and `XRCamera3D` |
| `StaticBody3D`, `AnimatableBody3D`, `RigidBody3D`, `CharacterBody3D`, `Area3D` | `Transform3D` and the body; its `CollisionShape3D` children are its shapes |
| `CollisionShape3D` | `Transform3D` and `CollisionShape3D`, with its shape's fields (see [3D](#3d)) |
| `WorldEnvironment` | `WorldEnvironment`, with its environment's fields, and its sky's material (see [3D](#3d)) |
| `ReflectionProbe` | `Transform3D` and `ReflectionProbe`, with its fields of the same names |
| `LightmapGI` | `Transform3D` and `LightmapGI`, with its fields of the same names and its `camera_attributes` on an entity of their own; its baked `light_data` isn't read, so bake it again with [`lightmap.bake`](commands.md#lightmapbake) |
| `LightmapProbe` | `Transform3D` and `LightmapProbe` |
| `Decal` | `Transform3D` and `Decal`, with its fields of the same names; Godot 4.0's `extents` become a `size` twice as big |
| `FogVolume` | `Transform3D` and `FogVolume`, with its fields of the same names, and its `FogMaterial` as the component of that name; a `ShaderMaterial` (Godot's fog shaders) and a material's `density_texture` are reported, and Godot 4.0's `extents` become a `size` twice as big |
| `VoxelGI` | `Transform3D` and `VoxelGI`, with its fields and its data's of the same names, its `camera_attributes` on an entity of their own, and its baked cells as a `.voxellight.json` file (see [3D](#3d)) |
| An instance of a model file (`.glb`, `.gltf`, `.fbx`, `.blend`) | `Transform3D` and `MeshInstance3D` drawing the model |
| `CSGCombiner3D`, `CSGBox3D`, `CSGSphere3D`, `CSGCylinder3D`, `CSGTorus3D`, `CSGPolygon3D`, `CSGMesh3D` | `Transform3D` and the component of the same name, with its material (see [3D](#3d)) |
| `Path3D`, `PathFollow3D` | `Transform3D` and the component of the same name; a path's `Curve3D` is its `points` |
| `Path2D`, `PathFollow2D` | `Transform2D` and the component of the same name; a path's `Curve2D` is its `points` |
| `GridMap` | `Transform3D` and `GridMap`, its cells as floors of keys for its mesh library's items |
| `PinJoint3D`, `HingeJoint3D`, `SliderJoint3D`, `ConeTwistJoint3D`, `Generic6DOFJoint3D` | `Transform3D` and the joint (see [3D](#3d)) |
| `VehicleBody3D`, `VehicleWheel3D` | `Transform3D`, `RigidBody3D` of Godot's 40 kg and `VehicleBody3D`; `Transform3D` and `VehicleWheel3D` |
| `NavigationRegion2D`, `NavigationLink2D`, `NavigationObstacle2D` and their 3D twins | The transform and the component of the same name; a region's mesh or polygon is the file it converts to |
| `NavigationAgent2D`, `NavigationAgent3D` | The component of the same name on an entity at its parent's origin |

Each property goes to the field of the same name: `position`, `rotation`, `scale`, `skew` and
`top_level` to `Transform2D` (or `Control` on a control), `offset_left` to `Control`, `texture`
and `z_as_relative` to `Sprite2D`. Values convert by the field's type:

- Enums are stored as numbers in Godot and names here, so `horizontal_alignment = 1` is
  `"center"` and `size_flags_horizontal = 3` is `"expand_fill"`.
- `NodePath`s name entities: a joint's `node_a = NodePath("../Floor")` is `"floor"`.
- Textures, sounds and fonts are project paths, and a `SpriteFrames`, `TileSet` or `Theme`
  resource is the file it converts to, so a control's `theme` names a `.theme.json` file.
- `theme_override_colors/font_color` and the other theme overrides go in `Control`'s maps;
  `theme_override_styles` take `StyleBoxFlat`, `StyleBoxTexture` and `StyleBoxEmpty`
  resources in a theme's form.
- Shape, occluder, curve, gradient, `LabelSettings` and `PhysicsMaterial` resources are written
  into the fields they set: a `CollisionShape2D`'s `shape`, `size`, `radius`, `height`, `a`, `b`
  or `points`; a `LightOccluder2D`'s `polygon`, `closed` and `cull_mode`; particles' `_curve`
  points and color ramps; a label's theme overrides; a body's `friction` and `bounce`.
- `region_enabled` and `region_rect` are `Sprite2D`'s `region`; `self_modulate` multiplies
  into its `modulate`; an `AnimatedSprite2D` plays only with `autoplay`, as in Godot.
- A `CanvasTexture`, as a sprite's `texture` or an atlas source's, becomes its
  `diffuse_texture` as the texture, with its `normal_texture`, `specular_texture`,
  `specular_color` and `specular_shininess` beside it, so lights shade it as in Godot. Its
  `texture_filter` and `texture_repeat` are reported: the node's own are used. A light's
  `range_layer_min` and `range_layer_max` keep which canvas layers it lights.
- A menu's `item_count` (at most 4097 items are made) and each item's `text`, `icon`, `checkable` (0, 1, 2 for `none`,
  `check`, `radio`), `checked`, `id` (left out when it is the item's index), `disabled` and
  `separator` become its `items`; other item properties, such as shortcuts and submenus, are
  reported. An `OptionButton`'s `text` and `icon` are its selected option's, and a
  `PopupMenu`'s `size` is reported: a popup menu is as big as its items.
- `tooltip_text` is `Control`'s, and `drag_and_drop_selection_enabled` a text field's. A
  script's `_get_drag_data`, `_can_drop_data` and `_drop_data` are script code like the rest;
  in C++ they become a [`DragAndDrop`](scene-format.md#tooltips-and-drag-and-drop) component or
  `ui::set_drag_forwarding`.

## Parallax

`ParallaxBackground` and `ParallaxLayer`, Godot 3's parallax nodes, convert as Godot 4's editor
converts them to `Parallax2D` (`ParallaxBackgroundEditorPlugin::convert_to_parallax2d`):

- Each `ParallaxLayer` becomes a `Parallax2D` with `scroll_offset` its background's
  `scroll_base_offset` times its `motion_scale`, plus its `motion_offset` and `position`;
  `scroll_scale` the background's `scroll_base_scale` times its `motion_scale`; `repeat_size`
  its `motion_mirroring`; the background's `scroll_limit_begin` and `scroll_limit_end` on each
  axis they limit; and `follow_viewport` off when the background has
  `scroll_ignore_camera_zoom`.
- A `ParallaxBackground` with `scroll_ignore_camera_zoom` becomes a `CanvasLayer` at its
  `layer`, -100 unless set, holding its layers. Without it, it becomes a `Node2D` drawn with
  the world, as Godot's converter makes it; its `CanvasLayer` properties are reported.
- The background's `scroll_offset`, which its camera sets as the game runs, is left out.

## Tile sets and tile maps

A `TileSet` becomes a [`.tileset.json` file](scene-format.md#tile-sets) and keeps Godot's tile
shape, layout, offset axis and size, atlas sources, terrains, physics layers, collision polygons,
occlusion layers, occluders, custom data and alternative tiles:

- Each `TileSetAtlasSource` is a source named after its texture (`tiles.png` is `tiles`), with
  its texture (and a `CanvasTexture`'s normal and specular maps), region size, margins and
  separation. Each tile is keyed by its column and row
  (`"2,0"` for Godot's `2:0`) and keeps its probability and `texture_origin` (or its old name,
  `texture_offset`).
- A tile's `size_in_atlas` and its animation (each frame's duration, `animation_columns`,
  `animation_separation`, `animation_speed` and `animation_mode`) carry over as the same keys,
  with frame durations as [`animation_frames`](scene-format.md#animated-and-large-tiles). A
  duration of 0 or less, which Godot refuses to load, stays at its default of a second.
- Each terrain set is `set_<n>`, with its mode and its terrains' names; a name used in two sets
  gets the set's number added, since names are unique in the file.
- A tile's terrain and its peering bits become `terrain` and `peering`, named for the way each
  side or corner faces in the tile's [shape](scene-format.md#tile-shapes): on a square
  `right_side` is `e` and `bottom_right_corner` is `se`, on a diamond `right_corner` is `e` and
  `bottom_right_side` is `se`, and on a hexagon in offset rows `bottom_right_corner`, between the
  `e` and `se` sides, is `ese`. A bit with no terrain is `null`, and a bit with the tile's own
  terrain is left out.
- Each physics layer keeps its collision layer and mask, and its physics material's friction and
  bounce. A tile's polygons on it become its
  [`collision`](scene-format.md#tile-collision), with `one_way` and `one_way_margin`.
- Each occlusion layer keeps its `light_mask` and `sdf_collision`. A tile's `OccluderPolygon2D`s on it
  (`occlusion_layer_0/polygon_0/polygon`, or `occlusion_layer_0/polygon` before Godot 4.4)
  become its [`occlusion`](scene-format.md#tile-occluders-and-custom-data), with `closed` and
  `cull_mode`. Polygons on a layer the tile set lacks go, as Godot drops them, and so do closed
  ones of fewer than three points, which cast no shadow.
- Each navigation layer keeps its `layers`. A tile's `NavigationPolygon` on it
  (`navigation_layer_0/polygon`) becomes its
  [`navigation`](scene-format.md#tile-navigation) outlines, as the tile set editor drew them, or
  its polygons when it has no outlines, which cover the same area. Polygons on a layer the tile
  set lacks go, as Godot drops them; outlines with no area are left out and reported. A
  `TileMapLayer`'s `navigation_enabled`, or an old `TileMap` layer's, carries over.
- Each custom data layer of type `bool`, `int`, `float`, `String`, `StringName`, `Vector2`,
  `Vector2i` or `Color` keeps its name and becomes a layer of that type (`StringName` is
  `string`). Other types, such as `Dictionary`, or `Any`, are left out and reported. A tile's
  `custom_data_N` becomes its `custom_data` by the layer's name, numbers converted as Godot
  converts them (`2.7` in an `int` layer is `2`); values equal to the type's default, which
  Godot saves for every tile, are left out. A value Godot couldn't convert either is reported.
- Each alternative tile (`2:0/1`) becomes one of the tile's
  [`alternatives`](scene-format.md#alternative-tiles-and-turned-cells), with its flips, transpose,
  modulate, texture origin and own polygons, occluders and custom data.

A `TileMapLayer` node's `tile_map_data` becomes its layer's `origin`, `legend` and `rows`, so
`tilemap.get`, `tilemap.paint` and `tilemap.set` edit the cells as Godot left them. A cell keeps
its alternative tile and its flip and transpose flags as turns: `"tiles:1,0:1"`, `"tiles:0,1:ht"`.
Its `enabled`, `collision_enabled` and `occlusion_enabled` carry over.

The old `TileMap` node (Godot 4.0 to 4.2) keeps its tile set on its own `TileMapLayer` and puts
each layer on an entity of its own, in its `Transform2D` children, drawn before its other
children as Godot draws its layers. A layer's `modulate`, `z_index` and `enabled` go on that
entity, so they don't reach the node's children. A `TileMap` with one layer that sets none of
them keeps its cells on the node, with no extra entity. Layers are named after the node and the
layer: `Ground` in `Level` is `level_ground`.

## Themes and bus layouts

A `Theme` becomes a [`.theme.json` file](scene-format.md#themes): its `default_font`,
`default_font_size`, each type's `base_type` and its colors, constants, font sizes, fonts,
icons and style boxes, which take the same form as `theme_override_styles`. The project's
`gui/theme/custom` becomes `ui.theme`, and a control's `theme` names the file.

An `AudioBusLayout` becomes a [`.bus_layout.json` file](scene-format.md#bus-layouts): each bus's
name, volume, solo, mute, bypass and send, and its effects in order, each with its settings and
whether it is enabled. Effects convert to the effect of the same name: `AudioEffectLowPassFilter`
is `low_pass_filter`, a filter's `db` is 6, 12, 18 or 24 instead of Godot's 0 to 3, a distortion's
`mode` and a record effect's `format` are names, an `fft_size` is the size instead of Godot's 0
to 4, and a chorus's `voice/1/...` settings are `voices`. A record effect's IMA ADPCM and QOA
formats record at 16 bits, which is reported. Godot uses
`res://default_bus_layout.tres` unless `audio/buses/default_bus_layout` names another, and the
one it would use becomes `audio.bus_layout`.

An instanced scene stays an instance, as in Godot: its `.scene.json` file names its root, and
the instance's entity extends that file ([instanced scenes](scene-format.md#instanced-scenes)),
holding only the properties the instancing scene overrides, on the instance and on the nodes it
brings. Editing the instanced scene changes every instance. A value that doesn't fit its field is
left out and reported, so one bad value can't stop a scene.

## Sounds and music

Sounds are used as they are, unless their import settings (the `[params]` of their `.import`
files) change how they play. Then each gets a [`.audio.json` file](scene-format.md#audio-streams)
beside it, `music/theme.ogg.audio.json` for `music/theme.ogg`, and whatever played the sound
plays that file instead:

- An Ogg Vorbis or MP3 file's `loop`, `loop_offset`, `bpm`, `beat_count` and `bar_beats` carry
  over, so interactive music keeps its beats.
- A WAV file's `edit/loop_mode`, `edit/loop_begin` and `edit/loop_end` become `loop_mode`,
  `loop_begin` and `loop_end`, a negative frame counted back from the end as Godot counts it.
  With "Detect From WAV", Godot's default, the loop comes from the file's own `smpl` chunk, as
  Godot reads it. `edit/trim` and `edit/normalize` are reported: the sound plays as it is in the
  file.

Godot's music, generator and polyphonic resources become `.audio.json` files of the same kinds,
a `.tres` file's beside it and a scene's own as `<scene>_<id>.audio.json`. Their streams convert
as any reference does, so a playlist inside interactive music becomes a file of its own that the
clip names.

| Godot | `.audio.json` |
| --- | --- |
| `AudioStreamRandomizer` | `streams` with their `weight`, `playback_mode` by name, `random_pitch` and `random_volume_offset_db` |
| `AudioStreamPlaylist` | `playlist`, `shuffle`, `loop` and `fade_time` |
| `AudioStreamSynchronized` | `synchronized`, each stream's `volume` as `volume_db` |
| `AudioStreamInteractive` | `clips` (`auto_advance` and `next_clip` by name), `initial_clip` by name and `transitions`: each `Vector2i(from, to)` key becomes `from` and `to` by name, left out for -1 (any clip), and `from_time`, `to_time` and `fade_mode` are named. `filler_clip` comes with `use_filler_clip` |
| `AudioStreamGenerator` | `generator` with `mix_rate_mode` by name, `mix_rate` and `buffer_length` |
| `AudioStreamPolyphonic` | `polyphonic` with `polyphony` |
| `AudioStreamMicrophone` | `microphone` |

A clip with no name, or one another clip has, is renamed `clip_<index>` and reported, since
`switch_to_clip` asks for clips by name. A stream that doesn't convert is left out and reported;
a resource with none left is reported where it was used. `report.converted.audio_streams` counts
the files written.

## Animations

An `AnimationPlayer` node becomes an entity with an [`AnimationPlayer`](scene-format.md#animations)
that plays one `.anim.json` file holding all its libraries' animations: the default library's by
their names, another library's as `<library>/<animation>`, as Godot names them. `autoplay` is the
animation it plays, `speed_scale` and `audio_max_polyphony` carry over, and `active = false` is
`playing` `false`.

A Godot track names the node it animates by its path from the player's root node (`root_node`,
the player's parent by default). Each converted track keeps that path as its `target`, and the
player's `targets` maps each path to the entity of that node, so `Sprite2D:frame` becomes target
`Sprite2D`, path `Sprite2D/frame`, and `".": "hero"` and `"Sprite2D": "sprite2d"` in `targets`.
An instance of the scene has the same library, with its targets under the instance's ID.

| Godot track | Becomes |
| --- | --- |
| Value track | A value track on the field the property converts to, as a node's property does (`.:position` is `Transform2D/position`, `Sprite2D:texture` a texture path); a part such as `modulate:a` or `position:y` is the field's part. Interpolation, easing (`transitions`), `loop_wrap` and discrete or continuous update modes carry over |
| Bezier track | A [bezier track](scene-format.md#cinematics) with its keys' handles; one on a field that isn't a number plays as a cubic value track, and is reported |
| Animation playback track | An [animation track](scene-format.md#cinematics) targeting the entity of the `AnimationPlayer` node it names, each key's clip as its `animation` |
| Audio playback track | An [audio track](scene-format.md#cinematics) targeting the entity of the `AudioStreamPlayer`, `AudioStreamPlayer2D` or `AudioStreamPlayer3D` node it names, each key's stream as its `stream` with its `start_offset` and `end_offset`, and `use_blend`. One on another node, or a stream that isn't a file, is reported |
| Markers | The animation's `markers`, by name |
| Method track | An event track per method it calls, named after the method, with `{"args": [...]}` as each key's data when it passes arguments. The node's script becomes C++ that handles the event |
| `position_3d`, `rotation_3d` or `scale_3d` track on a bone or node of an instanced model | A [node track](scene-format.md#node-tracks) on the model's node of that name, rotations as Euler angles. The player goes on the entity that draws the model, since node tracks move the model their entity draws, and the report says so |
| `position_3d`, `rotation_3d` or `scale_3d` track on a 3D node of the scene | A value track on `Transform3D/position`, `rotation` or `scale`, with easing and `loop_wrap` |

Each animation keeps its `length` and loop mode (`loop_mode` 1 is `linear`, 2 is `pingpong`).
Keys past the end, which Godot never plays, are left out, and so are disabled tracks.

Godot slerps a rotation track from key to key. A node track does too; a `Transform3D/rotation`
track turns each Euler angle the shorter way round (`linear_angle`), so where that would stray
from the slerp by more than a twentieth of a degree, the converter adds keys in between, the
turn from the last key round the loop to the first included. A rotation that turns through
straight up or down can stray further, as the report says. Node tracks interpolate in straight
lines or not at all, so cubic interpolation and easing on them play as straight lines, as the
report says, and a library's node tracks move one model's nodes.

## Animation trees

An `AnimationTree` node becomes an [`AnimationTree`](scene-format.md#animation-trees) component
and its `tree_root` a `.animtree.json` file, written once for a resource several trees share.
Each `AnimationNode` becomes the node of the same name without the prefix (`AnimationNodeOneShot`
is `OneShot`), with Godot's property names and values, enums by name (`play_mode = 1` is
`"backward"`, `switch_mode = 2` `"at_end"`):

| Godot | Becomes |
| --- | --- |
| A blend tree's `nodes/<name>/node` and `node_connections` | A node of the same name in `nodes`; each connection an input by its Godot name (`OneShot`'s `in` and `shot`, `Add3`'s `-add`, `in` and `+add`), and the one to `output` the tree's `output` |
| A blend space's `blend_point_<n>/node` and `pos`, `triangles` | Its `points` in order; `triangles` only when `auto_triangles` is off, by the points' new indices |
| A `Transition`'s `input_<n>/name`, `auto_advance`, `break_loop_at_end` and `reset` | Its `inputs`, each with the blend tree node connected to it |
| A state machine's `states/<name>/node` and `position`, and `transitions` | Its `states`, and a transition for each triple, with its switch and advance modes, condition, expression, priority and cross-fade |
| A transition's `advance_expression` | The same expression; the names it reads from the tree's `advance_expression_base_node` become the file's `variables`, `null` until gameplay code sets them as parameters, as the report says. One that calls a method or reads a member (`is_on_floor()`, `velocity.x`) doesn't convert |
| `fadein_curve`, `fadeout_curve`, `xfade_curve` | `[offset, value]` points joined by straight lines, as the report says |
| `filters` | The tracks they name: a bone or node of a model by its name, a converted track as `<target>:<component>/<field>`, and a node's method tracks and 3D tracks as its event tracks and `Transform3D` tracks |

The tree plays the animations of the `AnimationPlayer` its `anim_player` names, with that
player's library and `targets`, or its own `libraries` from its `root_node`. When their tracks
move a model's bones, the tree goes on the entity that draws the model, with the player. The player Godot's
importer gives a model with animations is the model itself: the library is the model file and
the component goes on the entity that draws it, since a tree poses the model its own entity
draws, and the report says so. Godot drops a `-loop` or `_loop`, `-cycle` or `_cycle`, or a
`$loop` from a model's animation names; the file names each as the model does.

`active`, `deterministic`, `root_motion_track` (the model node it names), `root_motion_local`
and `audio_max_polyphony` carry over. A deterministic tree starts each value track from its key in the library's `RESET`
animation, or from zero (a 3D node's scale from one), as Godot's does, so a converted library
without one gets `RESET` keys there, as the report says. `parameters/` values that callers set (`request`, `blend_amount`,
`blend_position`, `transition_request`, a state machine's `conditions/`) become the component's
`parameters`, a `OneShot` request by name; what the tree keeps as it plays is left for it.

A node whose animation the libraries lack plays nothing in Godot, and a node with nothing
connected to one of its inputs is reported as invalid there; such a node goes, and the report
says so, with the nodes it fed in turn. `report.converted.animation_trees` counts the files
written.

## Particles

A `CPUParticles2D` keeps its settings in its component. A `GPUParticles2D` keeps the node's, and
its `ParticleProcessMaterial` becomes a [`.particles.json`](scene-format.md#process-materials)
file that its `process_material` names:

- Vectors lose their z: `direction = Vector3(0, -1, 0)` is `[0, -1]`, except
  `turbulence_noise_speed`, which moves 4D noise and keeps all three. `emission_shape` is named
  (`1` is `"sphere"`), and the rest keep their names and values.
- A `CurveTexture`'s curve becomes the `_curve`'s points, and a `GradientTexture1D`'s gradient the
  ramp's stops.
- A material with no `gravity` gets `[0, 98]`, as Godot gives a 3D one on a `GPUParticles2D`;
  with `particle_flag_disable_z` it keeps Godot's `[0, -9.8]`.
- The node's `CanvasItemMaterial` gives its particle animation: `particles_anim_h_frames`,
  `particles_anim_v_frames` and `particles_anim_loop` become `hframes`, `vframes` and
  `anim_loop`. Its `blend_mode` and `light_mode` are reported: write a `.material.json` for them.
- `seed` is kept only with `use_fixed_seed`, since Godot picks another at random otherwise.
- `collision_mode` is named (`1` is `"rigid"`, `2` `"hide_on_contact"`), `collision_friction`
  and `collision_bounce` are clamped to 0 to 1 as Godot's editor keeps them, and the node's
  `collision_base_size` is kept: particles [collide](scene-format.md#gpu-particle-collision)
  with `LightOccluder2D`s and tile occluders as Godot's do.
- `sub_emitter_mode` is named (`1` is `"constant"`, `2` `"at_end"`, `3` `"at_collision"`, `4`
  `"at_start"`) with its frequency, amounts and `sub_emitter_keep_velocity`, and the node's
  `sub_emitter` path becomes the entity it names: particles start particles in
  [sub-emitters](scene-format.md#sub-emitters) as Godot's do. A sub-emitter that can't take part
  (one naming itself, say) is reported and left out.
- The node's `trail_enabled`, `trail_lifetime`, `trail_sections` and
  `trail_section_subdivisions` are kept: particles draw [trails](scene-format.md#gpu-particle-trails)
  as Godot's do, on every renderer (Godot's Compatibility renderer has none).
- Points given as textures and rings that don't face the screen are reported: SlashEngine
  doesn't have them yet.
  `report.converted.process_materials` counts the files written.

### 3D particles

A `CPUParticles3D` keeps its settings in its component, with `emission_shape` and `draw_order`
named (`3` is `"box"`, `2` `"view_depth"`) and its curves, `scale_curve_x`, `_y` and `_z` among
them, and gradients as points. Its `mesh` converts as a `MeshInstance3D`'s: a primitive mesh
becomes the entity's component of the same name and a model file its `mesh`, and
`material_override`, else the mesh's own material, becomes its `StandardMaterial3D`, whose
`billboard_mode`, `billboard_keep_scale` and `particles_anim_*` turn each particle to face the
camera and play its frames as Godot's do. `visibility_aabb` only culls and is left out, and a
`material_overlay` is reported.

A `GPUParticles3D` keeps its settings in its component too, with `visibility_aabb` as
`visibility_aabb_position` and `visibility_aabb_size`, and `seed` only when `use_fixed_seed` is on,
since Godot picks one at random otherwise. Its `ParticleProcessMaterial` becomes a
`.particles.json` file read in 3D: 3D vectors, Godot's 3D default gravity (`[0, -9.8, 0]`),
the ring emission, flatness, directional velocity, scale over velocity, the particle flags,
`attractor_interaction_enabled` and the collision mode, and a `CurveXYZTexture`'s three curves as
`{"x", "y", "z"}` points. `draw_pass_1` converts as a `CPUParticles3D`'s `mesh` (a primitive
mesh becomes the entity's component, its material its `StandardMaterial3D` unless
`material_override` gives one), and later passes keep their model files; a primitive mesh on a
later pass, sub-emitters, trails, `draw_skin` and `material_overlay` are reported.

Attractors (`GPUParticlesAttractorSphere3D`, `Box3D` and `VectorField3D`) and colliders
(`GPUParticlesCollisionSphere3D`, `Box3D`, `SDF3D` and `HeightField3D`) keep Godot's fields. A
vector field's `texture` keeps its image, with `slices_horizontal` and `slices_vertical` from its
`.import` file's `slices/horizontal` and `slices/vertical`, as Godot's `Texture3D` importer cuts
it. An SDF's baked `texture` (an `.exr` file Godot's bake writes) is reported, to be baked again
with `particles.bake_sdf`. A height field's `resolution` above 1024 texels draws at 1024, which is
reported.

## 3D

Godot's 3D nodes keep their names and fields here, so most of a 3D scene converts as a 2D one
does. [examples/import-godot-3d](../../examples/import-godot-3d/) imports a courtyard.

- A node's `transform = Transform3D(...)` becomes its `Transform3D`'s `position`, `rotation` (in
  radians, in Godot's YXZ order) and `scale`, split as Godot's `Basis::get_euler` and
  `get_scale` split it: a mirrored basis gets a negative scale. `rotation_edit_mode` and
  `rotation_order`, which only change how Godot's inspector shows it, are left out.
- A `MeshInstance3D`'s `BoxMesh`, `SphereMesh`, `CylinderMesh`, `CapsuleMesh`, `PlaneMesh`,
  `QuadMesh`, `PrismMesh` or `TorusMesh` becomes the [component](scene-format.md#3d-nodes) of the
  same name with the mesh's fields. A mesh that is a model file (an `.obj` file Godot imports as a
  mesh) becomes `MeshInstance3D.mesh`, the file's path. Its `blend_shapes/<name>` properties
  become `MeshInstance3D.blend_shapes` ([blend shapes](scene-format.md#blend-shapes)).
- The material that wins in Godot becomes the entity's `StandardMaterial3D`: `material_override`,
  then `surface_material_override/0`, then the mesh's own `material`. `StandardMaterial3D` and
  `ORMMaterial3D` properties keep their names. `transparency` is named; depth pre-pass blends as
  alpha and is reported. An
  `ORMMaterial3D`'s `orm_texture` is its `roughness_texture` read from green and its
  `metallic_texture` read from blue.
- An instance of a `.glb`, `.gltf`, `.fbx` or `.blend` file, Godot's imported scene, becomes a
  `Transform3D` and a `MeshInstance3D` whose `mesh` is the file, which draws its nodes, meshes and
  materials as Godot imports them (see [models](scene-format.md#models)). The instance keeps the
  transform the scene gave it. The model's own nodes can't be changed from the scene, but for
  its `Skeleton3D` and what the scene adds under it ([skeletons](#skeletons)), so other
  editable children and nodes added under them are reported. A model's `.import` file with a
  `nodes/root_scale` or a `nodes/root_type` other than `Node3D` is reported too: scale the
  entities that draw it, or add the component to them.
- A `WorldEnvironment`'s `Environment` sets its `WorldEnvironment`'s fields of the same names,
  its `Sky`'s `radiance_size` is `sky_radiance_size` (`3` is `256`), and the sky's
  `ProceduralSkyMaterial`, `PhysicalSkyMaterial` or `PanoramaSkyMaterial` becomes the component
  of the same name on its entity.
- A `WorldEnvironment`'s `camera_attributes` and a `Camera3D`'s `attributes`, when they are a
  `CameraAttributesPractical`, become the component of the same name on its entity, depth of
  field included. A `CameraAttributesPhysical` is reported.
- A `GeometryInstance3D`'s `lod_bias` keeps its name, and its model's surfaces pick their
  [LODs](scene-format.md#mesh-lods) by it.
- A `GeometryInstance3D`'s `ignore_occlusion_culling` keeps its name. An `OccluderInstance3D`
  keeps its `bake_mask` and `bake_simplification_distance`, and its occluder becomes its
  [`shape`](scene-format.md#occlusion-culling): a `QuadOccluder3D`'s `size` is `[x, y, 1]`, and a
  `BoxOccluder3D`'s `size`, a `SphereOccluder3D`'s `radius`, a `PolygonOccluder3D`'s `polygon` and
  an `ArrayOccluder3D`'s `vertices` and `indices` keep their names. An occluder in the binary
  `.occ` file Godot's bake saves is reported; bake it again with
  [`occluder.bake`](commands.md#occluderbake).
- A `GeometryInstance3D`'s `gi_mode` and `gi_lightmap_texel_scale` and a light's
  `light_bake_mode`, `light_indirect_energy` and `light_size` keep their names (`gi_mode` `2` is
  `"dynamic"`), so [`lightmap.bake`](commands.md#lightmapbake) bakes the meshes and lights Godot
  would. A `LightmapGI` keeps its settings (`interior`, and `generate_probes_subdiv` from
  `"disabled"` to `"32"`, included), its `camera_attributes` become a
  `CameraAttributesPractical` on an entity of their own, and its `light_data`, Godot's own bake,
  is reported.
- A `VoxelGI` keeps its `subdiv` (`0` is `"64"`) and `size`, its `camera_attributes` become a
  `CameraAttributesPractical` on an entity of their own, and its `VoxelGIData` gives its
  `dynamic_range`, `energy`, `bias`, `normal_bias`, `propagation`, `use_two_bounces` and
  `interior`. The data's baked cells, in a `.tscn`, a `.tres` or the `.res` file Godot's bake
  saves, are written as a [`.voxellight.json`](scene-format.md#voxelgi) file beside it, the format
  `voxel_lighting.bake` writes, with the exposure of the VoxelGI's camera attributes they were baked
  at, so the VoxelGI lights as it did in Godot with no new bake. Data with no cells, or cells
  that don't make a VoxelGI's, is reported; bake it with
  [`voxel_lighting.bake`](commands.md#voxel_gibake).
- A `CollisionShape3D`'s `BoxShape3D`, `SphereShape3D`, `CapsuleShape3D`, `CylinderShape3D`,
  `ConvexPolygonShape3D`, `ConcavePolygonShape3D` (its `data` as `faces`) or
  `WorldBoundaryShape3D` becomes its `shape` and the fields it sets. A body's
  `physics_material_override` gives its `friction` and `bounce`, as a 2D body's does.

[examples/import-godot-level](../../examples/import-godot-level/) imports a fort built from these:

- CSG shapes keep their fields; `operation` is named (`2` is `"subtraction"`) and a shape's
  `material` is its `StandardMaterial3D`. A `CSGMesh3D`'s primitive mesh is the entity's, colored
  by the mesh's own material unless the shape has one, and a model file is its `mesh`; a
  `PlaneMesh` or `QuadMesh` encloses nothing and is reported. A `CSGPolygon3D`'s `path_node`
  names its path's entity. `snap` is left out, as Godot's Manifold CSG no longer snaps, and a
  `material_override`, which colors the whole result, is reported.
- A `Path3D`'s `Curve3D` (or a `Path2D`'s `Curve2D`) becomes its `points`, each with its
  `position`, `in` and `out` handles and, in 3D, `tilt`, and the curve's `bake_interval`, and in
  3D `closed` and `up_vector_enabled`.
- A `MeshLibrary` becomes a [`.blocks.json` file](scene-format.md#grid-maps): each
  `item/<id>/` an item named after its `name`, with `:` made `_` and a duplicate or missing one
  given its ID (`Floor_2`, `item_3`), its mesh, the mesh's material, `mesh_transform`,
  `mesh_cast_shadow`, `shapes` (placed by position and rotation; a scaled one is reported),
  `navigation_mesh` and its transform and `navigation_layers`. Previews are the editor's.
- A `GridMap`'s `data` is Godot's cells three numbers each: the cell's x and y as the two
  halves of the first, z in the second, the item and its orientation in the third. They become
  its floors of keys, a turned item keeping its orientation (`"Ramp:16"`), and cells of an item
  the library doesn't have are reported. Its `physics_material` gives `friction` and `bounce`.
- Joints keep Godot's parameters under the joint's own names: `angular_limit/upper` is a
  hinge's `angular_limit_upper`, `linear_limit/upper_distance` a slider's `linear_limit_upper`
  and `linear_limit_x/upper_distance` a 6DOF joint's `linear_x.limit_upper`. The softness,
  bias, relaxation and damping parameters and `solver_priority`, which Godot's Jolt physics
  ignores too, are reported.
- A `NavigationMesh` becomes a `.navmesh.json` file and a `NavigationPolygon` a `.navmesh2d.json`
  file with their polygons and baking settings, enums by name. Godot's navigation meshes bake
  only meshes by default, so `geometry_parsed_geometry_type` is written as `"mesh_instances"`
  unless it is set; a source geometry mode or group is reported, since a bake takes the
  region's entity and those under it.

### Skeletons

Godot's importer makes a `Skeleton3D` of a model's skins, and a scene that instances the model
can pose its bones and add skeleton modifiers, physical bones and bone attachments under it.
The importer works out the skeletons as Godot's `SkinTool` does: which nodes are bones, their
order (roots, then each bone's children, by their index in the file) and where each
`Skeleton3D` goes, so a property that names a bone by its index finds the model's node.
Godot keeps a file's `.` in bone names (`UpperArm.L`), where a model's nodes have `_`, as its
other node names do; tracks, filters and the properties below find the node either way.

- The `Skeleton3D`'s `bones/<n>/position`, `rotation` and `scale` become the entity's
  [`Skeleton3D`](scene-format.md#skeletons-and-model-animations) maps, by the bone's node, and
  `show_rest_only` carries over. A pose the model already has is left out. A bone the model's
  own animations move is reported rather than posed, since the pose would hold it still where
  Godot's animation moves it; changed bone names, parents, rests and disabled bones are
  reported too.
- `TwoBoneIK3D`, `FABRIK3D`, `CCDIK3D`, `JacobianIK3D`, `PhysicalBoneSimulator3D` and
  `BoneAttachment3D` under the `Skeleton3D` become entities with the component of the same name
  in the `Transform3D` children of the entity that draws the model, in Godot's order, so the
  modifiers run in it. Their `settings/<n>/` become `settings`: bones by name first, then by
  index, as Godot's modifiers find them; `target_node` and `pole_node` the entities they name;
  directions by name. A chain's `joints/<n>/` are its nth bone's, from the root down, keyed by
  the bone, and a `JointLimitationCone3D` is `limitation: "cone"` with its `angle`.
- A `PhysicalBone3D` keeps its body's fields. `body_offset` becomes `body_offset_position` and
  `body_offset_rotation`, and `joint_offset` the joint's rotation, its origin being the bone's
  whatever it says, as Godot's `_fix_joint_offset` makes it. Its `joint_constraints/` take
  Godot's degrees as radians; the softness, bias, relaxation, restitution, damping and `erp`
  parameters, and a slider's angular limits, which Godot's Jolt physics ignores, are reported
  when they differ from Godot's defaults. Physical bones right under the `Skeleton3D`, as Godot
  4.2 put them, give the model's entity the `PhysicalBoneSimulator3D` Godot 4.3 makes for them.
- A `BoneAttachment3D` follows the bone `bone_idx` names, or else `bone_name`, as Godot's does,
  with what hangs under it. With `use_external_skeleton`, its `external_skeleton` is the entity
  that draws the model the path goes into. `override_pose` is reported.

Modifiers anywhere but under a model's `Skeleton3D` do nothing in Godot, and are reported with
their components left out; other modifiers, such as `LookAtModifier3D` and `SkeletonIK3D`, are
reported as nodes in an imported model.
[examples/import-godot-skeleton](../../examples/import-godot-skeleton/) imports an arm that
reaches for a ball with a blade in its hand, and another that falls as a ragdoll.

### Terrains

Godot has no terrain node of its own; games use the HTerrain plugin (zylann.hterrain), and its
`HTerrain` node, a `Node3D` with the plugin's script, becomes an entity with SlashEngine's
[`HTerrain`](scene-format.md#heightmap-terrains), which follows the plugin. The plugin's
scripts are its nodes rather than the game's code, so they get no C++ skeleton.

- `_terrain_data` names the `data.hterrain` file that lists the terrain's maps. Its heights,
  `height.res` (a Godot `Image` of 32-bit floats, as the plugin saves them) or the 8-bit red,
  green and blue `height.png` of the plugin's first Godot 4 versions, become a 16-bit
  `.height.png` file beside it, named after its folder, whose `height_range` is the whole
  meters that hold every height. The first splat map and the color map are used as they are,
  holes included. The normal map, which SlashEngine works out from the heights, and the global
  albedo map, which it doesn't use, are left out.
- The texture set's `textures` (one image per texture) give each texture's `albedo_bump` and
  `normal_roughness`, as do the `ground/` textures of the plugin's older versions. The Classic4
  and Classic4Lite shaders' `shader_params/` give `uv_scale` (one per texture, or one for all),
  `colormap_opacity`, `depth_blending` and `specular`.
- `map_scale`, `centered`, `chunk_size`, `lod_scale`, `collision_enabled`, `collision_layer`,
  `collision_mask`, `render_layers` and `cast_shadow` carry over, and the physics material
  gives `friction` and `bounce`.
- Reported: other shaders (the terrain draws as Classic4), texture arrays, splat maps past the
  first, triplanar mapping, tile reduction, the global map's blend distances, a resolution
  HTerrain doesn't take, and detail layers: `HTerrainDetailLayer` nodes, the data's detail maps
  and `ambient_wind`.

[examples/import-godot-terrain](../../examples/import-godot-terrain/) imports a hill with rock
on its top.

## Project settings

| `project.godot` | `project.json` |
| --- | --- |
| `application/config/name` | `name` |
| `application/run/main_scene` | `main_scene`, the scene's `.scene.json`; with none, the first scene by path |
| `application/run/max_fps` | `max_fps` |
| `display/window/size/viewport_width`, `viewport_height` | `window.width`, `window.height` |
| `display/window/vsync/vsync_mode` | `window.vsync` |
| `display/display_server/driver.linuxbsd` | `window.linux_display_driver` when it is `wayland` |
| `physics/common/physics_ticks_per_second` | `tick_hz` |
| `physics/2d/default_gravity`, `default_gravity_vector`, `default_linear_damp`, `default_angular_damp` | `physics_2d` |
| `physics/2d/sleep_threshold_linear` | `physics_2d.sleep_velocity_threshold` |
| `physics/3d/default_gravity`, `default_gravity_vector`, `default_linear_damp`, `default_angular_damp` | `physics_3d` |
| `physics/jolt_physics_3d/simulation/areas_detect_static_bodies` | `physics_3d.zones_detect_static_bodies` |
| `physics/jolt_physics_3d/simulation/*`, `collisions/*` and `limits/*` | `physics_3d.<the same name>`, angles in radians as `project.godot` keeps them |
| `physics/jolt_physics_3d/motion_queries/recovery_iterations`, `recovery_amount`, `use_enhanced_internal_edge_removal` | `physics_3d.recovery_iterations`, `recovery_amount`, `motion_use_enhanced_internal_edge_removal` |
| `rendering/environment/defaults/default_clear_color` | `rendering.clear_color` |
| `rendering/textures/canvas_textures/default_texture_filter` | `rendering.texture_filter`: `nearest` for 0 and 3 (Nearest, Nearest Mipmap), `linear` for 1 and 2 (Linear, Linear Mipmap) |
| `rendering/renderer/rendering_method` | `rendering.renderer` `compatibility` and `rendering.driver` `opengl` when it is `gl_compatibility`, or `opengl_es` when `rendering/gl_compatibility/driver` is `opengl3_es`; Forward+ and Mobile draw as `forward_plus` |
| `rendering/rendering_device/fallback_to_opengl3` | `rendering.fallback_to_opengl` |
| `rendering/camera/depth_of_field/*` | `rendering.depth_of_field`: `bokeh_shape`, `bokeh_quality` and `jitter` |
| `rendering/environment/ssao/quality`, `half_size`, `adaptive_target`, `blur_passes`, `fadeout_from`, `fadeout_to` | `rendering.ssao` |
| `rendering/environment/screen_space_reflection/half_size` | `rendering.ssr` |
| `rendering/environment/volumetric_fog/volume_size`, `volume_depth`, `use_filter` | `rendering.volumetric_fog` |
| `rendering/reflections/reflection_atlas/reflection_size`, `reflection_count` | `rendering.reflections.probe_size` and `probe_count`; a size that isn't a power of two from 32 to 2048 is reported |
| `rendering/reflections/sky_reflections/ggx_samples` | `rendering.reflections.sky_samples`, held to 1 to 32 |
| `rendering/lightmapping/bake_quality/*`, `bake_performance/max_rays_per_pass`, `max_rays_per_probe_pass`, `region_size`, `probe_capture/update_speed` | `rendering.lightmaps` |
| `rendering/textures/decals/filter` | `rendering.textures.decals.filter`: `0` is `"nearest"`, `1` `"linear"` and so on to `5`, `"linear_mipmaps_anisotropic"` |
| `rendering/global_illumination/voxel_gi/quality` | `rendering.voxel_lighting.quality`: `0` is `"low"`, `1` is `"high"` |
| `rendering/global_illumination/sdfgi/probe_ray_count`, `frames_to_converge`, `frames_to_update_lights` | `rendering.field_lighting`'s settings of the same names, Godot's enum indices made the numbers they stand for |
| `rendering/anti_aliasing/quality/use_taa` | `rendering.anti_aliasing.taa` |
| `rendering/mesh_lod/lod_change/threshold_pixels` | `rendering.lod.threshold_pixels` |
| `rendering/occlusion_culling/use_occlusion_culling`, `occlusion_rays_per_thread`, `jitter_projection` | `rendering.occlusion_culling`: `enabled`, `rays_per_thread` and `jitter_projection` |
| `rendering/scaling_3d/mode`, `scale`, `fsr_sharpness` (as `sharpness`) | `rendering.scaling`: `bilinear`, `fsr`, `fsr2`, `metalfx_spatial` or `metalfx_temporal`, by Godot's mode number |
| `gui/theme/custom` | `ui.theme`, the theme's `.theme.json` file |
| `gui/timers/tooltip_delay_sec`, `text_edit_idle_detect_sec`, `incremental_search_max_interval_msec`, `button_shortcut_feedback_highlight_time` | `ui.tooltip_delay_seconds`, `text_edit_merge_seconds`, `type_search_ms` and `shortcut_flash_seconds` |
| `gui/common/text_edit_undo_stack_max_size` | `ui.text_edit_undo_limit` |
| `audio/buses/default_bus_layout` | `audio.bus_layout`, the layout's `.bus_layout.json` file |
| `audio/driver/mix_rate`, `audio/driver/output_latency` | `audio.mix_rate`, `audio.output_latency` |
| `audio/general/2d_panning_strength` | `audio.panning_strength_2d` |
| `audio/general/3d_panning_strength` | `audio.panning_strength_3d` |
| `audio/buses/channel_disable_threshold_db`, `channel_disable_time` | `audio.silence_threshold_db` and `silence_seconds`, held to -80 to 0 dB and 0 to 5 seconds |
| `audio/driver/enable_input` | `audio.input_enabled` |
| `xr/openxr/enabled`, `form_factor`, `view_configuration`, `reference_space`, `environment_blend_mode` | `xr.openxr`'s fields of the same names |
| `xr/shaders/enabled` | `xr.shaders.enabled` |
| `[input]` | `input` |
| `internationalization/locale/translations` | `localization.translations`: `.po` and `.mo` files as they are, and a CSV file once for the `.translation` files Godot compiled it into (by its `.import` file, else by name); a compiled one with no CSV source, a file that isn't there and a CSV `delimiter` other than commas are reported |
| `internationalization/locale/fallback`, `locale/test` | `localization.fallback`, `test` |
| `internationalization/pseudolocalization/*` | `localization.pseudo`: `use_pseudolocalization` as `enabled`, the rest by the same names |
| `internationalization/rendering/root_node_layout_direction` | `localization.layout_direction`: `0` is `"application_locale"`, `1` `"ltr"`, `2` `"rtl"`, `3` `"system_locale"` |
| `internationalization/rendering/force_right_to_left_layout_direction` | `localization.force_right_to_left` |

Each input action keeps its deadzone and its keys (`physical_keycode` as `physical_key`,
`keycode` as `key`, by Godot's key names, with modifiers), mouse buttons, gamepad buttons and
gamepad axes. Touch, gesture, MIDI and shortcut events are reported.

## Scripts

Each `.gd` or `.cs` file becomes a task in `storyboard/work.json`, such as
`task/port-player`, linked to the script and the scenes that use it, with what the script
extends, its class name, exported variables, signals and functions. Autoloads get tasks too.
The original scripts stay in the project for the agent to read while it writes the C++.

Each `.gd` and `.cs` file also becomes a C++ skeleton for the agent to fill in, in the folder of
`project.json`'s gameplay sources (`src`, added to the sources when the project has none):

| File | What it holds |
| --- | --- |
| `src/imported/<name>.cpp` | The script's constants and enums; its variables as a component named after its `class_name` (or file; a C# script's class); an `emit_<signal>` helper per signal, which emits a world event with the signal's arguments as its data; a stub per function, with the GDScript or C# in comments; the system calling them; and `imported::register_<name>` |
| `src/imported/scripts.cpp` | `imported::register_scripts`, which registers every skeleton's component and system |
| `src/game.cpp` | The game module calling it, written only when the project's code has none (`src/imported/module.cpp` when `src/game.cpp` is taken) |

Scenes give each entity whose node has the script that component, with the values the node gave
its exported variables: node paths become the IDs of the entities they name, and an instance's
component holds only what its scene's file doesn't. Until the code is built, the component is a
stand-in that keeps those values, so the scenes open, change and save as they are.

| GDScript | C++ |
| --- | --- |
| `int`, `float`, `bool`, `String`, `StringName` | `int`, `float`, `bool`, `std::string` |
| `Vector2`, `Vector2i`, `Vector3`, `Vector4`, `Color`, `Rect2`, `Quaternion` | `slash::Vec2`, `Vec2i`, `Vec3`, `Vec4` (`Color` and `Rect2` too), `Quat` |
| Node types (`Node2D`, a `class_name` of the game's) and `NodePath` | `entt::entity`, the entity the scene's path names |
| Resource types (`Texture2D`, `PackedScene`, `AudioStream`...) | `std::string`, the converted file's path |
| `Array[T]`, packed arrays, `Dictionary[String, T]` | `std::vector`, `std::map<std::string, T>` |
| `Array`, `Dictionary`, enums, anything else | `slash::json::Value`; enums `int` |

Untyped variables take their value's type. Values translate when they are literals, constants,
enum values, `Vector2(...)`, `Color(...)`, `Color("#rrggbb")`, named colors or `preload()`;
others stay a comment. `@export_range` sets the field's range and `##` comments its doc.

The system calls the stubs when Godot would call the functions: `_init`, `_enter_tree` and
`_ready` for each entity made since the last tick (`entity.created` in `World::events()`),
`_physics_process` and `_process` once a tick with the tick's seconds, `_input` and the other
input functions for each input event, and a method a scene connects a signal to when that
signal's event comes from the connected entity. `_exit_tree`, `_draw` and Godot's other calls
are stubs nothing calls yet. `@onready` variables, setters and getters, static variables and
inner classes are listed at the top of the skeleton instead.

A C# script reads the same way: its class's `[Export]` fields and properties are the exported
variables (scenes set them by their C# names), `[Export(PropertyHint.Range, "0,10")]` sets a
range, `///` comments are docs, `[Signal]` delegates are signals (`HitEventHandler` is `Hit`, as
Godot names it), `_Ready` and Godot's other overrides are called as their GDScript names are,
and other fields and properties are its state. C# types map as GDScript's do, with `long`,
`double`, `List<T>` and arrays too. Static fields, nested types, operators, indexers and `async`
methods are listed at the top.

Importing again leaves a skeleton that exists as it is, its component taking scene values for
the fields it still has, and rewrites `scripts.cpp`. When the project's own game module doesn't
call `imported::register_scripts`, the report says so.
`examples/import-godot-scripts` imports a script, fills in its skeleton and runs it.

`import/godot.json` holds what the port needs that the scenes don't: for each script, the
entities that use it and the values their nodes gave its exported variables; the signal
connections to its methods, by entity; and the project's autoloads and groups.

```json
{
  "scripts": {
    "godot/player.gd": {
      "task": "task/port-player",
      "used_by": [{"entity": "player", "scene": "godot/main.scene.json", "values": {"speed": 150.0}}]
    }
  },
  "scenes": {
    "main.tscn": {
      "entities": {".": "main", "Player": "player", "Player/Camera2D": "player/camera2d"},
      "connections": [{"from": "coin", "method": "_on_coin_body_entered", "signal": "body_entered", "to": "main"}],
      "unconverted": {"timer": {"type": "Timer", "values": {"wait_time": 30.0}}}
    }
  }
}
```

## Not converted yet

The report lists each of these once per kind, with how many, where it was first seen and up to
eight other places (`also`).

| What | Why, and when |
| --- | --- |
| A `Skeleton3D` a scene builds itself, and what is under it | Not converted yet; a model's skeleton converts with the instance of the model file |
| `LookAtModifier3D`, `SkeletonIK3D`, `SpringBoneSimulator3D` and the other skeleton modifiers SlashEngine hasn't | Turn the bones from gameplay code, or with a modifier SlashEngine has |
| A state machine transition's `advance_expression` that calls a method or reads a member, `AnimationNodeExtension` and `AnimationNodeOutput` subclasses, and a tree's manual `callback_mode_process` | Set a variable from gameplay code and read it; the tree plays every tick |
| `blend_shape` tracks, 3D tracks on the bones of a `Skeleton3D` in a scene, and compressed animations | Models have no blend shapes yet, and scenes' own skeletons don't convert yet; turn off an animation's compression in Godot |
| A model's own nodes changed from a scene (editable children), but for its `Skeleton3D`'s bone poses, and its `.import` file's root scale and root type | The model draws as its file has it; place, scale and add components to the entity that draws it |
| `ArrayMesh` resources, the meshes Godot saves from imported models | Export the mesh as a glTF file |
| A CSG root's `material_override`, a mesh library item's shape scale | Give each shape its material; set the shape's size |
| Joint softness, bias, relaxation and damping, and `solver_priority` | Godot's Jolt physics, which SlashEngine follows, ignores them |
| Surface overrides past surface 0, `material_overlay` and a material's `next_pass` | An entity draws its mesh with one material |
| `ShaderMaterial` on a 3D mesh or a sky | A game's own 3D shaders aren't supported yet |
| `HeightMapShape3D` | Use an [`HTerrain`](scene-format.md#heightmap-terrains), whose height field collides |
| The HTerrain plugin's detail layers (`HTerrainDetailLayer`), texture arrays, splat maps past the first, triplanar mapping and tile reduction | Grass and other details aren't supported yet; a terrain mixes four textures by one splat map |
| `GPUParticles3D`'s sub-emitters, trails, `draw_skin`, `material_overlay` and primitive meshes on passes after the first | 3D particles have no sub-emitters or trails yet; export a later pass's mesh as a glTF file |
| A `GPUParticlesCollisionSDF3D`'s baked texture, and a height field's resolution above 1024 | Bake the SDF again with `particles.bake_sdf`; height fields draw at most 1024 texels across |
| Other 3D nodes with no SlashEngine component | Not supported yet; their entities keep their place in the tree |
| The capture update mode and blend times | A capture track plays as continuous, and animations switch without blending |
| Tracks on a control's `position` or `size` | Animate its offsets instead |
| Animation libraries no `AnimationPlayer` plays | A track's fields depend on the node it animates |
| Custom data of other types, and tiles' constant velocities | Custom data holds the types listed above; move a layer rather than give its tiles a velocity |
| Tiles' other properties, such as `z_index` and `y_sort_origin`, a base tile's flips and `modulate`, and scene collection sources | Tiles keep their texture origin, collision, occluders and custom data, and alternatives their flips and color too; place scenes as entities |
| Y-sorting tile map layers | Layers draw in order, by `z_index` |
| `gui/theme/custom_font` | Set `default_font` in the project's theme |
| Audio effects with no SlashEngine equivalent, such as the deprecated `AudioEffectLimiter` | Left out of the bus, which keeps its other effects |
| Timers and other gameplay nodes | Gameplay code: their values are kept in the report |
| `display/window/stretch/mode` | Stretching isn't supported yet |
| Shaders (`.gdshader`) and `ShaderMaterial` | A game's own shaders are on the roadmap; canvas materials are `.material.json` graphs |
| SVG and WebP textures | Textures are PNG, JPEG or BMP files |
| COLLADA (`.dae`) and other model formats | Models are glTF, OBJ, FBX or `.blend` files; export it as glTF |
