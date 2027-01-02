# Scene format

Scenes are `.scene.json` files and prefabs are `.prefab.json` files. This page describes format
version 1. The authoritative schemas are generated from the registered components and printed by
`slash-cli schema scene` and `slash-cli schema prefab` (or the `schema.get` command with
`{"kind": "scene"}`, or the MCP resource `slash://schema/scene`), so they always match the engine
you are running.

Status: current · Updated: 2026-12-20

Parts of this area are ported from [Godot Engine](https://godotengine.org) (MIT); see [THIRD_PARTY.md](../../THIRD_PARTY.md).

## Shape

```json
{
  "entities": {
    "camera": {
      "components": {
        "Transform3D": {
          "position": [0.0, 2.0, -5.0]
        }
      }
    },
    "player": {
      "components": {
        "Transform2D": {
          "position": [64.0, 32.0],
          "rotation": 0.5
        }
      }
    },
    "spawn_point": {}
  },
  "format": 1
}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `entities` | Yes | Entities keyed by stable ID |
| `root` | No | The entity an instance of this scene becomes (see [Instanced scenes](#instanced-scenes)) |
| `entities.<id>` | | An object, or `null` to leave out an entity an instanced scene brings |
| `entities.<id>.extends` | No | A `.prefab.json` file, or a `.scene.json` file with a `root`, the entity starts from (see [Prefabs](#prefabs)) |
| `entities.<id>.components` | No | Components keyed by type name. Left out, the entity has none, or its prefab's |
| `entities.<id>.components.<Type>` | No | The component's fields, or `null` to remove a component the prefab has |
| `entities.<id>.components.<Type>.<field>` | No | A field value. Left out, the field keeps its default, or its prefab's value |

No other keys are allowed at any level: an unknown key is an error, with a "did you mean"
suggestion when it is close to a valid one.

## IDs

Entity IDs are 1 to 64 characters from `A-Z`, `a-z`, `0-9`, `_` and `-`, such as `player` or
`enemy_03`. They are stable: saving, loading and undo keep them, and commands refer to entities by
them. The entities an [instanced scene](#instanced-scenes) brings have IDs under the instance's,
joined with `/`, such as `hero/sprite` or `hero/gun/muzzle`, up to 255 characters.

## Field values

| C++ field type | JSON | Example |
| --- | --- | --- |
| `bool` | boolean | `true` |
| Integers | integer | `3` |
| `float`, `double` | number | `0.5` |
| `std::string` | string | `"door"` |
| `Vec2`, `Vec3`, `Vec4` | array of 2, 3 or 4 numbers | `[64.0, 32.0]` |
| `Vec2i` | array of 2 integers | `[-3, 2]` |
| `Quat` | array `[x, y, z, w]` | `[0.0, 0.0, 0.0, 1.0]` |
| Reference to another entity | that entity's ID, or `null` | `"player"` |
| `std::vector<T>` | array of `T` | `[1, 2, 3]` |
| `std::map<std::string, T>` | object of `T` by name, replaced whole when set | `{"flash": 1}` |
| `json::Value` | any JSON value | `[1, 0, 0]` |
| Struct declared with `SLASH_REFLECT` | object of its fields | `{"r": 1.0, "g": 0.5}` |

A reference must name an entity that exists in the same scene.

## Built-in components

| Component | Field | Type | Default | Meaning |
| --- | --- | --- | --- | --- |
| `Transform2D` | `position` | `Vec2` | `[0, 0]` | Position in pixels, as [x, y], in its [parent's](#parent-transforms) space; y points down |
| | `rotation` | `float` | `0` | Rotation in radians; positive turns clockwise |
| | `scale` | `Vec2` | `[1, 1]` | Scale factor on each axis |
| | `skew` | `float` | `0` | Radians its y axis leans from square to its x axis, -1.569 to 1.569 (under 89.9 degrees) |
| | `top_level` | `bool` | `false` | Placed in the world rather than its parent's space, and drawn after the rest without its parent's tint or `sort_order` ([parent transforms](#parent-transforms)) |
| | `children` | Array of entity references | `[]` | Entities with a `Transform2D` placed in its space, in drawing order; each has one parent ([parent transforms](#parent-transforms)) |
| `Transform3D` | `position` | `Vec3` | `[0, 0, 0]` | Position in meters, as [x, y, z], in its parent's space; y points up ([3D nodes](#3d-nodes)) |
| | `rotation` | `Vec3` | `[0, 0, 0]` | Radians about x, y and z, turned z first, then x, then y |
| | `scale` | `Vec3` | `[1, 1, 1]` | Scale factor on each axis |
| | `visible` | `bool` | `true` | `false` hides it and every entity under it |
| | `top_level` | `bool` | `false` | Placed in the world rather than its parent's space; a hidden parent still hides it |
| | `children` | Array of entity references | `[]` | Entities with a `Transform3D` placed in its space; each has one parent |
| `StoryRef` | `ids` | `std::vector<std::string>` | `[]` | The [storyboard](storyboard-format.md) entries this entity stands for, e.g. `["character/mira"]` |
| `Sprite2D` | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file, or of an [Aseprite file](assets.md#aseprite-files) (its sheet, a layer's or a slice); `""` draws nothing |
| | `centered` | `bool` | `true` | Center the texture on the position; `false` puts its top left corner there |
| | `offset` | `Vec2` | `[0, 0]` | Moves the texture from the position, in pixels |
| | `flip_h`, `flip_v` | `bool` | `false` | Mirror the texture left to right, or top to bottom, in place |
| | `hframes`, `vframes` | `int` | `1` | Columns and rows of frames in a sprite sheet, 1 to 16384 |
| | `frame` | `int` | `0` | The sheet's frame to draw, counted along rows from 0 |
| | `region` | `Vec4` | `[0, 0, 0, 0]` | Part of the texture to use, as [x, y, width, height] in pixels, before splitting it into frames; a zero size uses the whole texture |
| | `modulate` | `Vec4` | `[1, 1, 1, 1]` | Color the texture and its children are multiplied by, as [r, g, b, a] from 0 to 1 |
| | `z_index` | `int` | `0` | Higher draws on top, -4096 to 4096, added to its parents'; equal values draw in tree order: the roots in the order the entities were made, each followed by its children |
| | `sort_order_relative` | `bool` | `true` | Add `z_index` to its parents'; `false` makes it the whole of it |
| | `visible` | `bool` | `true` | Draw it and its children |
| | `texture_filter` | `std::string` | `"inherit"` | `"linear"`, `"nearest"` (sharp pixel art) or `"inherit"`, which uses the project's `rendering.texture_filter` |
| | `material` | `std::string` | `""` | Project path of a [`.material.json`](#materials) file, which colors the sprite's pixels; `""` draws the texture as it is |
| | `material_params` | `std::map<std::string, json::Value>` | `{}` | Values for the material's params by name, replacing their defaults, e.g. `{"flash": 1}` |
| | `light_mask` | `int` | `1` | [Lit](#2d-lights) by lights whose `lit_layers` shares a bit, 0 to 1048575 |
| | `normal_texture` | `std::string` | `""` | Project path of a normal map laid out as the texture: OpenGL style, green up, blue toward the viewer. Lights need a `height` to show it |
| | `specular_texture` | `std::string` | `""` | Project path of a specular map laid out as the texture: highlight color and, in alpha, shininess. Needs a `normal_texture` |
| | `specular_color` | `Vec4` | `[1, 1, 1, 1]` | Multiplies the specular map's color |
| | `specular_shininess` | `float` | `1` | Multiplies the specular map's shininess, 0 to 1 |
| `Flipbook2D` | `sprite_frames` | `std::string` | `""` | Project path of a [`.frames.json`](#sprite-frames) file, or of an [Aseprite file](assets.md#aseprite-files), whose tags are its animations |
| | `animation` | `std::string` | `"default"` | Name of the animation to play |
| | `playing` | `bool` | `true` | Advance the animation each tick |
| | `speed_scale` | `float` | `1` | Multiplies the animation's frames per second; negative plays backwards |
| | `frame` | `int` | `0` | The animation's current frame, from 0 |
| | `frame_progress` | `float` | `0` | How far through the current frame, from 0 to 1 |
| `Animator` | `library` | `std::string` | `""` | Project path of a [`.anim.json`](#animations) file, or of a model whose [animations](#skeletons-and-model-animations) it plays |
| | `animation` | `std::string` | `""` | Name of the animation to play; `""` plays nothing |
| | `playing` | `bool` | `true` | Advance the animation each tick |
| | `speed_scale` | `float` | `1` | Multiplies the playback speed; negative plays backwards |
| | `time` | `double` | `0` | Seconds into the animation, from 0 to its length |
| | `backwards` | `bool` | `false` | Play toward the start; pingpong loops flip it at each end |
| | `targets` | `std::map<std::string, entt::entity>` | `{}` | The entity each track [`target`](#animations) names, by name; `null` leaves that target's tracks unplayed |
| | `audio_max_polyphony` | `int` | `32` | How many streams its [audio tracks](#cinematics) play at once on each audio player, 1 to 128; a start past it is dropped, and a new value takes once nothing plays on that player's track voice |
| `AnimationGraph` | `root` | `std::string` | `""` | Project path of a [`.animtree.json`](#animation-trees) file |
| | `libraries` | `std::map<std::string, std::string>` | `{}` | Its animation libraries by name: `.anim.json` files or models. The tree names the animations of the library `""` by themselves, others' as `"library/animation"` |
| | `targets` | `std::map<std::string, entt::entity>` | `{}` | The entity each track `target` names, by name |
| | `active` | `bool` | `true` | Play the tree each tick; turning it off clears `state`, so it starts over |
| | `deterministic` | `bool` | `true` | Tracks no animation plays go back to their `RESET` values; off, each track's weights are scaled to add up to 1 and unplayed tracks stay |
| | `root_motion_track` | `std::string` | `""` | A model node whose motion is reported in `root_motion_*` instead of posed |
| | `root_motion_local` | `bool` | `false` | Report `root_motion_position` in the node's own frame |
| | `audio_max_polyphony` | `int` | `32` | As `Animator`'s |
| | `parameters` | `json::Object` | `{}` | Values for the tree's parameters, as `"speed/blend_amount"` or `"shot/request"`; requests go back to their defaults once the tree acts on them |
| | `state` | `json::Object` | `{}` | What the tree keeps as it plays (times, fades, the current input); set by the tree, and empty starts it over |
| | `playing` | `std::vector<TreeAnimation>` | `[]` | The animations the last tick played: `animation`, `time`, `weight` and `node_weights` (filtered model nodes). Set by the tree |
| | `invalid` | `std::string` | `""` | Why the last tick played nothing; `""` when it played |
| | `root_motion_position`, `root_motion_rotation`, `root_motion_scale` | `Vec3`, `Quat`, `Vec3` | zero, identity, zero | How the root motion track moved, turned and scaled in the last tick |
| | `root_motion_position_accumulator`, `root_motion_rotation_accumulator`, `root_motion_scale_accumulator` | `Vec3`, `Quat`, `Vec3` | zero, identity, one | Where the animations put the root motion track |
| `MotionMatcher3D` | `library` | `std::string` | `""` | A model file whose animations it plays by [motion matching](animation.md#motion-matching); they need the root's motion in them |
| | `animations` | `std::vector<std::string>` | `[]` | The animations it picks from; empty for all |
| | `root` | `std::string` | `""` | The node that carries the motion along the ground, facing its +z: its path is matched, and it stays at rest |
| | `bones` | `std::vector<std::string>` | `[]` | Nodes whose places and speeds in the root's space match poses, such as feet and hips |
| | `trajectory_times` | `std::vector<float>` | `[0.2, 0.4, 0.6]` | Seconds ahead where the root's place and facing are matched |
| | `pose_weight`, `trajectory_weight` | `float` | `1` | How much the pose and the path count; at 1 and 1 they count alike |
| | `velocity` | `Vec3` | `[0, 0, 0]` | The motion the game asks for, meters a second in the entity's space; y is left out |
| | `facing` | `Vec3` | `[0, 0, 0]` | The way the game asks it to face; zero faces the way of `velocity`, or keeps its way standing |
| | `search_interval` | `float` | `0.1` | Seconds between searches; 0 searches every tick |
| | `blend_time` | `float` | `0.2` | Seconds a change of animation blends over |
| | `active` | `bool` | `true` | Search and play each tick |
| | `animation`, `time` | `std::string`, `double` | `""`, `0` | What it plays and how far in. Set as it plays |
| | `previous`, `previous_time`, `blend` | `std::string`, `double`, `float` | `""`, `0`, `1` | The animation it blends from, how far in, and how far the blend is. Set as it plays |
| | `since_search`, `cost` | `float` | `0` | Seconds since the last search, and how far its match was from what was asked (0 is exact). Set as it plays |
| | `root_motion_position`, `root_motion_rotation` | `Vec3`, `Quat` | zero, identity | How the root moved and turned in the last tick, in the entity's space |
| | `invalid` | `std::string` | `""` | Why it plays nothing, as a library that doesn't load or a root it hasn't; `""` when it plays |
| `TileLayer2D` | `tile_set` | `std::string` | `""` | Project path of a [`.tileset.json`](#tile-sets) file |
| | `origin` | `Vec2i` | `[0, 0]` | The cell the first key of the first row stands for, as [column, row] |
| | `legend` | `std::map<std::string, std::string>` | `{}` | The tile each key in `rows` stands for, by name or as `"source:column,row"`, then `:<alternative>` and `:<turns>` if any ([turned cells](#alternative-tiles-and-turned-cells)) |
| | `rows` | `std::vector<std::string>` | `[]` | The [cells](#tile-map-layers), one string of keys per row from `origin` rightward; `.` is an empty cell |
| | `z_index` | `int` | `0` | Higher draws on top, -4096 to 4096, added to its parents'; layers and sprites draw in one order |
| | `sort_order_relative` | `bool` | `true` | As `Sprite2D`'s |
| | `visible` | `bool` | `true` | Draw it and its children |
| | `modulate` | `Vec4` | `[1, 1, 1, 1]` | Color every tile and its children are multiplied by, as [r, g, b, a] from 0 to 1 |
| | `texture_filter` | `std::string` | `"inherit"` | `"linear"`, `"nearest"` (sharp pixel art) or `"inherit"`, which uses the project's `rendering.texture_filter` |
| | `light_mask` | `int` | `1` | [Lit](#2d-lights) by lights whose `lit_layers` shares a bit |
| | `collision_enabled` | `bool` | `true` | Its tiles' [collision polygons](#tile-collision) make it a static body in 2D physics |
| | `occlusion_enabled` | `bool` | `true` | Its tiles' [occluders](#tile-occluders-and-custom-data) cast shadows |
| | `navigation_enabled` | `bool` | `true` | Each cell is a [region](#tile-navigation) of the 2D navigation map in its tile's navigation polygons |
| `PointLight2D` | `enabled` | `bool` | `true` | Shine |
| | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file whose color and alpha shape the light; `""` is a soft round light 256 pixels across |
| | `texture_scale` | `float` | `1` | Scales the texture |
| | `offset` | `Vec2` | `[0, 0]` | Moves the texture from the light, in pixels |
| | `texture_scroll` | `Vec2` | `[0, 0]` | Scrolls the texture by this much of its size a second, wrapping, in whole texels, as a 3D light's `light_projector_scroll`. SlashEngine's own |
| | `color` | `Vec4` | `[1, 1, 1, 1]` | The light's color, as [r, g, b, a] from 0 to 1 |
| | `energy` | `float` | `1` | Multiplies the color |
| | `temperature` | `float` | `0` | Kelvin, 1000 to 20000, tinting the color as a black body that hot glows (1900 a candle, 6500 daylight, 12000 a blue sky); `0` leaves the color as it is |
| | `blend_mode` | `std::string` | `"add"` | How the light changes what it lights: `add` brightens, `sub` darkens and `mix` blends toward its color |
| | `height` | `float` | `0` | Pixels above the plane, for normal maps: at 0 it lights them only from the side |
| | `range_z_min`, `range_z_max` | `int` | `-1024`, `1024` | Lights sprites and layers whose `z_index` is in this range |
| | `range_layer_min`, `range_layer_max` | `int` | `0`, `0` | Lights the [canvases](#canvas-layers-and-parallax) whose layer is in this range, from -512 to 512: the world is layer 0, a `ScreenLayer` its `layer` |
| | `lit_layers` | `int` | `1` | Lights sprites and layers whose `light_mask` shares a bit |
| | `shadow_enabled` | `bool` | `false` | `Occluder2D` polygons and tiles' [occluders](#tile-occluders-and-custom-data) cast shadows from it |
| | `shadow_color` | `Vec4` | `[0, 0, 0, 0]` | What shadowed pixels get instead of the light; alpha is times the light's |
| | `shadow_filter` | `std::string` | `"none"` | Shadow edges: hard (`none`), or softened over 5 or 13 samples (`pcf5`, `pcf13`) |
| | `shadow_filter_smooth` | `float` | `0` | Spreads the filter's samples further apart |
| | `shadow_layers` | `int` | `1` | Occluders whose `light_layers`, or tiles' occlusion layer's `light_mask`, shares a bit cast shadows |
| `SunLight2D` | `enabled`, `color`, `energy`, `temperature`, `blend_mode` | | | As `PointLight2D`'s. It lights everything, down the screen turned by its `Transform2D` rotation |
| | `height` | `float` | `0` | For normal maps: from 0, along the plane, to 1, straight down onto it |
| | `max_distance` | `float` | `10000` | How far shadows reach past their occluders, in pixels |
| | `range_*`, `shadow_*` | | | As `PointLight2D`'s |
| `Occluder2D` | `polygon` | `std::vector<Vec2>` | `[]` | Points as [x, y] in pixels, placed by the entity's `Transform2D` |
| | `closed` | `bool` | `true` | Join the last point to the first |
| | `cull_mode` | `std::string` | `"disabled"` | `clockwise` or `counter_clockwise` leaves out edges that run that way around the light, as seen on screen |
| | `sdf_collision` | `bool` | `true` | [GPU particles](#gpu-particle-collision) whose process material has a `collision_mode` collide with it |
| | `light_layers` | `int` | `1` | Casts shadows from lights whose `shadow_layers` shares a bit |
| `AmbientTint2D` | `color` | `Vec4` | `[1, 1, 1, 1]` | Tints everything lit in its canvas (the world's, or the `ScreenLayer`'s that holds it): the light it has where no light reaches. One per canvas |
| `Reflection2D` | `size` | `Vec2` | `[128, 64]` | A 2D reflection, SlashEngine's own: a rect from the entity's `Transform2D`, this far across and down, whose top edge is a mirror line. What its canvas drew before it (by `z_index`, then drawing order) shows upside down below the line, lit where it is in the world; draws of a `GpuEmitter2D` are left out. Water, mirrors and polished floors |
| | `tint` | `Vec4` | `[1, 1, 1, 1]` | Multiplies the reflection, with its parents' `modulate` |
| | `opacity` | `float` | `0.6` | How much of the reflection shows at the line, from 0 to 1 |
| | `fade` | `float` | `1` | How much of that it loses by the bottom: 0 none, 1 all of it |
| | `ripple_amplitude` | `float` | `0` | Pixels the reflection shifts sideways at most, in waves down the rect; 0 keeps it still |
| | `ripple_wavelength` | `float` | `16` | Pixels down the rect from one wave to the next |
| | `ripple_speed` | `float` | `1` | Waves a second that pass down the rect, by the frame's time |
| | `z_index`, `sort_order_relative`, `visible` | | | As `Sprite2D`'s |
| `Camera2D` | `enabled` | `bool` | `true` | Can be the [current camera](#2d-camera): the first enabled one in drawing order |
| | `anchor_mode` | `std::string` | `"drag_center"` | `drag_center` puts the middle of the screen at the camera; `fixed_top_left` its top left corner |
| | `ignore_rotation` | `bool` | `true` | Keep the view upright when the camera's `Transform2D` turns |
| | `offset` | `Vec2` | `[0, 0]` | Moves the view, in pixels |
| | `zoom` | `Vec2` | `[1, 1]` | `[2, 2]` shows things twice as big; 0 counts as 1 |
| | `limit_enabled` | `bool` | `true` | Keep the view inside the limits |
| | `limit_left`, `limit_top`, `limit_right`, `limit_bottom` | `int` | `-10000000`, `-10000000`, `10000000`, `10000000` | Edges of the world the view stays inside, in pixels |
| | `limit_smoothed` | `bool` | `false` | With position smoothing, glide to the limits instead of stopping at them |
| | `position_smoothing_enabled` | `bool` | `false` | Glide after the entity instead of moving with it |
| | `position_smoothing_speed` | `float` | `5` | Each tick the view closes this times the tick's seconds of the gap, clamped to at most the whole gap |
| | `rotation_smoothing_enabled` | `bool` | `false` | Turn smoothly with the entity, when not ignoring rotation |
| | `rotation_smoothing_speed` | `float` | `5` | Each tick the view turns this times the tick's seconds of the way, clamped to at most the whole way |
| | `drag_horizontal_enabled`, `drag_vertical_enabled` | `bool` | `false` | Follow the entity across, or up and down, only when it leaves the drag margins |
| | `drag_horizontal_offset`, `drag_vertical_offset` | `float` | `0` | Where the camera sits within its drag margins, from -1 to 1 |
| | `drag_left_margin`, `drag_top_margin`, `drag_right_margin`, `drag_bottom_margin` | `float` | `0.2` | How far the entity moves from the center before the camera follows, as a share of half the screen |
| `Collider2D` | `shape` | `std::string` | `"rectangle"` | A [physics](#2d-physics) shape of the entity's body or area, or its [parent's](#parent-transforms) if it has neither: `rectangle`, `circle`, `capsule`, `segment` or `polygon` |
| | `size` | `Vec2` | `[20, 20]` | Rectangle width and height, in pixels |
| | `radius` | `float` | `10` | Circle and capsule radius, in pixels |
| | `height` | `float` | `30` | Capsule height end to end along y, in pixels |
| | `a`, `b` | `Vec2` | `[0, 0]`, `[0, 10]` | Segment ends, in pixels |
| | `points` | `std::vector<Vec2>` | `[]` | Polygon points in pixels; the shape is their convex hull |
| | `position` | `Vec2` | `[0, 0]` | Moves the shape from the entity, in pixels; the entity's `Transform2D` scale scales it |
| | `rotation` | `float` | `0` | Turns the shape, in radians clockwise |
| | `disabled` | `bool` | `false` | Leave the shape out |
| | `one_way_collision` | `bool` | `false` | Collide only with what comes from the shape's -y side, as platforms one jumps through from below |
| | `one_way_collision_margin` | `float` | `1` | How deep something may be in a one-way shape and still land on it, in pixels |
| `PolygonCollider2D` | `polygon` | `std::vector<Vec2>` | `[]` | Any simple polygon, as [x, y] points in pixels from the entity |
| | `build_mode` | `std::string` | `"solids"` | `solids` fills it, split into convex parts; `segments` makes only its outline solid |
| | `disabled`, `one_way_collision`, `one_way_collision_margin` | | | As `Collider2D`'s |
| `StaticBody2D` | `collision_layer` | `int` | `1` | The physics layers it is in, as bits: layer 1 is 1, layer 2 is 2, layer 3 is 4. Every body and area has it |
| | `collision_mask` | `int` | `1` | The layers it collides with, as bits. Every body and area has it |
| | `friction` | `float` | `1` | How much it resists sliding: 0 is ice. Two bodies use the smaller friction |
| | `bounce` | `float` | `0` | How much it bounces, 0 to 1. Two bodies add theirs, up to 1 |
| | `physics_material` | `std::string` | `""` | A [`.physics_material.json`](#physics-materials-and-fields) file whose friction, bounce, density and surface it takes over its own |
| | `constant_linear_velocity` | `Vec2` | `[0, 0]` | Moves what touches it as if it moved this fast, in pixels per second, while it stays put: a conveyor belt |
| | `constant_angular_velocity` | `float` | `0` | The same for turning, in radians per second, clockwise |
| `MovingBody2D` | `collision_layer`, `collision_mask`, `friction`, `bounce`, `physics_material` | | | As `StaticBody2D`'s. It goes where its `Transform2D` says, such as a moving platform |
| | `constant_linear_velocity`, `constant_angular_velocity` | | | As `StaticBody2D`'s, added to how it moves |
| | `sync_to_physics` | `bool` | `true` | Move there during the physics step, pushing bodies in the way and carrying those on it; `false` jumps there |
| `RigidBody2D` | `collision_layer`, `collision_mask`, `friction`, `bounce`, `physics_material` | | | As `StaticBody2D`'s; a material's `density` sets its mass |
| | `mass` | `float` | `1` | In kilograms, from 0.001 |
| | `inertia` | `float` | `0` | Resistance to turning; 0 computes it from the shapes and the mass |
| | `center_of_mass_mode` | `std::string` | `"auto"` | `auto` puts the center of mass where the shapes' is, `custom` at `center_of_mass` |
| | `center_of_mass` | `Vec2` | `[0, 0]` | In pixels in the body's space, when `custom` |
| | `gravity_scale` | `float` | `1` | Multiplies gravity; 0 floats |
| | `linear_velocity` | `Vec2` | `[0, 0]` | In pixels per second; the physics step writes it |
| | `angular_velocity` | `float` | `0` | In radians per second, clockwise; the physics step writes it |
| | `linear_damp_mode`, `angular_damp_mode` | `std::string` | `"combine"` | `combine` adds the damp below to the project's; `replace` uses only it |
| | `linear_damp`, `angular_damp` | `float` | `0` | Slows moving or turning, per second |
| | `constant_force` | `Vec2` | `[0, 0]` | A force applied every tick |
| | `constant_torque` | `float` | `0` | A torque applied every tick |
| | `lock_rotation` | `bool` | `false` | Never turn |
| | `freeze` | `bool` | `false` | Stop simulating it; it acts as `frozen_mode` says |
| | `frozen_mode` | `std::string` | `"static"` | What a frozen body acts as: `static`, or `kinematic`, moved by its `Transform2D` |
| | `continuous_cd` | `std::string` | `"disabled"` | `cast_ray` or `cast_shape` sweeps it against other moving bodies so it can't pass through them when fast |
| | `can_sleep` | `bool` | `true` | Stop simulating it while it rests |
| | `sleeping` | `bool` | `false` | Resting and not simulated; set `false` to wake it |
| | `report_contacts` | `bool` | `false` | Emit `body_entered` and `body_exited` events as bodies start and stop touching it |
| `CharacterMover2D` | `collision_layer`, `collision_mask` | | | As `StaticBody2D`'s |
| | `movement` | `std::string` | `"grounded"` | `grounded` has floors, walls and ceilings, for side views; `floating` has only walls, for top-down games |
| | `up_direction` | `Vec2` | `[0, -1]` | Which way is up, as a unit vector |
| | `velocity` | `Vec2` | `[0, 0]` | In pixels per second. Gameplay code sets it; each move slides it along what it hits |
| | `max_slides` | `int` | `4` | Slides per move at most, 1 to 16 |
| | `slide_on_ceiling` | `bool` | `true` | Slide along ceilings; `false` stops and falls |
| | `wall_min_slide_angle` | `float` | `0.261799` | In `floating` mode, hitting a wall within this many radians of head-on stops it instead of sliding; 0 always slides |
| | `floor_stop_on_slope` | `bool` | `true` | Don't slide down slopes while standing |
| | `floor_constant_speed` | `bool` | `false` | Walk up and down slopes at the speed it walks on flat ground, instead of slower up and faster down |
| | `floor_block_on_wall` | `bool` | `true` | Walking into a slope too steep to be a floor doesn't push it up the slope |
| | `floor_max_angle` | `float` | `0.785398` | Steepest floor, in radians from `up_direction` |
| | `floor_snap_length` | `float` | `1` | How far down it keeps to a floor while walking off steps and slopes, in pixels |
| | `platform_on_leave` | `std::string` | `"add_velocity"` | What it keeps of a moving floor's velocity on leaving it: `add_velocity`, `add_upward_velocity` or `do_nothing` |
| | `platform_floor_layers` | `int` | `4294967295` | The layers, as bits, of floors that carry it when they move; others it stands on without moving |
| | `platform_wall_layers` | `int` | `0` | The layers of walls that carry it when they move into it |
| | `safe_margin` | `float` | `0.08` | How close, in pixels, a body counts as touching; larger is steadier against fast moving bodies, smaller more exact |
| | `on_floor`, `on_wall`, `on_ceiling` | `bool` | `false` | What the last move touched; the physics step writes them |
| | `floor_normal`, `wall_normal` | `Vec2` | `[0, 0]` | The floor's and the wall's normals in the last move |
| | `platform_velocity` | `Vec2` | `[0, 0]` | The velocity of the moving floor it stands on |
| `Zone2D` | `collision_layer` | `int` | `1` | As `StaticBody2D`'s |
| | `collision_mask` | `int` | `1` | The layers of bodies and areas it detects |
| | `monitoring` | `bool` | `true` | Emit `body_entered`, `body_exited`, `area_entered` and `area_exited` events |
| | `detectable` | `bool` | `true` | Other areas detect it |
| | `priority` | `int` | `0` | Areas with space overrides apply from the highest priority down; equal ones in the order they were made |
| | `gravity_mode` | `std::string` | `"disabled"` | How it changes the gravity of bodies in it: `disabled`, `combine`, `combine_replace`, `replace` or `replace_combine` (see [gravity and damping zones](#gravity-and-damping-zones)) |
| | `gravity_point` | `bool` | `false` | Pull toward `gravity_point_center` instead of along `gravity_direction` |
| | `gravity_point_center` | `Vec2` | `[0, 1]` | The point it pulls toward, in the entity's space |
| | `gravity_point_unit_distance` | `float` | `0` | With a point, the distance at which the pull is `gravity`, weakening with distance squared; 0 pulls the same everywhere |
| | `gravity_direction` | `Vec2` | `[0, 1]` | Which way it pulls, in the world, as a unit vector |
| | `gravity` | `float` | `980` | How strongly, in pixels per second squared |
| | `linear_damp_mode`, `angular_damp_mode` | `std::string` | `"disabled"` | How it changes the damping of bodies in it, as `gravity_mode` |
| | `linear_damp` | `float` | `0.1` | Slows moving bodies in it, per second |
| | `angular_damp` | `float` | `1` | Slows turning bodies in it, per second |
| | `bus_override` | `bool` | `false` | `SoundPlayer2D` sounds in it play through `audio_bus_name` (see [buses by area](#buses-by-area)) |
| | `audio_bus_name` | `std::string` | `"Master"` | The bus sounds in it play through |
| `PinJoint2D` | `body_a`, `body_b` | Reference to another entity | `null` | The two bodies it joins, at the entity's `Transform2D`; a `null` `body_a` pins `body_b` to the world. Every joint has them |
| | `disable_collision` | `bool` | `true` | The two bodies don't collide with each other. Every joint has it |
| | `angular_limit_enabled` | `bool` | `false` | Limit how far `body_b` turns from `body_a` |
| | `angular_limit_lower`, `angular_limit_upper` | `float` | `0` | The limits in radians, from -3.1 to 0 and from 0 to 3.1 |
| | `motor_enabled` | `bool` | `false` | Turn `body_b` at `motor_target_velocity`; past an angle limit it stops pushing |
| | `motor_target_velocity` | `float` | `0` | In radians per second |
| `SpringJoint2D` | `body_a`, `body_b`, `disable_collision` | | | As `PinJoint2D`'s; a spring from `body_a` at the entity's `Transform2D` to `body_b` |
| | `length` | `float` | `50` | Where `body_b` is attached, in the entity's pixels along its y axis (its scale stretches it) |
| | `rest_length` | `float` | `0` | The length it pulls toward; 0 is `length` |
| | `stiffness` | `float` | `20` | How hard it pulls |
| | `damping` | `float` | `1` | How fast it settles |
| `TrackJoint2D` | `body_a`, `body_b`, `disable_collision` | | | As `PinJoint2D`'s; `body_b` slides along a groove of `body_a`'s and turns freely |
| | `length` | `float` | `50` | The groove's length in the entity's pixels, from its `Transform2D` along its y axis (its scale stretches it) |
| | `initial_offset` | `float` | `25` | Where `body_b` starts along the groove, in the entity's pixels |
| `Emitter2D` | `emitting` | `bool` | `true` | Emit new [particles](#particles); setting it again restarts a `one_shot` |
| | `amount` | `int` | `8` | Particles alive at most, 1 to 65536: each cycle emits this many |
| | `lifetime` | `float` | `1` | Seconds each particle lives and each cycle lasts, from 0.001 |
| | `one_shot` | `bool` | `false` | Emit one cycle, then set `emitting` to false |
| | `preprocess` | `float` | `0` | Seconds it runs ahead before its first tick, so it starts full |
| | `speed_scale` | `float` | `1` | Multiplies time for its particles |
| | `explosiveness` | `float` | `0` | 0 spreads a cycle's particles evenly over it; 1 emits them all at once |
| | `randomness` | `float` | `0` | Emits each particle later by up to its share of the cycle times this, 0 to 1 |
| | `lifetime_randomness` | `float` | `0` | Shortens each particle's life by up to this fraction, 0 to 1 |
| | `seed` | `int` | `0` | Varies the random values; the same seed and entity ID give the same particles |
| | `local_space` | `bool` | `false` | Particles live in the entity's coordinates and move with it; `false` leaves them where they were emitted |
| | `draw_order` | `std::string` | `"index"` | `index` draws in emission slot order; `lifetime` draws the oldest first, so the youngest are on top |
| | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file each particle draws, centered on it; `""` draws a white pixel |
| | `texture_filter`, `z_index`, `sort_order_relative`, `visible`, `material`, `material_params`, `light_mask` | | | As `Sprite2D`'s |
| | `hframes`, `vframes` | `int` | `1` | Columns and rows of frames in the texture, for `anim_speed` and `anim_offset` |
| | `anim_loop` | `bool` | `false` | Frames past the last start again from the first; `false` stays on the last |
| | `emission_shape` | `std::string` | `"point"` | Where particles start: `point` (the entity), `sphere` (in a circle), `sphere_surface` (on its edge), `rectangle`, `ring`, `points` or `directed_points` |
| | `emission_sphere_radius` | `float` | `1` | The circle's radius, in pixels |
| | `emission_rect_extents` | `Vec2` | `[1, 1]` | Half the rectangle's width and height, in pixels |
| | `emission_ring_radius`, `emission_ring_inner_radius` | `float` | `1`, `0` | The ring's outer and inner radius, in pixels |
| | `emission_points` | `std::vector<Vec2>` | `[]` | Points in pixels from the entity; each particle starts at one picked at random |
| | `emission_normals` | `std::vector<Vec2>` | `[]` | For `directed_points`, each point's direction: it turns the particle's velocity from x to it |
| | `emission_colors` | `std::vector<Vec4>` | `[]` | Colors multiplying each point's particles |
| | `particle_flag_align_y` | `bool` | `false` | Turn each particle so its y axis points along its velocity |
| | `direction` | `Vec2` | `[1, 0]` | Which way particles go |
| | `spread` | `float` | `45` | Degrees either side of `direction`, 0 to 180 |
| | `gravity` | `Vec2` | `[0, 980]` | In pixels per second squared |
| | `wind_influence` | `float` | `0` | How much [`WindSource2D`s'](#wind) wind pushes particles: its velocity times this, in pixels per second squared, is added to `gravity` |
| | `initial_velocity_min`, `_max` | `float` | `0` | Starting speed in pixels per second |
| | `angular_velocity_min`, `_max` | `float` | `0` | Degrees per second it turns, clockwise |
| | `orbit_velocity_min`, `_max` | `float` | `0` | Turns per second round the entity, anticlockwise on screen |
| | `linear_accel_min`, `_max` | `float` | `0` | Pixels per second squared along its velocity |
| | `radial_accel_min`, `_max` | `float` | `0` | Pixels per second squared away from the entity |
| | `tangential_accel_min`, `_max` | `float` | `0` | Pixels per second squared round the entity, clockwise |
| | `damping_min`, `_max` | `float` | `0` | Pixels per second squared it slows by, down to a stop |
| | `angle_min`, `_max` | `float` | `0` | Starting rotation in degrees, clockwise |
| | `scale_amount_min`, `_max` | `float` | `1` | Size, times the texture's |
| | `hue_variation_min`, `_max` | `float` | `0` | Turns its hue by this fraction of the color wheel, -1 to 1 |
| | `anim_speed_min`, `_max` | `float` | `0` | Times its frames play over its life |
| | `anim_offset_min`, `_max` | `float` | `0` | The frame it starts on, as a fraction of the frames, 0 to 1 |
| | `*_curve` | `std::vector<Vec2>` | `[]` | Each `_min` / `_max` pair but `initial_velocity` has one: points `[offset, value]` that multiply the value over each particle's life, offsets from 0 to 1, joined by straight lines; none is 1 |
| | `color` | `Vec4` | `[1, 1, 1, 1]` | Multiplies the texture, as [r, g, b, a] from 0 to 1 |
| | `color_ramp` | `std::vector<GradientPoint>` | `[]` | Colors over each particle's life, multiplying `color`: points `{"offset", "color"}`, blended between |
| | `color_initial_ramp` | `std::vector<GradientPoint>` | `[]` | Each particle multiplies its color by one picked at random from this gradient |
| `GpuEmitter2D` | `emitting` | `bool` | `true` | Emit new [particles on the GPU](#gpu-particles); setting it again restarts a `one_shot` |
| | `amount` | `int` | `8` | Particles alive at most, 1 to 1000000: each cycle emits this many |
| | `amount_ratio` | `float` | `1` | The share of `amount` it emits, 0 to 1 |
| | `sub_emitter` | `entity` | `null` | Another `GpuEmitter2D` its particles start particles in, as its process material's `sub_emitter_mode` says (see [sub-emitters](#sub-emitters)) |
| | `particle_rules` | `std::string` | `""` | Project path of a [`.particles.json`](#process-materials) file: how particles start and move; `""` emits still white pixels |
| | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file each particle draws, centered on it; `""` draws a white pixel |
| | `lifetime` | `float` | `1` | Seconds each particle lives and each cycle lasts, from 0.001 |
| | `interp_to_end` | `float` | `0` | Ages every particle toward the end of its life, 0 to 1 |
| | `one_shot` | `bool` | `false` | Emit one cycle, then set `emitting` to false |
| | `preprocess` | `float` | `0` | Seconds it runs ahead when it starts, so it starts full |
| | `speed_scale` | `float` | `1` | Multiplies time for its particles |
| | `explosiveness` | `float` | `0` | 0 spreads a cycle's particles evenly over it; 1 emits them all at once |
| | `randomness` | `float` | `0` | Randomizes when each particle is emitted, 0 to 1 |
| | `use_fixed_seed` | `bool` | `false` | Use `seed` as it is, so every run and restart repeats; otherwise `seed` and the entity's ID vary the particles, and each `one_shot` restart differs |
| | `seed` | `int` | `0` | The random seed |
| | `fixed_fps` | `int` | `30` | Steps per second the particles move in, 0 to 1000; 0 steps once a tick (60 a second with trails) |
| | `interpolate` | `bool` | `true` | Draw particles where they are between steps |
| | `smooth_emission` | `bool` | `true` | A particle emitted partway through a step moves for that part only, so emission is smooth |
| | `collision_size` | `float` | `1` | How near, in pixels, a particle comes to a shape before it [collides](#gpu-particle-collision); times half the texture's average side, `(width + height) / 4`, when it has one |
| | `local_space` | `bool` | `false` | Particles live in the entity's coordinates and move with it; `false` leaves them where they were emitted |
| | `draw_order` | `std::string` | `"lifetime"` | `index` draws in emission slot order; `lifetime` draws the youngest on top, `reverse_lifetime` the oldest |
| | `hframes`, `vframes` | `int` | `1` | Columns and rows of frames in the texture, for the process material's `anim_speed` and `anim_offset` |
| | `anim_loop` | `bool` | `false` | Frames past the last start again from the first; `false` stays on the last |
| | `trail_enabled` | `bool` | `false` | Draw each particle as a ribbon along where it has been, its [trail](#gpu-particle-trails) |
| | `trail_lifetime` | `float` | `0.3` | Seconds of travel the trail covers, from 0.01 |
| | `trail_sections` | `int` | `8` | Copies of the particle down the trail, 2 to 128 |
| | `trail_section_subdivisions` | `int` | `4` | Segments the ribbon bends in between two copies, 1 to 1024 |
| | `texture_filter`, `z_index`, `sort_order_relative`, `visible`, `material`, `material_params`, `light_mask` | | | As `Sprite2D`'s |
| `Widget` | `children` | `std::vector<entity>` | `[]` | [Controls](#ui-and-text) placed in its rect and drawn over it, in this order; each control has one parent at most |
| | `anchor_left`, `anchor_top`, `anchor_right`, `anchor_bottom` | `float` | `0` | Where each edge is anchored in the parent's rect (or the viewport's): 0 at its left or top, 1 at its right or bottom, and past them outside 0 to 1 |
| | `offset_left`, `offset_top`, `offset_right`, `offset_bottom` | `float` | `0` | Pixels from each edge's anchor to the edge |
| | `grow_horizontal`, `grow_vertical` | `std::string` | `"end"` | Which way it grows when its minimum size is bigger than its anchors and offsets make it: `begin` (left or up), `end` or `both` |
| | `min_size` | `Vec2` | `[0, 0]` | Its smallest size; it can be bigger to fit its content |
| | `rotation` | `float` | `0` | Radians, clockwise, around `pivot`; its children turn with it |
| | `scale` | `Vec2` | `[1, 1]` | Drawn scaled around `pivot`; layout doesn't change |
| | `pivot` | `Vec2` | `[0, 0]` | The point it turns and scales around, from its top-left corner |
| | `visible` | `bool` | `true` | Draw it and its children |
| | `clip_children` | `bool` | `false` | Cut off its drawing and its children's at its rect, and let the pointer reach only the part of its children inside it ([scrolling](#scrolling)); a `ScrollBox` always does |
| | `modulate` | `Vec4` | `[1, 1, 1, 1]` | Tints it and its children, as [r, g, b, a] |
| | `own_tint` | `Vec4` | `[1, 1, 1, 1]` | Tints it only |
| | `top_level` | `bool` | `false` | Placed in the viewport instead of its parent's rect, left out by containers, with none of its parent's transform, `modulate`, `z_index` or clip; it draws and takes the pointer after the rest of its parent's tree, and a hidden parent still hides it |
| | `z_index` | `int` | `0` | Draws over controls with a lower one, added to its parent's; -4096 to 4096 |
| | `sort_order_relative` | `bool` | `true` | Add `z_index` to its parent's; `false` makes it the whole of it |
| | `theme_colors` | `std::map<std::string, Vec4>` | `{}` | [Theme](#theme-items) colors by name, e.g. `{"font_color": [1, 0.8, 0.2, 1]}` |
| | `theme_constants` | `std::map<std::string, int>` | `{}` | Theme constants by name, e.g. `{"outline_size": 4}` |
| | `theme_fonts` | `std::map<std::string, std::string>` | `{}` | Theme fonts by name: a `.ttf`, `.otf` or [`.font.json`](#fonts) file, e.g. `{"font": "fonts/title.ttf"}` |
| | `theme_font_sizes` | `std::map<std::string, int>` | `{}` | Theme font sizes in pixels by name, 1 to 1024, e.g. `{"font_size": 32}` |
| | `theme_icons` | `std::map<std::string, std::string>` | `{}` | Theme icons by name: a PNG, BMP or KTX2 file, a [built-in icon](#theme-items) such as `"builtin:checked"`, or `""` for none, e.g. `{"checked": "ui/tick.png"}` |
| | `theme_styles` | `std::map<std::string, json>` | `{}` | Theme [style boxes](#style-boxes) by name, e.g. `{"panel": {"background_color": [0.1, 0.1, 0.2, 1], "corner_radius": 8}}` |
| | `theme` | `std::string` | `""` | A [`.theme.json`](#themes) file whose items it and its children use before the project's theme |
| | `theme_type_variation` | `std::string` | `""` | A theme type to look its items up in before its own: a variation with a `base_type`, e.g. `"Header"` |
| | `sizing_horizontal`, `sizing_vertical` | `std::string` | `"fill"` | How a [container](#containers) sizes it on this axis: `fill`, `expand_fill`, `expand`, `shrink_begin`, `shrink_center`, `shrink_end`, `expand_shrink_center` or `expand_shrink_end` |
| | `stretch_ratio` | `float` | `1` | Its share of the space expanding children split in a container |
| | `texture_filter` | `std::string` | `"inherit"` | How its textures are sampled when scaled: `linear`, `nearest`, or `inherit` its parent's, then the project's `rendering.texture_filter` |
| | `pointer_mode` | `std::string` | `""` | Whether a click, tap or the mouse [stops at it](#buttons) (`stop`), goes on to its parent too (`pass`) or passes it by (`ignore`); `""` takes its type's: `ignore` for `Label` and `NineSlice`, `pass` for `Picture` and containers other than `PanelBox`, `stop` for the rest |
| | `tooltip_text` | `std::string` | `""` | Shown in a box beside the pointer once it [rests on the control](#tooltips-and-drag-and-drop); a parent's shows over children that pass the mouse on |
| | `focus_mode` | `std::string` | `""` | Whether clicks and the keyboard or a gamepad give it [focus](#buttons) (`all`), clicks only (`click`), both only while a [screen reader](#accessibility) is served (`accessibility`) or nothing (`none`); `""` takes its type's: `all` for buttons, `TextField`, `TextArea` and sliders, `accessibility` for `MenuButton` and `ScrollBar`, `none` for the rest |
| | `focus_left`, `_top`, `_right`, `_bottom` | `entity` | `null` | The control `ui_left`, `ui_up`, `ui_right` or `ui_down` moves focus to; `null` finds the closest one that way |
| | `focus_next`, `focus_previous` | `entity` | `null` | The control `ui_focus_next` (Tab) or `ui_focus_prev` (Shift+Tab) moves focus to; `null` takes the next or previous in the tree |
| | `layout_direction` | `std::string` | `"inherited"` | Which way it [lays out](#right-to-left-layout): `ltr`, `rtl` (anchors, offsets, containers and alignment mirrored), `application_locale` or `system_locale` (right to left in Arabic, Hebrew, Persian and the rest), or `inherited` from its parent, at the root as project.json's `root_node_layout_direction` says |
| | `auto_translate_mode` | `std::string` | `"inherit"` | Whether its text, placeholder and items show [translated](#translated-text): `always`, `disabled`, or `inherit` its parent's, always at the root |
| | `tooltip_auto_translate_mode` | `std::string` | `"inherit"` | Whether its `tooltip_text` shows translated: `always`, `disabled`, or `inherit` the control's |
| | `accessibility_name` | `std::string` | `""` | What a [screen reader](#accessibility) calls it, translated as its text is; a button's text, a text field's placeholder or a button's tooltip stands in when it's `""` |
| | `accessibility_description` | `std::string` | `""` | What a screen reader says about it after its name |
| | `accessibility_live` | `std::string` | `"off"` | Whether a screen reader reads changes to it out: `polite` (when it's done speaking), `assertive` (at once) or `off` |
| | `accessibility_controls_nodes`, `_described_by_nodes`, `_labeled_by_nodes`, `_flow_to_nodes` | `std::vector<entity>` | `[]` | The controls it changes, that describe it, that name it, and that a screen reader reads after it |
| `DragAndDrop` | `drag_data` | `json` | `null` | What [dragging the control](#tooltips-and-drag-and-drop) carries; `null`: it can't be dragged |
| | `can_drop` | `std::vector<json>` | `[]` | What it takes when dropped on it: data matching one of these, where an object needs only the members given and anything else must be equal |
| | `drag_preview` | `entity` | `null` | A control with no parent shown at the pointer while a drag from it goes on, even if hidden |
| `Label` | `text` | `std::string` | `""` | The text; lines break at `"\n"` |
| | `horizontal_alignment` | `std::string` | `"left"` | Each line's place across the rect: `left`, `center`, `right` or `fill`, which stretches spaces to the width on every line but a wrapped paragraph's last |
| | `vertical_alignment` | `std::string` | `"top"` | The lines' place down the rect: `top`, `center`, `bottom` or `fill`, which spreads them over it |
| | `autowrap_mode` | `std::string` | `"off"` | Wrap lines to the rect's width: `off`, `arbitrary` (anywhere), `word` (between words) or `word_smart` (inside a word too long for a line) |
| | `clip_text` | `bool` | `false` | Cut off text outside the rect |
| | `overflow` | `std::string` | `"no_trimming"` | Cut lines wider than the rect: `no_trimming`, `trim_char`, `trim_word`, `trim_ellipsis` or `trim_word_ellipsis` |
| | `ellipsis_char` | `std::string` | `"…"` | What a line cut with an ellipsis ends with; its first character is used |
| | `uppercase` | `bool` | `false` | Draw the text in capitals |
| | `lines_skipped` | `int` | `0` | Lines left out from the top |
| | `max_lines_visible` | `int` | `-1` | Lines shown at most; -1 for all |
| | `visible_characters` | `int` | `-1` | Characters shown from the start, for typing effects; -1 for all |
| | `visible_characters_behavior` | `std::string` | `"chars_before_shaping"` | `chars_before_shaping` lays out only the visible characters; `chars_after_shaping` lays out all of them and hides the rest, so lines don't move as more show |
| | `text_direction` | `std::string` | `"auto"` | The text's base direction: `auto` (its first letter's: right to left for Arabic or Hebrew), `ltr`, `rtl`, or `inherited` from the control's `layout_direction` |
| | `language` | `std::string` | `""` | The text's language as a BCP 47 tag, such as `"ar"`, `"ja"` or `"zh-Hant"`, which picks [fallback fonts](#fonts) and the glyphs a font has for it; `""` is the game's locale once the project has [translations](#translated-text) |
| `ColorFill` | `color` | `Vec4` | `[1, 1, 1, 1]` | Fills the control's rect, as [r, g, b, a] from 0 to 1 |
| `Panel` | | | | Draws the theme's `panel` style box in the control's rect |
| `Picture` | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file drawn in the rect |
| | `expand_mode` | `std::string` | `"keep_size"` | Its minimum size: `keep_size` (the texture's), `ignore_size` (none), `fit_width` (the rect's height as its width), `fit_height` (its width as its height), or `fit_width_proportional` / `fit_height_proportional`, keeping the texture's aspect |
| | `stretch_mode` | `std::string` | `"scale"` | How the texture fills the rect: `scale`, `tile`, `keep` (its own size), `keep_centered`, `keep_aspect` (scaled to fit inside), `keep_aspect_centered` or `keep_aspect_covered` (scaled to cover it, cut to the rect) |
| | `flip_h`, `flip_v` | `bool` | `false` | Draw it mirrored left to right, or upside down |
| `Video` | `stream` | `std::string` | `""` | Project path of an `.ivf`, `.webm` or `.mkv` file of AV1 video, played in the rect ([video](#video)) |
| | `playing` | `bool` | `false` | Whether it plays: set it to start from `stream_position`; the video system clears it at the end and emits `finished` |
| | `autoplay` | `bool` | `false` | Play from the start once the video system first sees it |
| | `paused` | `bool` | `false` | Hold the video where it is |
| | `loop` | `bool` | `false` | Start again from the beginning at the end |
| | `expand` | `bool` | `false` | Stretch the video to the rect; else it is drawn at its own size, which is the control's minimum size |
| | `speed_scale` | `float` | `1` | How fast it plays: 2 is twice as fast |
| | `stream_position` | `double` | `0` | Seconds into the video |
| | `volume_db` | `float` | `0` | The volume of the video's sound, in decibels |
| | `bus` | `std::string` | `"Master"` | The [audio bus](#audio) its sound plays on |
| | `audio_track` | `int` | `0` | Which of the file's audio tracks plays, from 0 |
| `NineSlice` | `texture` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file, cut into nine parts |
| | `region` | `Vec4` | `[0, 0, 0, 0]` | The part of the texture to use, [x, y, width, height] in pixels; a zero size uses the whole texture |
| | `border_left`, `_top`, `_right`, `_bottom` | `int` | `0` | Pixels of the texture on each side that keep their size; the sides stretch along, the middle both ways |
| | `stretch_horizontal`, `stretch_vertical` | `std::string` | `"stretch"` | How the middle parts fill: `stretch`, `tile`, or `tile_fit` (tiles stretched to fit a whole number) |
| | `fill_center` | `bool` | `true` | Draw the middle part |
| `ProgressBar` | `value` | `double` | `0` | How full it is, between `min_value` and `max_value`, rounded to `step` |
| | `min_value`, `max_value` | `double` | `0`, `100` | The values of an empty and a full bar |
| | `step` | `double` | `0.01` | The value is rounded to a multiple of it; 0 for none |
| | `allow_greater`, `allow_lesser` | `bool` | `false` | Let the value go past `max_value` or `min_value`; the bar stops at full or empty, the percentage doesn't |
| | `fill_mode` | `std::string` | `"begin_to_end"` | Which way it fills: `begin_to_end`, `end_to_begin`, `top_to_bottom` or `bottom_to_top` |
| | `show_percentage` | `bool` | `true` | Draw the percentage, rounded, centered on the bar |
| `Slider` | `value` | `double` | `0` | The [slider](#sliders)'s value, between `min_value` and `max_value`, a multiple of `step` from `min_value` |
| | `min_value`, `max_value` | `double` | `0`, `100` | The values at its ends |
| | `step` | `double` | `1` | The value is a multiple of it, and the arrow keys and wheel move it this much; 0 for any value |
| | `page` | `double` | `0` | The value stays this much under `max_value` |
| | `rounded` | `bool` | `false` | The value is a whole number |
| | `allow_greater`, `allow_lesser` | `bool` | `false` | Let the value go past `max_value` or `min_value` when set; the grabber stops at the end |
| | `editable` | `bool` | `true` | The pointer, keys and gamepads move it; otherwise it draws dimmed |
| | `scrollable` | `bool` | `true` | The mouse wheel steps it |
| | `tick_count` | `int` | `0` | Ticks drawn along it, evenly spaced from end to end; 0 to 4096 |
| | `ticks_on_borders` | `bool` | `false` | Draw the first and last ticks, at its ends |
| | `ticks_position` | `std::string` | `"bottom_right"` | Where the ticks are: `bottom_right` (below, or right of a vertical one), `top_left`, `both` or `center` |
| | `vertical` | `bool` | `false` | A vertical slider, its minimum at the bottom; otherwise horizontal |
| `ScrollBar` | `value` | `double` | `0` | The [scroll bar](#scrolling)'s value, between `min_value` and `max_value - page` |
| | `min_value`, `max_value` | `double` | `0`, `100` | The values at its ends |
| | `page` | `double` | `0` | The part of the range in view: the grabber is this share of the bar long, and a click beside it moves the value this much |
| | `step` | `double` | `0` | The value is a multiple of it from `min_value`; 0 for any value |
| | `custom_step` | `float` | `-1` | What the `ui_*` actions and its arrows step it by; -1 for `step` |
| | `rounded`, `allow_greater`, `allow_lesser` | `bool` | `false` | As `Slider`'s |
| | `vertical` | `bool` | `false` | A vertical scroll bar; otherwise horizontal |
| `Button` | `text` | `std::string` | `""` | The [button](#buttons)'s text; lines break at `"\n"` |
| | `icon` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file drawn beside the text |
| | `flat` | `bool` | `false` | Draw no style box, only the text and icon |
| | `alignment` | `std::string` | `"center"` | The text's place across the button: `left`, `center` or `right` |
| | `overflow` | `std::string` | `"no_trimming"` | Cut text wider than the button, as `Label`'s |
| | `autowrap_mode` | `std::string` | `"off"` | Wrap the text to the button's width, as `Label`'s |
| | `clip_text` | `bool` | `false` | Let the button be narrower than its text, cutting the text off |
| | `icon_alignment` | `std::string` | `"left"` | The icon's place across the button: `left`, `center` (behind the text) or `right` |
| | `vertical_icon_alignment` | `std::string` | `"center"` | The icon's place down it: `top` and `bottom` put the text below or above it |
| | `expand_icon` | `bool` | `false` | Scale the icon to fit the button, keeping its aspect |
| | `disabled` | `bool` | `false` | Can't be pressed, and draws dimmed |
| | `toggles` | `bool` | `false` | Each press turns `pressed` on or off |
| | `pressed` | `bool` | `false` | On, for a toggle button |
| | `press_on` | `std::string` | `"release"` | Press it when a click or tap ends over it (`release`) or as it starts (`press`) |
| | `button_mask` | `std::vector<std::string>` | `["left"]` | The mouse buttons that press it: `left`, `right`, `middle` |
| | `hold_outside` | `bool` | `false` | Draw it pressed while the pointer that pressed it is outside |
| | `button_group` | `std::string` | `""` | Toggle buttons with the same group name are one choice: pressing one turns the others off |
| | `shortcut` | `std::vector<json>` | `[]` | What else presses it: [bindings](project-format.md#input-actions) such as `{"type": "key", "key": "S", "ctrl": true}`, or actions such as `{"type": "action", "action": "ui_cancel"}` |
| | `shortcut_feedback` | `bool` | `true` | Draw it `hover_pressed` for 0.2 seconds when its shortcut presses it |
| | `text_direction`, `language` | `std::string` | `"auto"`, `""` | As `Label`'s |
| `ImageButton` | `texture_normal` | `std::string` | `""` | Project path of the PNG, BMP or KTX2 file it draws; its size is the button's minimum size |
| | `texture_pressed`, `texture_hover`, `texture_disabled` | `std::string` | `""` | Drawn instead in those states, when set |
| | `texture_focused` | `std::string` | `""` | Drawn over the others while it shows focus |
| | `ignore_image_size` | `bool` | `false` | Need no space for the texture |
| | `stretch_mode` | `std::string` | `"keep"` | How the texture fills the button, as `Picture`'s: `scale`, `tile`, `keep`, `keep_centered`, `keep_aspect`, `keep_aspect_centered` or `keep_aspect_covered` |
| | `flip_h`, `flip_v` | `bool` | `false` | Draw it mirrored left to right, or upside down |
| | `disabled` … `shortcut_feedback` | | | As `Button`'s |
| `CheckBox` | `text` … `language` | | | As `Button`'s, but `toggles` is `true` and `alignment` `"left"`: a [check box](#check-boxes) drawn with a box before its text, or a radio button in a `button_group` |
| `ToggleSwitch` | `text` … `language` | | | As `CheckBox`'s, drawn with a switch after its text |
| `Dropdown` | `items` | `std::vector<OptionButtonItem>` | `[]` | The [drop-down list](#menus)'s options: `text`, `icon`, `id` (-1 for its index), `disabled`, `separator`, `tooltip` and `auto_translate_mode` (`inherit` its button's, `always` or `disabled`) |
| | `selected` | `int` | `-1` | The option shown, by index; -1 for none. Picking one sets it |
| | `fit_to_longest_item` | `bool` | `true` | As wide as the widest option, not only the one shown |
| | `allow_reselect` | `bool` | `false` | Picking the option already shown emits `item_selected` again |
| | `flat` … `language` | | | As `Button`'s but `text` and `icon`, which are the option's; `toggles` is `true`, `alignment` `"left"` and `press_on` `"press"` |
| `MenuButton` | `items` | `std::vector<PopupMenuItem>` | `[]` | The [menu](#menus) it opens: items as `PopupList`'s |
| | `switch_on_hover` | `bool` | `false` | While another menu button's menu is open, moving onto this one opens its menu instead |
| | `text` … `language` | | | As `Button`'s, but `flat` and `toggles` are `true` and `press_on` `"press"`; its `focus_mode` is `accessibility`, so it takes focus only while a [screen reader](#accessibility) is served |
| `PopupList` | `items` | `std::vector<PopupMenuItem>` | `[]` | The [menu](#menus)'s items: `text`, `icon`, `checkable` (`none`, `check` or `radio`), `checked`, `id` (-1 for its index), `disabled`, `separator`, `indent`, `tooltip` (shown once the pointer rests on the item) and `auto_translate_mode` (`inherit` its owner's, `always` or `disabled`) |
| | `position` | `Vec2` | `[0, 0]` | Its top left corner in the viewport; moved to fit inside it |
| | `visible` | `bool` | `false` | Open: set it to open the menu; closing it clears it |
| | `hide_on_item_selection`, `hide_on_checkable_item_selection` | `bool` | `true` | Close when an item, or a checkable item, is picked |
| | `allow_search` | `bool` | `true` | Typing the start of an item's text moves to it |
| | `theme` | `std::string` | `""` | Project path of a `.theme.json` file to take its theme items from first |
| | `layout_direction` | `std::string` | `"inherited"` | `inherited` (as the project's root direction), `application_locale`, `system_locale`, `ltr` or `rtl` |
| `TextField` | `text` | `std::string` | `""` | The [text field](#text-fields)'s one line; line breaks show as spaces |
| | `placeholder_text` | `std::string` | `""` | Shown, dimmed, while the text is empty |
| | `alignment` | `std::string` | `"left"` | The text's place across the field: `left`, `center`, `right` or `fill` (as `left`) |
| | `max_length` | `int` | `0` | Most characters it takes; 0 for no limit. Typing or pasting more emits `text_change_rejected` |
| | `editable` | `bool` | `true` | Typing changes the text; off, it can still be selected and copied, and draws `read_only` |
| | `keep_editing_on_text_submit` | `bool` | `false` | Keep editing after `ui_text_submit` (Enter) |
| | `expand_to_text_length` | `bool` | `false` | Its minimum width grows to fit the text |
| | `backspace_deletes_composite_character_enabled` | `bool` | `false` | Backspace deletes a whole character with its accents, an emoji sequence or a Hangul syllable, not its last code point |
| | `virtual_keyboard_enabled` | `bool` | `true` | Show the on-screen keyboard while editing, on phones and tablets |
| | `virtual_keyboard_show_on_focus` | `bool` | `true` | Show it as soon as the field takes focus, not only when tapped |
| | `virtual_keyboard_type` | `std::string` | `"default"` | `default`, `multiline`, `number`, `number_decimal`, `phone`, `email_address`, `password` or `url` |
| | `clear_button_enabled` | `bool` | `false` | Show a button at the end, while there is text, that clears it |
| | `shortcut_keys_enabled` | `bool` | `true` | Cut, copy, paste, select all, undo and redo by keyboard shortcut |
| | `selecting_enabled` | `bool` | `true` | Text can be selected |
| | `deselect_on_focus_loss_enabled` | `bool` | `true` | Losing focus drops the selection |
| | `drag_and_drop_selection_enabled` | `bool` | `true` | The selection can be [dragged](#tooltips-and-drag-and-drop) elsewhere in the field or to another |
| | `right_icon` | `std::string` | `""` | Project path of a PNG, BMP or KTX2 file drawn at the end |
| | `icon_expand_mode` | `std::string` | `"original_size"` | The right icon's size: `original_size`, `fit_to_text` (the font's height) or `fit_to_line_edit` (the field's height times `right_icon_scale`) |
| | `right_icon_scale` | `float` | `1` | For `fit_to_line_edit` |
| | `flat` | `bool` | `false` | Draw no style box |
| | `select_all_on_focus` | `bool` | `false` | Select all the text when it takes focus |
| | `caret_blink`, `caret_blink_interval` | `bool`, `float` | `false`, `0.65` | The caret blinks, shown then hidden for that many seconds |
| | `caret_column` | `int` | `0` | Characters before the caret |
| | `caret_force_displayed` | `bool` | `false` | Draw the caret even when not editing |
| | `caret_mid_grapheme` | `bool` | `false` | Let the caret stop between a letter and its accents, or inside an emoji sequence |
| | `secret` | `bool` | `false` | Show each character as `secret_character`, for passwords; cut and copy do nothing |
| | `secret_character` | `std::string` | `"•"` | One character |
| | `text_direction`, `language` | `std::string` | `"auto"`, `""` | As `Label`'s |
| `TextArea` | `text` | `std::string` | `""` | The [text field](#text-fields-of-several-lines)'s lines, broken at `"\n"` |
| | `placeholder_text` | `std::string` | `""` | Shown, dimmed, while the text is empty |
| | `editable` | `bool` | `true` | Typing changes the text; off, it can still be selected and copied, and draws `read_only` |
| | `backspace_deletes_composite_character_enabled` | `bool` | `false` | As `TextField`'s |
| | `shortcut_keys_enabled`, `selecting_enabled`, `deselect_on_focus_loss_enabled`, `drag_and_drop_selection_enabled` | `bool` | `true` | As `TextField`'s |
| | `empty_selection_clipboard_enabled` | `bool` | `true` | Cut and copy with nothing selected take the caret's line |
| | `wrap_mode` | `std::string` | `"none"` | `boundary` wraps lines wider than the field |
| | `autowrap_mode` | `std::string` | `"word_smart"` | Where wrapped lines break: `word` (between words), `word_smart` (inside a word too long for a row) or `arbitrary` (anywhere) |
| | `tab_input_mode` | `bool` | `true` | Tab types a tab; off, Tab moves focus. `ui_focus_mode` (Ctrl+M) switches it |
| | `virtual_keyboard_enabled`, `virtual_keyboard_show_on_focus` | `bool` | `true` | As `TextField`'s; the keyboard is `multiline` |
| | `scroll_past_end_of_file` | `bool` | `false` | Let the last line scroll up to the top |
| | `scroll_vertical` | `double` | `0` | Rows scrolled down; the field writes it as it scrolls |
| | `scroll_horizontal` | `int` | `0` | Pixels scrolled right |
| | `scroll_fit_content_height`, `scroll_fit_content_width` | `bool` | `false` | Its minimum height grows to fit every row, or its minimum width the widest line |
| | `caret_type` | `std::string` | `"line"` | `line` between characters or `block` over one |
| | `caret_blink`, `caret_blink_interval` | `bool`, `float` | `false`, `0.65` | As `TextField`'s |
| | `caret_draw_when_editable_disabled` | `bool` | `false` | Draw the caret when not `editable` |
| | `caret_move_on_right_click` | `bool` | `true` | A right click outside the selection moves the caret |
| | `caret_mid_grapheme` | `bool` | `false` | As `TextField`'s |
| | `caret_line`, `caret_column` | `int` | `0` | The caret's line, and the characters before it in that line |
| | `highlight_current_line` | `bool` | `false` | Draw `current_line_color` behind the caret's row |
| | `draw_tabs`, `draw_spaces` | `bool` | `false` | Draw an arrow for each tab, a dot for each space |
| | `text_direction`, `language` | `std::string` | `"auto"`, `""` | As `Label`'s |
| | `highlight_all_occurrences` | `bool` | `false` | Mark the other copies of the selected text in view, whole words of the same case |
| | `search_text` | `std::string` | `""` | [Marked](#searching-and-highlighting-code) wherever it occurs in view |
| | `search_flags` | `std::vector<std::string>` | `[]` | How `search_text` matches: `match_case`, `whole_words` |
| | `gutters` | `std::vector<TextEditGutter>` | `[]` | [Columns](#gutters-and-line-numbers) left of the text: `name`, `type` (`string` or `icon`), `width` (`24`), `draw` (`true`) and `lines`, each `{"line": int, "text": string, "icon": string, "color": Vec4}` |
| `SyntaxColors` | `number_color`, `symbol_color`, `function_color`, `member_variable_color` | `Vec4` | `[0, 0, 0, 1]` | [Colors](#searching-and-highlighting-code) for numbers, symbols, a word before `(` and a word after `.` in the `TextArea` on its entity |
| | `keyword_colors` | `std::map<std::string, Vec4>` | `{}` | Words and their colors; opaque black colors nothing |
| | `member_keyword_colors` | `std::map<std::string, Vec4>` | `{}` | Words colored as keywords unless they come after a `.` |
| | `color_regions` | `std::map<std::string, Vec4>` | `{}` | Regions by `"start end"` keys of symbols, such as `"/* */"`; a key with no end, such as `"#"`, runs to the line's end |
| `CodeEditor` | `gutters_draw_line_numbers` | `bool` | `false` | Number the lines of the `TextArea` on its entity, in a [gutter](#gutters-and-line-numbers) |
| | `gutters_zero_pad_line_numbers` | `bool` | `false` | Pad the numbers with `0`s rather than spaces |
| | `gutters_line_numbers_min_digits` | `int` | `3` | The fewest digits the numbers take room for, `1` to `5` |
| | `gutters_draw_breakpoints_gutter`, `gutters_draw_bookmarks`, `gutters_draw_executing_lines` | `bool` | `false` | Show breakpoints, bookmarks and executing lines in the main gutter |
| | `breakpointed_lines`, `bookmarked_lines`, `executing_lines` | `std::vector<int>` | `[]` | The lines that have them, from 0 |
| | `line_length_guidelines` | `std::vector<int>` | `[]` | Columns, in widths of `0`, to draw a line down the text at |
| `StackBox` | `vertical` | `bool` | `false` | Lays its children out in a column instead of a row |
| | `alignment` | `std::string` | `"begin"` | Where they go when none expands: `begin`, `center` or `end` |
| `GridBox` | `columns` | `int` | `1` | Children per row, 1 to 1024 |
| `MarginBox` | | | | Fits its children in its rect less the theme's margins |
| `CenterBox` | `use_top_left` | `bool` | `false` | Center its children on its top-left corner instead of its center |
| `FlowBox` | `vertical` | `bool` | `false` | Columns that wrap to its height instead of rows that wrap to its width |
| | `alignment` | `std::string` | `"begin"` | Where each line's children go along it: `begin`, `center` or `end` |
| | `last_wrap_alignment` | `std::string` | `"inherit"` | Where the last line's children go when it isn't full: `inherit` (as `alignment`), `begin`, `center` or `end` |
| | `reverse_fill` | `bool` | `false` | Fill rows from the bottom up, or columns from the right |
| `PanelBox` | | | | Draws the theme's `panel` style box and fits its children inside its margins |
| `ScrollBox` | `horizontal_scroll_mode`, `vertical_scroll_mode` | `std::string` | `"auto"` | How it [scrolls](#scrolling) on each axis: `disabled` (no scrolling: it is as big as its children), `auto` (a scroll bar when they don't fit), `always`, `never` (scrolls, with no bar) or `reserve` (as `auto`, with room kept for the bar) |
| | `scroll_horizontal`, `scroll_vertical` | `int` | `0` | Pixels scrolled right and down; held to what its children leave at the next tick |
| | `scroll_horizontal_custom_step`, `scroll_vertical_custom_step` | `float` | `-1` | What its scroll bars step by; -1 for their own |
| | `scroll_deadzone` | `int` | `0` | Pixels a touch moves before it drags the scroll |
| | `follow_focus` | `bool` | `false` | Scroll to show a control inside it that gets focus |
| | `scroll_horizontal_by_default` | `bool` | `false` | The wheel scrolls across, and Shift with the wheel down |
| | `draw_focus_border` | `bool` | `false` | Draw its `focus` style box while it or a control inside it has focus |
| `SoundPlayer` | `stream` | `std::string` | `""` | Project path of a `.wav`, `.ogg`, `.mp3` or [`.audio.json`](#audio-streams) file; `""` plays nothing |
| | `volume_db` | `float` | `0` | Volume in dB, -80 or more |
| | `pitch_scale` | `float` | `1` | Speed and pitch, times the sound's own, 0.01 to 16 |
| | `playing` | `bool` | `false` | Whether it [plays](#audio). Setting it starts the sound from the beginning or stops it; the sound ending sets it to false |
| | `autoplay` | `bool` | `false` | Plays once the audio system first sees it |
| | `stream_paused` | `bool` | `false` | Holds its sounds where they are; clearing it resumes them |
| | `max_polyphony` | `int` | `1` | Sounds it may play at once, 1 to 64; playing again past this stops the oldest |
| | `bus` | `std::string` | `"Master"` | The bus it plays through, from the project's [bus layout](#bus-layouts); Master if there is no such bus |
| | `mix_target` | `std::string` | `"stereo"` | Which speakers play it in [surround](#surround-sound): `stereo` (the front pair), `surround` (every speaker) or `center` (the center speaker and the LFE). Stereo plays it on both |
| | `parameters` | `std::map<std::string, json::Value>` | `{}` | Its stream's [parameters](#stream-parameters): `switch_to_clip` for interactive music, `stream_<index>_volume_db` for a synchronized stream |
| `SoundPlayer2D` | `stream`, `volume_db`, `pitch_scale`, `playing`, `autoplay`, `stream_paused`, `max_polyphony`, `bus`, `parameters` | | | As `SoundPlayer`'s; it plays at the entity's `Transform2D` |
| | `max_distance` | `float` | `2000` | Pixels from the listener beyond which it is silent, 1 or more |
| | `attenuation` | `float` | `1` | How fast it fades with distance: volume is (1 - distance / `max_distance`) to this power |
| | `panning_strength` | `float` | `1` | Times the project's `audio.panning_strength_2d`; 0 for no panning |
| | `zone_mask` | `int` | `1` | `Zone2D` layers, as bits, whose `bus_override` changes its bus while it is inside one; 0 ignores areas |
| `Listener2D` | `current` | `bool` | `false` | Hear `SoundPlayer2D` sounds from this entity's `Transform2D`, turned with it. The first current one by ID is used; with none, the middle of the viewport |
| `NetSpawner` | `spawnable_scenes` | Array of strings | `[]` | Prefab or scene files whose instances it [spawns](networking.md#replication) on every peer |
| | `spawn_path` | Entity reference | `null` | The entity whose `Transform2D` or `Transform3D` children it spawns and despawns |
| | `spawn_limit` | `int` | `0` | How many it may have spawned at once; 0 for no limit |
| `NetSync` | `root_path` | Entity reference | `null` | The entity whose properties it [replicates](networking.md#replication); null for its own |
| | `replication_interval` | `double` | `0` | Seconds of world time between syncs of its `"always"` properties; 0 for every tick |
| | `delta_interval` | `double` | `0` | Seconds of world time between looks for changes to its `"on_change"` properties; 0 for every tick |
| | `public_visibility` | `bool` | `true` | Visible to every peer, not only those set visible in code |
| | `visibility_update_mode` | `std::string` | `"idle"` | When visibility filters are checked again: `"idle"` (each tick), `"physics"` (after physics) or `"none"` |
| | `properties` | Array of objects | `[]` | Each `{"path": "Component/field", "spawn": true, "replication_mode": "always"}`; `replication_mode` is `"never"`, `"always"` or `"on_change"` |
| `NetPredict` | `function` | `std::string` | `""` | The [prediction](networking.md#prediction-and-lag-compensation) function that runs an input, as the game's code named it with `add_prediction` |
| | `controller` | `int` | `0` | The peer whose inputs drive it; 0 for the server's own |
| | `state` | Array of strings | `[]` | What the server sends back: `"Component/field"` paths, or parts of one |
| | `tolerance` | `float` | `0.01` | The largest difference between the prediction and the server's state taken as right |
| | `history` | `int` | `64` | The most inputs kept waiting for the server, 1 to 1024 |
| | `interpolation` | `float` | `0.1` | Seconds other peers show it behind the server, blended between states; 0 shows the newest |
| | `enabled` | `bool` | `true` | Predicts and sends states |
| `NetRewind` | `seconds` | `float` | `1` | How far back the server keeps its place, for [lag compensation](networking.md#prediction-and-lag-compensation) |

`engine.describe` lists every registered component with its defaults, including ones a game adds.

## Parent transforms

An entity listed in another's `Transform2D` `children` is placed in its parent's space: its
`position`, `rotation`, `scale` and `skew` are its own, and its global transform is its parent's
global transform times its own. An entity no one lists is a root, placed in the world.
[examples/parent-transforms](../../examples/parent-transforms/) has a boat with a mast, a flag, a
cannon and a deck.

```json
"boat": {"components": {"Transform2D": {"children": ["mast"], "position": [120.0, 120.0]}}},
"mast": {"components": {"Transform2D": {"children": ["flag"], "position": [-4.0, -18.0]}}},
"flag": {"components": {"Transform2D": {"position": [6.0, -9.0]}}}
```

- **Drawing.** Each root draws in the order entities were made, followed by its children in the
  order its list gives and theirs after them, so a child draws over its parent. `z_index` is added
  to the parents', and the sum is held to -4096 to 4096; with `sort_order_relative` off, an entity's
  `z_index` is the whole of it, and its children add theirs to it. A parent's `Sprite2D` or
  `TileLayer2D` passes on its `visible` and `modulate` (`own_tint` stays its own); a `Emitter2D` or
  `GpuEmitter2D` passes on `visible` and `z_index`. Sprites, tile layers, particles, occluders and
  lights draw where their global transforms put them.
- **Top level.** An entity with `top_level` keeps its parent, but its transform is its global
  one: moving the parent leaves it where it is, and what it holds is placed in its space. It
  draws with what it holds after the rest of its tree and before
  roots made later, top-level entities in tree order, and takes neither its parents' `sort_order`
  nor their `tint`; hiding a parent still hides it. A body with `top_level` is where its own
  transform says.
- **Physics.** Bodies, areas and joints are where their global transforms put them, and a parent
  that moves moves the bodies in it. The physics step writes a `RigidBody2D`'s motion back by
  setting the body's global transform: its own transform becomes what puts it where Box2D says.
  A `CharacterMover2D` slides in the world and is put back in its parent's space. A body or
  area takes the shapes of its own entity, then those of its children that have a
  `Collider2D` or `PolygonCollider2D` and no body or area of their own, placed by their
  transforms; hits and events name the
  body. A character moves as the first of its shapes. Shapes and light textures don't lean
  with `skew`.
- **Sound and particles.** `SoundPlayer2D`, `Listener2D`, `Emitter2D` and
  `GpuEmitter2D` work from global transforms; particles with `local_space` move with the emitter's.
- **Rules.** A child needs a `Transform2D`, has one parent and is never its own ancestor. `scene
  validate` reports each broken rule at the entry's JSON Pointer, and a command that would break
  one fails and changes nothing:

  ```json
  {"code":-32002,"data":{"path":"/entities/flag/components/Transform2D/children/0"},"message":"/entities/flag/components/Transform2D/children/0: \"boat\" is an ancestor of \"flag\", so it can't be its child"}
  ```

- **Commands.** [`entity.get`](commands.md#entityget) adds a child's `parent` and `global`
  transform. [`entity.destroy`](commands.md#entitydestroy) destroys the entity's `Transform2D` and
  `Widget` children with it, and takes destroyed entities out
  of the lists of parents that stay.
- **Not yet.** Node2D and Control entities in one tree.

## Paths

`Spline2D` and `Spline3D` are paths: a curve through `points`, each with a `position` and
`in` and `out` handles relative to it (`[0, 0]` or `[0, 0, 0]` for a sharp corner), joined by cubic
Bézier segments. The curve is baked, each segment halved until its pieces are no
longer than `bake_interval`. An entity with a
`SplineFollower2D` or `SplineFollower3D` in a path's `Transform2D` or `Transform3D` `children` sits
`progress` along its curve: each tick the `path_follow` system, after animations and before physics,
wraps its `progress` and sets its transform's position and rotation.

```json
"track": {"components": {
  "Transform3D": {"children": ["cart"]},
  "Spline3D": {"closed": true, "points": [
    {"position": [0, 0, 3], "in": [2, 0, 0], "out": [-2, 0, 0]},
    {"position": [-4, 0, 0], "in": [0, 0, 2], "out": [0, 0, -2]},
    {"position": [0, 1, -3], "in": [-2, 0, 0], "out": [2, 0, 0]},
    {"position": [4, 0, 0], "in": [0, 0, -2], "out": [0, 0, 2]}
  ]}
}},
"cart": {"components": {
  "Transform3D": {},
  "SplineFollower3D": {"progress": 2.5, "rotation_mode": "oriented"}
}}
```

| Component | Fields (defaults) |
| --- | --- |
| `Spline2D` | `points` (`position`, `in`, `out`), `bake_interval` `5` pixels |
| `Spline3D` | `points` (`position`, `in`, `out`, `tilt` `0`: radians the up vector turns about the way the curve goes there), `closed` `false` (a segment back to the first point), `bake_interval` `0.2` meters, `up_vector_enabled` `true` (up vectors carried along the curve as a parallel transport frame; without them y is up) |
| `SplineFollower2D` | `progress` `0` (pixels along the curve), `h_offset` and `v_offset` `0` (along and across it), `rotates` `true` (turned to face the way it goes; otherwise the offsets are the world's axes and the rotation is left alone), `cubic_interp` `true`, `loop` `true` |
| `SplineFollower3D` | `progress` `0` (meters), `h_offset` and `v_offset` `0` (along its x and y), `rotation_mode` `"xyz"`, `use_model_front` `false` (+z faces the way it goes rather than -z), `cubic_interp` `true`, `loop` `true`, `tilt_enabled` `true` |

- **Progress.** With `loop`, progress goes round: past the end it comes back from the start, and
  below zero from the end. Without, it stops at the ends. The system writes the wrapped value
  back, so an `Animator` track or gameplay code can keep adding to it.
- **Rotation.** `SplineFollower3D`'s `rotation_mode` sets how it turns: `"none"` leaves it unturned,
  `"y"` turns it only about y, `"xy"` about y and x, `"xyz"` as the curve's up vectors say, and
  `"oriented"` faces it the way the curve goes with y up. With `tilt_enabled`, the curve's tilt
  rolls it after. Its `scale` is left as it is.
- **Checks.** [`scene validate`](cli.md#scene-validate) and exports report a follower whose
  parent has no path of its kind, and `"oriented"` on a `Spline3D` without up vectors.
- **Commands.** [`path.get`](commands.md#pathget) returns a curve's length, the position and
  rotation at offsets or ratios along it, and its nearest point to another.

A [`SolidExtrusion3D`](#csg-shapes) in `"path"` mode pushes its polygon along a `Spline3D`.
[examples/paths](../../examples/paths/) laps a cart round a rail.

### Spline meshes

A `SplineMesh3D` bends a model along a `Spline3D`'s curve, as Unreal's `SplineMeshComponent`: a
road, a pipe, a fence or a rail laid from one model. Its `forward_axis` goes along the curve from
`start` to `end` meters, in copies end to end (`"tile"`, as many whole copies as fit, each
squeezed or stretched a little to fill the stretch) or one copy (`"stretch"`). Across the curve the
model's other axes follow the curve's right and up vectors, scaled from `start_scale` to
`end_scale` and rolled from `start_roll` to `end_roll` (added to the curve's tilt); normals and
tangents bend with it. It draws in the path's space, where the path is: its own `Transform3D` is
not used, but hiding it hides the mesh.

```json
"road": {"components": {
  "Transform3D": {},
  "Spline3D": {"points": [
    {"position": [0, 0, 0], "out": [0, 0, -4]},
    {"position": [6, 1, -12], "in": [0, 0, 4]}
  ]},
  "SplineMesh3D": {"mesh": "models/road.obj", "end_scale": [0.6, 1]}
}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `mesh` | `""` | The model file it bends, as `Model3D`'s `mesh` |
| `path` | none | The entity whose `Spline3D` it bends along; none: its own, else its `Transform3D` parent's |
| `forward_axis` | `"z"` | The model's axis laid along the curve: `"z"` (x across, y up), `"x"` (z across, y up) or `"y"` (x across, z up) |
| `mode` | `"tile"` | `"tile"` or `"stretch"` |
| `start`, `end` | `0`, `-1` | Meters along the curve; an `end` below 0 is the curve's end |
| `start_scale`, `end_scale` | `[1, 1]` | Across and up, at the start and end |
| `start_roll`, `end_roll` | `0` | Radians about the curve at the start and end |
| `layers` | `1` | Render layers, as `Model3D`'s |
| `cast_shadow` | `"on"` | As `Model3D`'s |

- **Materials.** The model's materials, or the entity's `Surface3D` in their place.
- **Limits.** At most 4096 copies, and each of the model's surfaces at most a mesh's vertex limit
  in all its copies. A copy bends only at its vertices, so a model needs rings of vertices along
  its length to follow a curve smoothly, the more so in `"stretch"`.
- **Problems.** Drawing reports a `SplineMesh3D` with no `mesh`, a model that doesn't load, no
  path, a model with no length along `forward_axis`, an `end` not after `start` and too many
  copies, and draws nothing for it.
- **Commands.** [`spline_mesh.get`](commands.md#spline_meshget) returns the stretch it covers, its
  copies, vertices, triangles and bounds. The model is bent again only when it, the curve or the
  `SplineMesh3D` change.

[examples/spline-mesh](../../examples/spline-mesh/) lays a road and a guard rail along a curve.

## 3D nodes

The 3D world is made of components. Units are meters, y points up, and a camera or light looks down
its entity's -z. A `Transform3D` with `children` places them in its space: they move, turn, scale
and hide with it. A cycle is broken at the entity made first, and `scene validate` reports it.

Games, `slash-cli run` and [`frame.capture`](commands.md#framecapture) draw the 3D world through
its current `Camera3D` (the first with `current` set, else the first one, in tree order), under
every canvas, so sprites and controls draw over it. A world
with no `Camera3D` draws no 3D. Between ticks, entities are drawn part of the way from where
they were to where they are, as sprites are. `frame.capture`'s `drawn` counts `meshes`.

```json
"crate": {"components": {
  "Transform3D": {"position": [0, 0.5, 0], "rotation": [0, 0.5, 0]},
  "Model3D": {},
  "BoxGeometry": {"size": [1, 1, 1]},
  "Surface3D": {"albedo_color": [0.85, 0.2, 0.15, 1], "roughness": 0.6}
}}
```

[examples/scene-3d](../../examples/scene-3d/) is a lit table with a crate, a ball and a ring,
[examples/shadows-3d](../../examples/shadows-3d/) a courtyard where the sun, a lamp and a
flashlight cast shadows, [examples/models-3d](../../examples/models-3d/) a house loaded from a
glTF file, [examples/obj-models](../../examples/obj-models/) a lamp post from an OBJ file,
[examples/fbx-models](../../examples/fbx-models/) a windmill from an FBX file and
[examples/blend-models](../../examples/blend-models/) a toadstool from a Blender file.

### Meshes

`Model3D` draws its entity's primitive mesh, colored by its `Surface3D` or, with
none, a default material (white, rough and lit). Its `layers` (default `1`) are render
layers: a camera whose `layer_filter` and a light whose `lit_layers` share a bit with them see
it and light it, and a light whose `shadow_caster_mask` shares one gets its shadow.

Its `cast_shadow` (default `"on"`): `"on"` casts
shadows, culling faces as its material does; `"double_sided"` casts from both sides of every
face; `"shadows_only"` casts but isn't drawn; `"off"` casts none. A mesh on layers the camera
doesn't see still casts. Alpha-blended meshes cast no shadow, and alpha scissor ones cast only
where their pixels are kept.

Its `lighting_mode` (default `"static"`) and `lightmap_texel_scale` (default `1`) say how it is lit:
a `"static"` mesh is baked into a [BakedLighting3D's lightmap](#baked-lightmaps) and lit by it, with
`lightmap_texel_scale` times the texels; a `"dynamic"` mesh isn't baked but takes its ambient light
from the BakedLighting3D's [light probes](#light-probes), and a `"disabled"` one from neither. A
[VoxelLighting3D](#voxelgi) voxelizes `"static"` meshes too, plots `"dynamic"` ones into its light
as they move, and lights every other mesh in its box.

Its `lod_bias` (default `1`): a model's surfaces pick
their [LODs](#mesh-lods) as if the entity were that many times larger.

Its `virtualized` (default `false`) is a research feature of SlashEngine's own: a model's
surfaces draw as a hierarchy of clusters cut for the camera, each part as fine as its distance
needs, in place of their LODs ([virtualized-geometry.md](virtualized-geometry.md)).

Its `blend_shapes` (default `{}`) sets its model's [blend shapes](#blend-shapes) by name.

Its `skip_occlusion` (default `false`): [occluders](#occlusion-culling) never
hide the mesh.

Its `material` (default `""`) replaces the surface: a
`.standard_material.json` file, or a `.material.json` file with `"shader_type": "spatial"`, a game's
own [spatial shader](#spatial-shaders), which then colors the mesh in place of its
`Surface3D` or its model's materials. `material_params` (default `{}`) sets that
material's params, as `Sprite2D`'s does for canvas materials. `slash-cli scene validate` reports
an override that isn't one of those files.

The primitive meshes have corners, normals, tangents and texture coordinates that a texture
wraps in the usual way. An entity has at most one.
Meshes of equal settings share one mesh on the GPU.

| Component | Fields (defaults) |
| --- | --- |
| `BoxGeometry` | `size` `[1, 1, 1]`; `subdivide_width`, `subdivide_height`, `subdivide_depth` `0` |
| `SphereGeometry` | `radius` `0.5`, `height` `1`, `radial_segments` `64`, `rings` `32`, `is_hemisphere` `false` |
| `CylinderGeometry` | `top_radius` `0.5`, `bottom_radius` `0.5` (`0` for a cone), `height` `2`, `radial_segments` `64`, `rings` `4`, `cap_top` and `cap_bottom` `true` |
| `CapsuleGeometry` | `radius` `0.5`, `height` `2` (end to end), `radial_segments` `64`, `rings` `8` |
| `PlaneGeometry` | `size` `[2, 2]`, `subdivide_width` and `subdivide_depth` `0`, `center_offset` `[0, 0, 0]`, `orientation` `"y"` (the axis it faces: `"x"`, `"y"` or `"z"`) |
| `QuadGeometry` | as `PlaneGeometry`, with `size` `[1, 1]` and `orientation` `"z"` |
| `PrismGeometry` | `left_to_right` `0.5` (where the top edge sits across), `size` `[1, 1, 1]`, subdivisions as `BoxGeometry` |
| `TorusGeometry` | `inner_radius` `0.5`, `outer_radius` `1` (they can't be equal), `rings` `64`, `ring_segments` `32` |

Every primitive also has `flip_faces` (`false`), which turns it inside out, as for a skybox.

### Models

`Model3D`'s `mesh` (default `""`) names a model by project path: a glTF 2.0 `.gltf` file, with
its buffers and images in files beside it or in data URIs, a `.glb` file holding everything, a
Wavefront [`.obj` file](#obj-models), an [`.fbx` file](#fbx-models), a [Blender `.blend`
file](#blender-models), a [USD or Alembic file](#usd-and-alembic-models) or a [`.model.json`
recipe](#model-recipes). The entity draws the model's
meshes in place of a primitive mesh, read:

```json
"house": {"components": {
  "Transform3D": {"position": [0, 0, -3]},
  "Model3D": {"mesh": "models/house.gltf"}
}}
```

- Each node of the model's scene that has a mesh draws it where the node's transforms place it,
  in the entity's space. glTF's units are meters with y up.
- A node with `EXT_mesh_gpu_instancing`, as Blender's geometry nodes and Houdini export scattered
  copies, draws its mesh at each instance's `TRANSLATION`, `ROTATION` and `SCALE` in its space and
  never at itself: each instance is a node of its own under it, named after it and its number
  (`Tree_0`, `Tree_1`), drawing the mesh as any other part, so collision hints, LODs, lightmaps and
  [`model.cleanup`](commands.md#modelcleanup) take it and written models keep it as a plain node.
  Other instance attributes are left out. [examples/gltf-instances](../../examples/gltf-instances/)
  loads an orchard.
- Each glTF material becomes a `Surface3D`: the base color factor and texture as the albedo, the
  metallic and roughness factors times the metallic-roughness texture's blue and green channels,
  the normal map and its scale, the emissive factor or texture, `alphaMode` (`"BLEND"` is
  `"alpha"`, `"MASK"` is `"alpha_scissor"` at `alphaCutoff`), `doubleSided` as `cull_mode`
  `"disabled"`, and the base color texture's sampler as `filter` and `repeat`. Linear
  colors are turned to sRGB. `KHR_materials_emissive_strength`, `KHR_materials_unlit`,
  `KHR_texture_transform` and `KHR_materials_pbrSpecularGlossiness` (its diffuse color and
  glossiness) are read too.
- A primitive with vertex colors multiplies them into its albedo, and one with no material gets
  a default material.
- A `Surface3D` on the entity replaces every material of the model.
- Models keep clockwise front faces, a primitive with no normals gets one per face, and
  one with texture coordinates but no tangents gets MikkTSpace's. `KHR_mesh_quantization`
  attributes are read.
- Skins deform their meshes and animations move the model's nodes, as
  [skeletons and model animations](#skeletons-and-model-animations) says.
- Points and lines are left out, since only triangles draw, and so are cameras, `KHR_lights_punctual`
  lights and morph targets. A file that requires any other extension, such as Draco or meshopt
  compression, is refused, naming it.

Images are PNG, JPEG, BMP or KTX2 files, as [textures](#textures) are. Entities drawing one model
share its meshes and textures on the device, and the model reloads when its file changes.
[`model.inspect`](commands.md#modelinspect) lists what a model holds without drawing it, and
`slash-cli scene validate` takes a `.gltf`, `.glb`, `.obj`, `.fbx` or `.blend` file and checks it as
`Model3D` loads it.

#### Mesh LODs

Every model's surfaces get coarser versions when they load, with
meshoptimizer 1.0:

- Corners at one position merge where their texture coordinates, tangent sign, colors and
  normals (within 20 degrees) agree, so seams stay sharp and smooth areas simplify.
- Each LOD has about half the triangles of the one before, with borders locked, until one would
  keep more than three quarters of them, the simplifier can't, or its error would pass the
  surface's size. Skinned surfaces are simplified in their rest pose, with more regular
  triangles. Surfaces of 8 triangles or fewer get none.
- Each LOD keeps the error it was made with, in the surface's units: how far it may be off.
- A lightmapped mesh's LODs are made from its unwrapped vertices, after the
  unwrap.

Drawing picks a LOD per surface each frame: the coarsest whose error, times the entity's largest
scale and its `Model3D`'s `lod_bias` (default `1`), over its distance from the camera to the
mesh's bounds, comes to no more than project.json's
[`rendering.lod.threshold_pixels`](project-format.md#mesh-lods) (default `1`) of the view's
width. Shadow maps draw the LOD the camera sees, and reflection probes pick their own from where
their cube is drawn, by their `mesh_lod_threshold` over the atlas's cube size. `lod_bias` above
`1` keeps detail further away; a threshold of `0` draws every mesh in full.

```json
"boulder": {"components": {
  "Transform3D": {"position": [0, 0, -30]},
  "Model3D": {"mesh": "models/boulder.obj", "lod_bias": 2.0}
}}
```

[`model.inspect`](commands.md#modelinspect) gives each mesh's triangles at every LOD, and
[`frame.capture`](commands.md#framecapture)'s `drawn` counts the meshes drawn at a coarser one
as `lods`. Primitive meshes, CSG shapes, `BlockMap3D`s and terrains have no LODs.

#### Visibility ranges and HLODs

`VisibilityRange3D` draws an entity's meshes only within a range of distances from the camera,
measured to the entity's global origin:

| Field | Default | Meaning |
| --- | --- | --- |
| `begin` | `0` | Hidden while the camera is nearer than this |
| `end` | `0` | Hidden from this distance on; `0` for no far end |
| `parent` | `null` | A stand-in entity: this one draws only while the camera is nearer the stand-in than the stand-in's `begin` |

A hidden entity casts no shadow either. With `parent`, a group of models hands over to one coarse
stand-in further away (a hierarchical LOD): the stand-in's `begin` is where it takes over, and
each model's `parent` names it. A `parent` without its own `VisibilityRange3D` is ignored.

[`hlod.build`](commands.md#hlodbuild) makes the stand-in: it merges the group's models into one
`.glb` at a coarser LOD, one surface per material, and sets up both sides.

```json
"village_hlod": {"components": {
  "Transform3D": {"position": [0, 1.75, 0]},
  "Model3D": {"mesh": "main.village_hlod.glb"},
  "VisibilityRange3D": {"begin": 30}
}},
"house_1": {"components": {
  "Transform3D": {"position": [-5, 0, -2]},
  "Model3D": {"mesh": "models/house.model.json"},
  "VisibilityRange3D": {"parent": "village_hlod"}
}}
```

[`frame.capture`](commands.md#framecapture)'s `drawn` counts the meshes a range hid as
`out_of_range`.

#### Mesh blending

`MeshBlend3D` blends an entity's meshes into the other blending meshes they cross, in the
`clustered` renderer: where two meet on screen, each one's surface fades into the other's across
the seam instead of meeting at a hard line, so a boulder grows out of the ground, a wall meets a
floor without a crease and road pieces run into each other. It works on any mesh an entity draws
(a primitive, a model's surfaces, `ModelInstances3D`, `Foliage3D`, a terrain, or CSG shapes
with it on their group's root) and
with any other blending mesh, whatever drew it.

| Field | Default | Meaning |
| --- | --- | --- |
| `enabled` | `true` | Whether its meshes blend |
| `profile` | `"medium"` | The [profile](project-format.md#mesh-blending) it starts from: `small` (0.06 m), `medium` (0.1 m), `large` (0.2 m), `extra_large` (0.3 m) or one the project adds |
| `size` | `0` | How far each side of a seam the blend reaches, in meters; `0` takes the profile's |
| `sharpness` | `0` | How steep the blend is: `1` across the whole size, `2` across half of it; `0` takes the profile's |
| `noise` | `-1` | How much world-space noise breaks up the seam's line, `0` to `1`; below `0` takes the profile's |
| `bias` | `0` | Added to the profile's lean, `-1` to `1`: the side with the higher bias spreads onto the other (moss creeping up a rock) |
| `strength` | `1` | Times the profile's strength; `0` leaves its seams hard |
| `group` | `0` | Entities in the same group (above `0`) never blend with each other, as one entity's meshes don't; `0` is a group of its own |
| `blend_layers`, `blend_mask` | `1`, all | The blend layers it is on, and those it blends with: two meshes blend only when each one's mask shares a bit with the other's layers |

Two meshes meeting take one size between them, by the project's `size_rule` (the smaller, by
default, as MeshBlend's plugin does, so a small pebble doesn't smear the ground around it), their
average sharpness and noise, and the weaker strength. A seam between surfaces at an angle (a wall
on a floor) narrows by the project's `slope_factor`. Each side mirrors the other's color across
the seam, so the two meet halfway; blended (alpha) materials and a spatial shader with a
`vertex()` function don't blend, and the compatibility renderer draws none.

```json
"boulder": {"components": {
  "Transform3D": {"position": [-1, 0.15, 0]},
  "Model3D": {}, "SphereGeometry": {"radius": 0.7, "height": 1.4},
  "MeshBlend3D": {"profile": "large", "noise": 0.6, "bias": 0.4}
}},
"ground": {"components": {
  "Model3D": {}, "BoxGeometry": {"size": [8, 0.2, 6]},
  "MeshBlend3D": {}
}}
```

The search, the noise's scale, the distance fade, the debug views and the profiles are
project.json's [`rendering.mesh_blend`](project-format.md#mesh-blending), and a pipeline file's
`mesh_blend` pass turns it off. [examples/mesh-blend-3d](../../examples/mesh-blend-3d/) blends a
boulder and a wall into a meadow.

#### Model collision

A model says what it collides as with import hints on its nodes' names (an OBJ file's
objects, a glTF or FBX file's nodes, a `.blend` file's objects):

| Hint | Collides as | Draws |
| --- | --- | --- |
| `-col` | its triangles, a `concave_polygon` shape | yes |
| `-convcol` | their convex hull, a `convex_polygon` shape | yes |
| `-colonly` | its triangles | no |
| `-convcolonly` | their convex hull | no |

A hint is matched in any case: at the end of the name after `-` or `_`, once
trailing digits and dots are dropped, or anywhere after `$` (`Wall-COL.001` is `Wall_001` colliding
as its triangles). The name keeps the rest. A convex hull is one hull of all the node's corners. A
node with no mesh, such as a recipe's point, makes no collision.

```json
"yard": {"components": {
  "Transform3D": {},
  "Model3D": {"mesh": "levels/yard.obj"}
}}
```

A `Model3D` whose model has collision collides as it, with no other components, as
a `StaticBody3D` above the mesh would: it is a static body of those shapes, on
collision layer and mask 1, with no friction or bounce changes. On an entity that is a body
already (`RigidBody3D`, `CharacterMover3D` and the rest), or a direct child of one, the shapes are
that body's, in the place the model is drawn, as a `Collider3D` there would be. Collision
follows the model when its file changes.

A model without hints gets collision from [`model.cleanup`](commands.md#modelcleanup)'s
`collision`. [`model.inspect`](commands.md#modelinspect) lists it apart from the parts, and
[`model.cleanup`](commands.md#modelcleanup) and `write_glb` keep it in the `.glb` files they write
as nodes named with those hints.

#### OBJ models

An `.obj` file is read, with its `.mtl` material libraries beside it:

- Each `o` object is a mesh, named by its `o` line (`"Mesh"` before the first), and each run of
  faces between `usemtl` lines is a surface of it. `g` groups are left alone.
- Faces are fans of triangles from their first corner, and corners may count back from the
  latest vertex with negative indices. A vertex's color after its position (`v x y z r g b`) is
  kept, though the material doesn't show it.
- A surface without normals gets smooth ones by its smoothing groups: corners at the same
  position in a group share the sum of their faces' normals. Faces are smooth until `s off`,
  which makes them flat; any other `s` line after it starts a new group. A surface with texture
  coordinates gets MikkTSpace's tangents; one without, stand-in tangents.
- `mtllib` names a library relative to the model, and `usemtl` a material in the latest one;
  faces before any `usemtl` in an object get a default material. Each material becomes a
  `Surface3D`: `Kd` is the albedo color; `Ks`'s brightest channel, or `Ns` after it as `(1000 -
  Ns) / 1000`, is the `metallic`; `d`, or `1 - Tr`, is the albedo's alpha, with `transparency`
  `"alpha"` below 0.99; `map_Kd` is the albedo texture, `map_Ks` the metallic one, `map_Ns` the
  roughness one and `map_bump` the normal map. Ambient colors and other keywords are left out.
  Texture paths are relative to the library, with backslashes read as slashes.
- A library that can't be read, or that is malformed (a color before any
  `newmtl`, or one with too few numbers), leaves its materials out, and a texture outside the
  project folder or not a texture file is left out of its material. The model still loads, and
  `scene validate` reports each of them with its line.

#### FBX models

An `.fbx` file, binary or ASCII, is read with ufbx:

- Lengths become meters and axes y up, whatever units and axes the file was written in, and each
  node's geometric transform and pivots are applied to its mesh.
- Each node with a mesh draws it where the node's transforms place it, in tree order. Polygons
  become triangles, and each material on a mesh is a surface of it. A mesh without normals gets
  smooth ones; one with texture coordinates but no tangents gets MikkTSpace's, one without,
  stand-in tangents.
- Vertex colors multiply into the albedo on every material, and a surface with vertex colors and no
  material gets one that shows them.
- Each material becomes a `Surface3D`: the base color times its factor as the albedo color,
  turned to sRGB; the base color texture, its UV transform as `uv_offset` and `uv_scale`,
  `repeat` only if it wraps both ways, and `transparency` from its alpha (`"alpha"` if some of
  it is partly clear, `"alpha_scissor"` if it is only clear or opaque); the PBR metalness and
  roughness (1 under a texture, which is read from its red channel); the normal map and its
  scale; and the emission color, with the emission factor as its energy, or the emission
  texture. Ambient occlusion and separate transparency textures are left out.
- Textures carried in the file are used as they are. Others are looked for as named, relative to
  the model, then by file name in the model's folder and the folders under it
  (`textures`, `Textures`, `images`, `Images`, `materials`, `Materials`, `maps`, `Maps`, `tex`,
  `Tex`), then in each folder above it up to the project's. A texture that isn't found, isn't a
  PNG, JPEG, BMP or KTX2 file, or doesn't decode is left out of its materials; the model still
  loads, and `scene validate` reports it, with the warnings ufbx gives about the file.
- The file's nodes are the model's, named as glTF nodes are (a node with no name is `Mesh` if it
  has a mesh, `Camera3D` if it has a camera, else `Node`). A mesh's first skin deformer is its
  skin: each cluster's bone is a joint, with the cluster's geometry-to-bone matrix as its inverse
  bind, and each vertex takes its four largest weights, or eight when a vertex of the skin has more
  than four, normalized.
- Each animation stack is an animation, baked into linear keys 30 times a second
  (any curve interpolation, Euler rotations in any order), as long as the
  stack's end and named and looping as glTF animations are. Tracks that only hold a node where it
  is, and tracks on a skinned mesh's own node, are left out.
- Cameras, lights and blend shapes are left out.

#### Blender models

A `.blend` file is imported through Blender: the engine never reads it, but runs the
artist's own Blender in the background (`blender --background --python-expr ...`), which opens
the file and exports it as a `.glb` file with default import options (y up, modifiers
applied, every object whether visible or not, materials, skins and actions, no vertex colors),
and reads that as a [glTF model](#meshes). No Blender code is linked into the engine or shipped
with a game.

- Blender is the program `SLASH_BLENDER_PATH` names, else the first of these that runs:
  `blender` on `PATH`, then where Blender's installers put it (`/Applications` and
  `~/Applications`, Homebrew and MacPorts on macOS; `C:\Program Files\Blender Foundation` on
  Windows; `/usr/bin`, `/usr/local/bin`, `/opt/blender/bin` and the Snap Store on Linux). It
  must be Blender 3.0 or later.
- The glTF is kept in the project's `.slash/imported/` folder, named after the file and a hash
  of its bytes (`.slash/imported/models/tree.blend-<hash>.glb`), with what Blender printed in a
  `.log` file beside it. It is used until the `.blend` file changes; then the model reloads,
  Blender converts it again and the files made before are removed. A conversion that fails
  gives Blender's last lines and names its log.
- Running a program needs the `build` capability: a session without it reads files converted
  before and reports the rest. `slash-cli export` converts every `.blend` file in the project
  and ships the glTF under the `.blend` file's name, so games never need Blender, and
  `slash-cli scene validate` converts the files it checks.
- Textures packed into the `.blend` file, or found where it names them, are carried inside the
  `.glb` file.

#### USD and Alembic models

USD files (`.usd`, `.usda`, `.usdc`, and `.usdz` with its textures zipped in) and Alembic files
(`.abc`) convert as [`.blend` files](#blender-models) do, through the artist's own Blender and kept
in `.slash/imported/`, except that Blender starts from an empty scene and imports the file with its
own USD or Alembic importer (`bpy.ops.wm.usd_import`, `bpy.ops.wm.alembic_import`) instead of
opening it. Blender's import defaults apply: a USD stage's up axis and meters per unit, its
`UsdPreviewSurface` materials and, from Blender 3.6, its skeletons; an Alembic file's meshes and
transforms, and the scene's frame range from its time samples. Blender plays Alembic motion
through cache modifiers and constraints, which the glTF export doesn't sample, so an Alembic file
comes in as it is at its first frame. No USD or Alembic code is linked into the engine or shipped
with a game.

```json
"kitchen": {"components": {"Model3D": {"mesh": "sets/kitchen.usdz"}, "Transform3D": {}}}
```

#### Model recipes

A `.model.json` file is a model written as text: named parameters, materials and parts, which the
engine builds into meshes when it loads the file, so `Model3D`'s `mesh`, `model.inspect` and exports
take it as they take a glTF file, and it reloads when it changes. Parts are [solid
shapes](#csg-shapes), combined as they are in a scene, so refining a prop means changing a number.
`slash-cli schema model` prints the schema with every field's doc, `slash-cli scene validate` checks
a recipe and `slash-cli scene format` writes it in canonical form.

```json
{
  "format": 1,
  "parameters": {"width": 1.4, "height": 0.75, "leg": "=width / 20"},
  "materials": {"oak": {"albedo_color": [0.55, 0.36, 0.2, 1]}},
  "parts": [
    {"name": "top", "shape": "box", "material": "oak", "size": ["=width", 0.05, 0.8],
     "bevel": 0.01, "position": [0, "=height - 0.025", 0]},
    {"name": "leg", "shape": "cylinder", "material": "oak", "radius": "=leg / 2",
     "height": "=height - 0.05", "position": ["=-width / 2 + 0.1", "=(height - 0.05) / 2", 0],
     "array": {"count": 2, "position": ["=width - 0.2", 0, 0]}}
  ]
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `format` | integer | required | `1` |
| `parameters` | object | `{}` | Numbers by name, each a number or an expression over the others |
| `materials` | object | `{}` | [`Surface3D`](#standardmaterial3d) fields by name, or a [material file](#material-files) by path, or one with fields changed (`extends`); texture fields name images by project path |
| `parts` | array | required | At least one part |
| `points` | array | `[]` | Attachment points, as below |
| `variants`, `quality` | object | `{}` | Named forms of the recipe, as [below](#variants-and-quality-tiers) |
| `checks` | object | `{}` | What the model must be: size, pivot, triangles and names, as [below](#model-checks) |
| `prop` | object | none | A prop kind's words and ranges, or the kind, seed and brief a recipe was made from, as [below](#prop-kinds); building the model ignores it |

Every number in a part, and every parameter, can be a string starting with `=`: an expression
over the parameters (`"=width / 2"`, `"=sin(angle) * r"`). A name
that isn't a parameter is reported with the closest one, and parameters that depend on
themselves are reported with the chain (`a -> b -> a`).

A part's fields:

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string | its shape | The node a top-level part becomes; copies are numbered from 2 (`leg`, `leg2`) |
| `shape` | string | `"combiner"` | `combiner` (only its children), `box`, `sphere`, `cylinder`, `torus`, `polygon`, `capsule` or `prism` |
| `operation` | string | `"union"` | `union`, `intersection` or `subtraction` with what came before it among its parent's children, as a CSG shape's |
| `material` | string | its parent's | A name in `materials`; shapes under it inherit it |
| `position`, `rotation`, `scale` | `[x, y, z]` | none | Placed in its parent's space; rotation in radians in YXZ order |
| `flip_faces` | bool | `false` | Turns its faces inside out (not on a combiner) |
| `array` | object | none | `count` copies (1 to 1024), each placed by the array's `position`, `rotation` and `scale` after the one before, so a rotation turns them round the parent's origin |
| `children` | array | `[]` | Parts combined with it in order, as a CSG shape's children |
| `model` | string | none | A top-level part only: another model file whose nodes go under its node, as below |

Shapes take the fields of the solid shape of that kind (`SolidBox3D`'s `size`, `SolidSphere3D`'s
`radius`, `radial_segments` and `rings`, `SolidCylinder3D`'s `radius`, `height`, `sides` and
`cone`, `SolidTorus3D`'s radii and sides, `SolidExtrusion3D`'s `polygon`, `mode`, `depth`, `spin_*`
and `path_*`, `smooth_faces`), with the same defaults and limits; a capsule takes
`CapsuleGeometry`'s `radius`, `height`, `radial_segments` and `rings` and a prism `PrismGeometry`'s
`size`, `left_to_right` and `subdivide_*`. A field the shape doesn't take is reported with the
fields it does. Beyond those:

- A box or cylinder's `bevel` (meters, default `0`) rounds its edges in `bevel_segments` steps
  (default 4, 1 to 16; 1 cuts them flat). A bevel more than half a box's smallest side, or more
  than a cylinder's radius or half its height, is reported; cones can't be beveled.
- A polygon in `"path"` mode is swept along its `path`, a [`Spline3D`](#paths)'s fields
  (`points` with `position`, `in` and `out`), in the part's own space.

Each top-level part, and each copy its array makes, becomes a node of the model placing a mesh
of one surface per material, made as a CSG root's mesh. Models get [LODs](#mesh-lods) as they load.
A part the CSG can't make, such as a polygon with no area or a shape cut away to nothing, is
reported at its pointer and left out. A recipe makes at most 4096 shapes in all (including model
parts and their array copies).
[examples/parametric-models](../../examples/parametric-models/) is a table and a vase.

Parts move by their node names, as any model's nodes do: a `Skeleton3D`'s `bone_rotations` turns
one about its own origin, so a door is a part placed at its hinge whose board is a child beside it.
Points are where other things attach in a scene: each becomes a node with no mesh, which a
[`BoneSocket3D`](#bone-attachments)'s `bone_name` follows and
[`model.inspect`](commands.md#modelinspect)'s brief form lists.

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string | required | Its node name, which no part or other point has, and which can't hold `.`, `:`, `@`, `/`, `"` or `%` |
| `part` | string | the model | A top-level part's node name (a copy's numbered one) to place it in and move with |
| `position`, `rotation` | `[x, y, z]` | none | Placed in its part's space, or the model's |

```json
"parts": [
  {"name": "door", "position": ["=-width / 2", "=height / 2", "=depth / 2"],
   "children": [{"shape": "box", "size": ["=width", "=height", 0.02], "position": ["=width / 2", 0, 0.01]}]}
],
"points": [{"name": "handle", "part": "door", "position": ["=width - 0.07", 0, 0.075]},
           {"name": "top", "position": [0, "=height", 0]}]
```

[examples/model-parts](../../examples/model-parts/) opens a cabinet's door and stands a lamp on
its top point.

A top-level part can instead be another model file, by project path: a recipe, glTF, OBJ, FBX or
`.blend` file. It takes only `name` (default the file's
name without its folders and suffix), `position`, `rotation`, `scale` and `array`; its model
brings its own shapes and materials.

```json
{"model": "props/crate.model.json", "position": [-0.7, 0.9, 0.3],
 "array": {"count": 3, "position": [0.7, 0, 0]}}
```

The part's node (`crate`, `crate2`, `crate3`) holds the file's nodes, named as they are there
unless the model already has the name, then numbered (`box2`); a model without nodes, as an OBJ
model, gets one per mesh. Its materials and images come along, shared between copies, and its
points, skins and bones too, so `Skeleton3D` and `BoneSocket3D` reach them by name; its
animations stay with the file. A file that doesn't load is reported at the part's `model`, as is
one that takes in the recipe itself, and parts nest at most 8 files deep. The recipe reloads
when one of its files changes. A model part can't be a child of another part.
[examples/composite-models](../../examples/composite-models/) builds a market stall of crates and
a lantern.

##### Variants and quality tiers

A recipe's `variants` are named options of it, such as a damaged crate or a winter tree, and its
`quality` holds tiers, such as `phone`, that an [export preset](project-format.md#export-presets)'s
`model_quality` picks. Each form changes the recipe: `parameters` sets parameters the recipe has,
`materials` sets fields of its materials (or adds one), and `parts` sets fields of every part of
that name, top-level or a child, or removes it with `null`. A path picks a variant after `::`,
wherever a model file goes: `Model3D`'s `mesh`, a model part's `model`, `model.inspect`'s `path`. A
variant shares its file, so it reloads with it.

```json
"variants": {
  "burnt": {"materials": {"pine": {"albedo_color": [0.1, 0.1, 0.1, 1]}},
            "parts": {"lid": null, "hole": {"radius": 0.4}}},
  "big": {"parameters": {"size": 2}}
},
"quality": {"phone": {"parameters": {"segments": 8}, "parts": {"bolts": null}}}
```

```json
"Model3D": {"mesh": "props/crate.model.json::burnt"}
```

Each form is checked as the recipe it makes, its errors at the form (`/variants/burnt/parts/lid:
the recipe has no part "lid"`), and so is a form that leaves no parts. An export whose preset
names a tier ships each recipe that has it as the tier makes it, without its `quality` and with
its variants applied after the tier; the rest ship as written. A tier no recipe has is reported
with the closest one. Only recipes have variants: `::` after another model file is reported.
[examples/model-variants](../../examples/model-variants/) burns a crate and ships it for phones.

##### Material files

A `.standard_material.json` file is one [`Surface3D`](#standardmaterial3d) in a file of
its own, so models share a material and its textures:
`format` (`1`) and the component's fields, texture fields naming images by project path.
`slash-cli schema standard_material` prints its schema; `scene validate` checks it and that its
textures decode, `scene format` writes it in canonical form, and exports check and ship it.
[`asset.generate`](commands.md#tileable-materials) makes tileable ones.

```json
{
  "albedo_texture": "materials/cobble_albedo.png",
  "format": 1,
  "normal_enabled": true,
  "normal_texture": "materials/cobble_normal.png",
  "roughness_texture": "materials/cobble_roughness.png"
}
```

A recipe's material is the file's path, or an object whose `extends` names the file and whose
other fields replace the file's:

```json
"materials": {
  "cobble": "materials/cobble.standard_material.json",
  "mossy": {"extends": "materials/cobble.standard_material.json", "uv1_scale": [2, 2, 2],
            "albedo_color": [0.6, 0.8, 0.5, 1]}
}
```

A variant's or tier's `materials` set fields over the file's in the same way, or name another
file. A file that can't be read or isn't a valid material is an error at the material
(`/materials/cobble: "materials/cobble.standard_material.json" could not be read: ...`); a path
that isn't a `.standard_material.json` file is one too. A recipe naming material files is built
where it is loaded, through `Model3D`, `model.inspect` or an export, which read them;
reloading follows them, as it follows model parts.
[examples/tileable-materials](../../examples/tileable-materials/) shares one between a wall and
steps.

##### Model checks

A recipe's `checks` say what the model must be for the files that count on it, and every
validation holds it to them: `slash-cli scene validate`, `project validate`, exports, and the asset
library before it keeps the recipe. Each failure is at the check's JSON Pointer.

| Field | Checks |
| --- | --- |
| `size` | `min` and `max`, each `[x, y, z]` meters, bounding the box its vertices fill at rest |
| `pivot` | `[x, y, z]`, where its origin is in that box, within 0.01 (0 the low side, 1 the high one; `[0.5, 0, 0.5]` stands on the ground, centered) |
| `max_triangles` | The most triangles it may draw |
| `materials` | Material names it must have |
| `nodes` | Node names it must have: parts and attachment points |
| `bones` | Bone names a skin of it must have; a node that is no skin's joint is reported so |
| `animations` | Animation names it must have |

```json
"checks": {"size": {"max": [0.4, 0.6, 0.4]}, "pivot": [0.5, 0, 0.5], "max_triangles": 2000,
           "materials": ["oak", "steel"], "nodes": ["seat", "post", "foot"]}
```

```text
/checks/size/max/1: the model is 0.75 m along y, more than 0.6
/checks/materials/0: the model has no material "oka" (did you mean "oak"?)
```

A variant or quality tier can have `checks` too, set over the recipe's field by field, so a crate
whose `open` variant drops its lid can name the nodes it keeps. Any other model file, a `.glb`
included, gets checks when it goes into the asset library (`asset.add`'s `checks`), which keeps
them with every version and in the project's `library.json`, where `asset.check` and `test.run`
check the project's copy again. [examples/model-checks](../../examples/model-checks/) breaks a
stool and a lamp.

##### Prop kinds

A prop kind is a recipe with a `prop` block, which says what a crate, a chair or a lamp post may
vary by and which words of a brief move it. The engine ships 16 (`slash::scene3d::builtin_prop_kinds`,
`engine/scene3d/src/prop_kinds.cpp`): containers (`crate`, `barrel`, `chest`, `sack`, `pot`), furniture
(`table`, `chair`, `stool`, `shelf`, `bed`), fixtures (`lamp_post`, `lantern`, `sign`, `fence_segment`)
and nature (`rock`, `stump`). Each stands on y = 0 with its origin at the middle of its footprint, has
the points `top` and `ground`, a `checks.max_triangles` budget and a top-level part whose name ends in
`-convcolonly`, its collision (load_model turns it into the model's collision and leaves it undrawn).
A word whose parts the built-in kinds' base collision no longer fits swaps it for one that does: it
`remove`s `collision-convcolonly` and `add`s an extra named `collision_<what>-convcolonly` (an open
chest's is as tall as its body, a hanging sign's are its post and its board), or only adds one where the
base collision stays right (a lamp post's `double`). The points belong to the kind's whole shape, and a
word that removes parts doesn't move them: `top` of a chest with no lid is where its lid's top would be.

```json
"prop": {
  "group": "containers",
  "primary": "body",
  "ranges": {"width": [0.5, 1.2], "height": [0.4, 1.1]},
  "slots": {"body": "wood", "trim": "iron"},
  "extras": {"bands": {"name": "bands", "shape": "box", "...": "..."}},
  "words": {
    "tall":       {"lean": {"height": 1}},
    "iron bands": {"add": ["bands"]},
    "no lid":     {"remove": ["lid"]},
    "shelves":    {"count": "shelves"}
  }
}
```

| Field | Meaning |
| --- | --- |
| `group` | `containers`, `furniture`, `fixtures`, `nature`, or `project` for a kind an agent saved |
| `primary` | The slot a material or color word with no slot after it applies to (keys of a JSON object sort, so a kind names it) |
| `ranges` | Parameters a brief and the seed move, each `[low, high]` with low not above high; the parameter's value must lie in it |
| `slots` | Materials of the recipe a brief may change, each with the material word it starts as, or `null` to keep the recipe's own material |
| `extras` | Top-level parts a word's `add` puts in; `parse_prop_kind` checks each as a part of the recipe (an unknown parameter or material is refused at `/prop/extras/<name>/...`) |
| `brief` | A recipe a kind or parts made: the brief it was read from (not a kind's field) |
| `words` | Phrases a brief may use, in lowercase words with one space between them: `lean` puts parameters at a fraction (0 to 1) of their range, `add` copies parts from `extras`, `remove` drops top-level parts (and the points that sit on them), `count` sets a parameter from the number written before the phrase ("three shelves", "3 shelves") |
| `kind`, `seed` | In a recipe a kind made: the kind's name and the seed it was drawn with (with `brief`, the only fields such a recipe keeps). A recipe made from parts keeps `seed` and `brief` too, since its brief-driven material files are made from both |

A brief is read in lowercase words, splitting at anything that is not a letter or a digit
(`slash::scene3d::read_prop_brief`). The kind's own phrases come first, longest first, then the
shared tables below, word by word. When two words set the same thing the later one wins and both
count as understood ("tall short" leans `height` to 0). A word of no table goes into `ignored`,
once; the stop words (`a`, `an`, `the`, `with`, `and`, `of`, `in`, `on`, `some`, `very`), the kind's
own name and its words and plurals ("crate", "crates", "lamp", "post") and punctuation are neither
understood nor ignored.

| Table | Words |
| --- | --- |
| Sizes, a lean on the parameters of that name the kind has (a word with none is ignored) | `tall` height 1, `short` height 0, `squat` height 0 and width 1, `wide` width 1, `narrow` width 0, `long` depth 1 (length 1 when the kind has a length and no depth), `small` and `large` every one of height, width, depth, radius and length at 0 or 1, `round` radius 1 |
| Materials, for the slot named right after the word ("iron trim"), else the `primary` one. A material word targets a slot named by one word (letters and digits), so a project kind's slot named with `_` can't be targeted by a brief | `wood`, `oak`, `pine`, `iron`, `brass`, `stone`, `marble`, `cloth`, `wicker`, `painted` |
| Colors, as a material word, the slot's word becoming the color itself (painted in it) | `red`, `orange`, `yellow`, `green`, `blue`, `purple`, `white`, `black`, `grey`, `gray`, `brown` |
| Age, the wish's age | `new` 0, `worn` 0.4, `weathered` 0.6, `old` 0.7, `ancient` 0.9 |
| Weather, kept in order | `rusty`, `mossy`, `dusty` |

A count phrase takes the number word (`one` to `twelve`) or digits (1 to 99) right before it,
rounded and held in the parameter's range. `make_prop_recipe(kind, wish, seed)` then draws every
ranged parameter in name order with splitmix64 seeded from the hash of the kind's name xor the seed,
so a lean moves no other draw, puts leaned and counted parameters where the wish says, and rounds to
0.001 (a parameter is drawn as a whole number, such as a count of shelves, only when its value and
both ends of its range are whole numbers, and is then drawn in `[low, high]`; otherwise it is a real
in its range). It adds and removes parts and writes the recipe with a `prop` block of just `kind`
and `seed` (`prop.generate` adds the `brief`, a string: the brief the recipe was read from, which
missing material files are made from again; a recipe made from parts has `brief` and `seed` and no
`kind`): the same kind, brief and seed always make the same file.

`prop_material(word, palette, seed)` (`slash/scene3d/prop.hpp`) writes the `.standard_material.json`
document for a material word of those tables; a word in no table is plain `painted`, since a project
kind's slot may hold any word. Albedo is sRGB in [0, 1], as `albedo_color` is, and so are the palette's colors:

| Word | Albedo | Roughness | Metallic |
| --- | --- | --- | --- |
| `wood` | 0.42 0.27 0.15 | 0.7 | 0 |
| `oak` | 0.36 0.23 0.12 | 0.65 | 0 |
| `pine` | 0.55 0.4 0.22 | 0.7 | 0 |
| `iron` | 0.35 0.35 0.37 | 0.45 | 1 |
| `brass` | 0.78 0.58 0.22 | 0.35 | 1 |
| `stone` | 0.46 0.45 0.42 | 0.85 | 0 |
| `marble` | 0.85 0.84 0.82 | 0.3 | 0 |
| `cloth` | 0.7 0.62 0.5 | 0.95 | 0 |
| `wicker` | 0.62 0.47 0.26 | 0.85 | 0 |
| `painted` | 0.85 0.8 0.7 (cream) | 0.55 | 0 |
| `red` | 0.7 0.1 0.08 | 0.55 | 0 |
| `orange` | 0.85 0.4 0.06 | 0.55 | 0 |
| `yellow` | 0.9 0.75 0.1 | 0.55 | 0 |
| `green` | 0.15 0.5 0.15 | 0.55 | 0 |
| `blue` | 0.12 0.25 0.7 | 0.55 | 0 |
| `purple` | 0.4 0.15 0.55 | 0.55 | 0 |
| `white` | 0.9 0.9 0.9 | 0.55 | 0 |
| `black` | 0.05 0.05 0.05 | 0.55 | 0 |
| `grey` (`gray`) | 0.5 0.5 0.5 | 0.55 | 0 |
| `brown` | 0.35 0.2 0.1 | 0.55 | 0 |

The seed scales the albedo by up to 4% either way (splitmix64 seeded with the hash of the word xor
`seed * 0x9e3779b97f4a7c15`), so two props differ a little; everything is rounded to 0.001, and
`metallic` 0 and `roughness` 1, the defaults, are left out. When the palette has a color within an
Oklab difference of 0.12 (`world::color_difference`, which counts that times 100) of the albedo, the
nearest such color replaces it.

`prop_paint(wish, model_path, slot_materials)` makes the `.paint.json` stack that ages a prop, or
nothing when the brief had no condition word. It is a 512-pixel stack of a base layer for each
slot (each filled with that slot's material's albedo, roughness and metallic and masked to the model
material of the slot's name, the first by name with no mask so no texel is left unpainted; slots sort by name) under a `weather`
layer. The layer sets `age` only for an age word, and `rust`, `moss` or `dust` to 1 for `rusty`,
`mossy` or `dusty`; what it leaves out takes the weather layer's defaults. A recipe builds one
material for slots whose materials are equal, named for the first, so slots that share a word need
materials that differ if each is to have its own mask; `prop.generate` leaves out the layers that
mask a material its model lacks before it bakes.

#### Skeletons and model animations

A glTF or FBX model's nodes are its bones: its
skins deform their meshes, its animations move its nodes, and an entity's `Animator` and
`Skeleton3D` pose them. A `.blend` file's armatures and actions come through its glTF, and an FBX
file's skin deformers and animation stacks are read as [FBX models](#fbx-models) says.

```json
"hero": {"components": {
  "Transform3D": {},
  "Model3D": {"mesh": "models/hero.glb"},
  "Animator": {"library": "models/hero.glb", "animation": "Walk-loop"},
  "Skeleton3D": {"bone_rotations": {"Head": [0, 0.4, 0]}}
}}
```

- Nodes are named with `.`, `:`, `@`, `/`, `"` and `%` turned into `_`, a name used
  before gets a number from 2 (`Arm`, `Arm2`), and a node with no name is `Mesh` if it has a mesh,
  else `Node`.
- A mesh with a skin is moved by its joints: each vertex by up to eight joints (`JOINTS_0`,
  `JOINTS_1` and their weights, normalized), each joint by its node's transform times its
  inverse bind matrix, with normals and tangents turned the same way. It is placed by its
  joints, not by the node that holds it, as glTF says, and a vertex with no weight stays where
  it is. A skin whose joints aren't all in the model's scene is left out.
- Each animation is as long as its last key, named as nodes are (`,` and `[`
  also become `_`; one with no name is `Animation`), and looping linearly when its name begins or
  ends with `loop` or `cycle` in any case (`Walk-loop`, `cycle_run`). Position, rotation and
  scale keys play with their interpolation (`STEP` holds each key, `CUBICSPLINE` is sampled 30
  times a second); morph target weights are kept as [blend shape](#blend-shapes) tracks.
- An `Animator` whose `library` is the model plays its animations by name. A [`.anim.json`
  animation](#animations) can come `from` a model's animation and add tracks of its own, such as
  footsteps. An animation from another model moves the nodes of the same names, so one rig's
  animations can play on every model made from it, or every [retargeted](#retargeting) humanoid. The
  pose follows the player's `time` while paused too.
- A model is posed from its rest, then by its animation, then by its `Skeleton3D`, each time it
  is drawn, so undo, snapshots and dry runs always draw what the components say. Between ticks it
  is drawn part of the way from its last pose, as entities are.

| `Skeleton3D` field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bone_positions` | Map of `Vec3` | `{}` | A bone's position in its parent, by name, over its animation |
| `bone_rotations` | Map of `Vec3` | `{}` | A bone's rotation in its parent, in radians as `Transform3D`'s, by name |
| `bone_scales` | Map of `Vec3` | `{}` | A bone's scale, by name |
| `show_rest_only` | `bool` | `false` | Draw the model at rest, whatever plays |

[`skeleton.get`](commands.md#skeletonget) lists a model's bones and where each is posed, and
[`model.inspect`](commands.md#modelinspect) its skins and animations. `scene validate` reports a
`Skeleton3D` bone the model hasn't (with "did you mean") and one on an entity that draws no
model. [examples/skinned-meshes](../../examples/skinned-meshes/) waves a skinned arm, from a
glTF file and from the same arm as an FBX file.

Skinned and blend-shaped meshes move on the GPU where the device can: the GPU device on Vulkan
and Metal, and WebGPU in a browser, keep each surface's rest vertices, weights and blend shapes
on the GPU and move them in a compute pass before the frame draws, sending only the joints and
shape weights each frame. Direct3D 12, the OpenGL devices, the software device and meshes with
`Flesh3D` skin on the CPU instead. Both give the same vertices, so the choice changes no pixels.

#### Blend shapes

A glTF model's morph targets are its meshes' blend shapes: each target is a shape that moves the
mesh's vertices, named by the mesh's `extras.targetNames` (else `morph_0`, `morph_1`, ...) with
the mesh's `weights` as each shape's value at rest. `Model3D`'s `blend_shapes` (default `{}`)
sets shapes by name, over every mesh of the model
that has the shape:

```json
"face": {"components": {
  "Transform3D": {},
  "Model3D": {"mesh": "models/face.glb", "blend_shapes": {"smile": 0.6}},
  "Animator": {"library": "models/face.glb", "animation": "Talk"}
}}
```

- A mesh is moved, before its skin: each vertex by the sum of each shape's offset times its
  value, its normal and tangent by theirs and normalized again. A value near 0 (within 0.0001) is
  skipped, and values can go below 0 or above 1.
- A model animation's morph target weights are a track per shape, each moves the value its weight of
  the way from the value set (`blend_shapes`, else the mesh's) to the track's. A `.anim.json` value
  track on `Model3D/blend_shapes/<name>` animates the field as any other.
- [`model.inspect`](commands.md#modelinspect) lists each mesh's shapes with their values at rest,
  and its `brief` the shapes' names.
- `write_gltf` and `write_glb` (so `model.cleanup` and the library) keep them.

[examples/blend-shapes](../../examples/blend-shapes/) makes a face smile.

#### Retargeting

Humanoids rigged in different tools name and turn their bones differently.
[`model.retarget`](commands.md#modelretarget) makes a rigged model's skeleton a standard
humanoid with a bone map, so animations made for one retargeted humanoid play
on every other:

- The bone map says which of the model's bones is each of the humanoid profile's 56 (`Root`, `Hips`,
  `Spine`, `Chest`, `UpperChest`, `Neck`, `Head`, then each side's shoulder, arm, hand, five
  fingers of three bones, leg, foot and toes, as `LeftUpperArm`, `LeftIndexProximal`,
  `RightLowerLeg`). It is guessed from the words in the
  bones' names and where they are in the hierarchy, so Mixamo's and Blender's names map with no
  help. The skeleton is the model's largest.
- The nodes above the skeleton fold into it: their turn into its roots and their scale into
  every bone's position, so a rig in centimeters under an armature scaled by 0.01 comes out in
  meters.
- Mapped bones take the profile's names; a node that already has one moves aside (`Spine`
  becomes `Spine2`).
- Each mapped bone's rest is turned to lie as the profile's does (y along the bone, z forward),
  bones that aren't mapped and have none mapped under them keep their rest in the world, and every
  skin, animation and node a bone carries turns with it, so the model looks and moves as it did.
  `fix_silhouette` first turns bones that point more than 15 degrees away from the profile's
  T-pose toward it, as for an A-pose.
- Each animation gets a rotation key at its start for each mapped bone it doesn't move, and loses
  the position tracks of mapped bones other than `Root` and `Hips`, whose lengths differ between
  characters.

A glTF file can't keep a skeleton's motion scale, the hips' height. Instead, an animation from
another model whose motion scale differs (both skinned, both with a node named `Hips`) has its
bones' position tracks scaled by the ratio, so a short character's hips move less.
[examples/humanoid-retarget](../../examples/humanoid-retarget/) plays a Mixamo hero's wave on a
Blender knight.

#### IK modifiers

`TwoBoneIK3D`, `FabrikIK3D`, `CcdIK3D` and `JacobianIK3D` are IK modifiers: they turn a
model's bones after its animations and `Skeleton3D`, so a hand reaches a target while the arm
walks. Each goes on the entity that draws the model or on an entity in its `Transform3D`
`children`, and names bones by name and target and pole entities by ID, which may be anywhere in
the world.

```json
"goal": {"components": {"Transform3D": {"position": [1, 1, 0]}}},
"knee": {"components": {"Transform3D": {"position": [2, -1, 0]}}},
"arm": {"components": {
  "Transform3D": {},
  "Model3D": {"mesh": "models/arm.gltf"},
  "TwoBoneIK3D": {"settings": [{"root_bone": "Shoulder", "middle_bone": "Elbow",
                                "end_bone": "Hand", "target": "goal", "pole": "knee"}]}
}}
```

- They run in this order: those on the drawing entity, then those on each of its children in
  list order; on one entity, `TwoBoneIK3D`, `FabrikIK3D`, `CcdIK3D`, `JacobianIK3D`,
  `BoneCopy3D`, `BoneLookAt3D`, then `BoneSimulation3D`. Each setting in
  `settings` is one limb or chain, solved in turn.
- `TwoBoneIK3D` bends two bones so the end reaches the target, with the middle joint on the
  pole's side: straight at the target when it is out of reach. It needs a target and a pole.
  `pole_direction` rolls the middle bone so that axis faces the pole.
- `FabrikIK3D`, `CcdIK3D` and `JacobianIK3D` turn every bone from `root_bone` to `end_bone`. Each
  joint turns at most `angular_delta_limit` a step and they take at most `max_iterations` steps a
  tick, carrying the chain from tick to tick, so it eases toward a moving target; the chain is kept
  beside the components, so saving, snapshots and undo leave it alone. `deterministic` solves from
  the pose each time instead.
- A chain's `joints` limit its bones by name: `rotation_axis` turns one only about an axis, and
  a `"cone"` limitation keeps it within `limitation_angle` (the cone's full width, in radians)
  of the way it points at rest.
- `extend_end_bone` reaches with a point `end_bone_length` meters past the end bone, along
  `end_bone_direction`; on `TwoBoneIK3D`, `use_virtual_end` makes that point the end, so the end
  bone is the middle bone.
- `influence` blends the result into the pose (0 leaves it, 1 replaces it), and `active` turns
  a modifier off.

| `TwoBoneIK3D` field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `settings` | Array of settings | `[]` | One limb each: `root_bone`, `middle_bone`, `end_bone`, `target`, `pole`, and those below |
| `active` | `bool` | `true` | Whether it turns bones |
| `influence` | `float` | `1` | How far its result replaces the pose, from 0 to 1 |
| `mutable_bone_axes` | `bool` | `true` | Follow bones the pose moves rather than their rest |

| Two-bone setting field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `use_virtual_end`, `extend_end_bone` | `bool` | `false` | Reach with a point past the end bone, as above |
| `end_bone_direction` | string | `"from_parent"` | The way the end bone points: `"from_parent"`, `"plus_x"`, `"minus_x"`, `"plus_y"`, `"minus_y"`, `"plus_z"` or `"minus_z"` |
| `end_bone_length` | `float` | `0` | Meters past the end bone |
| `pole_direction`, `pole_direction_vector` | string, `Vec3` | `"none"`, `[0, 0, 0]` | The middle bone's axis that faces the pole: `"none"`, an axis as above, or `"custom"` with the vector |

`FabrikIK3D`, `CcdIK3D` and `JacobianIK3D` have `settings`, `active`, `influence` and
`mutable_bone_axes` as `TwoBoneIK3D`'s, and:

| Chain field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `max_iterations` | `int` | `4` | Most solver steps a tick |
| `min_distance` | `float` | `0.001` | Meters from the target at which it stops |
| `angular_delta_limit` | `float` | `0.0349` | Most radians a joint turns in one step (2°) |
| `deterministic` | `bool` | `false` | Solve from the pose each time rather than carrying the chain |

| Chain setting field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `root_bone`, `end_bone` | string | `""` | The bones the chain runs between |
| `target` | entity ID | none | The entity the end reaches for |
| `extend_end_bone`, `end_bone_direction`, `end_bone_length` | | `false`, `"from_parent"`, `0` | As a two-bone setting's |
| `joints` | Map of joints | `{}` | A bone's limits, by name: `rotation_axis` (`"all"`, `"x"`, `"y"`, `"z"` or `"custom"` with `rotation_axis_vector`), `limitation` (`""` or `"cone"`), `limitation_angle` (default a quarter turn), `limitation_rotation_offset`, and `limitation_right_axis` with `limitation_right_axis_vector` |

`BoneLookAt3D` and `BoneCopy3D` (`engine/scene3d/src/bone_constraints.cpp`): one turns a bone to
look at an entity, the other copies bones' turns onto others, which is how a twist bone takes half
its limb's roll.

```json
"eyes": {"components": {"Transform3D": {},
  "BoneLookAt3D": {"bone": "LeftEye", "target_node": "camera", "forward_axis": "plus_y",
                       "primary_rotation_axis": "z", "use_angle_limitation": true,
                       "primary_limit_angle": 1.2, "secondary_limit_angle": 0.8}}},
"twists": {"components": {"Transform3D": {},
  "BoneCopy3D": {"settings": [{"apply_bone": "LeftLowerArmTwist",
    "reference_bone": "LeftHand", "amount": 0.5, "copy_position": false, "copy_scale": false,
    "axis_x_enabled": false, "axis_z_enabled": false}]}}}
```

- `BoneLookAt3D` turns `bone` so its `forward_axis` points at `target`, first about its
  `primary_rotation_axis`, then (with `use_secondary_rotation`) about the axis square to both,
  from its pose (`relative`) or its rest. The look starts from the bone itself, another bone
  (`origin_from` `"specific_bone"` with `origin_bone`) or an entity (`"external_node"` with
  `origin_entity`), moved by `origin_offset`. With `use_angle_limitation`, each axis turns at
  most half of `primary_limit_angle` and `secondary_limit_angle` either way
  (`symmetry_limitation`), or the `_positive_` and `_negative_` limits each side, easing in from
  each `_damp_threshold`. When the look flips across a limit or starts, it eases over `duration`
  seconds by `transition_type` and `ease_type`. The easing is stepped once a tick, as chains
  are.
- `BoneCopy3D`'s `settings` each copy `reference_bone`'s pose (or with
  `reference_type` `"node"`, `reference_node`'s place) onto `apply_bone`, `amount` of the way:
  its position, rotation and scale (`copy_position`, `copy_rotation`, `copy_scale`), each axis
  on or off (`axis_x_enabled` ...) and turned the other way (`axis_x_inverted` ...). A rotation
  with axes left out keeps only its roll about those it copies. `relative` copies the change
  from the reference's rest onto the bone's rest; `additive` adds it to the bone's pose.
- Both have `influence` and `active`.

`skeleton.get` reports bones after their modifiers, and `scene validate` reports bones the model
hasn't (with "did you mean"), bones that aren't one under the other, names of directions, axes,
transitions and eases, settings with no target or pole, and modifiers that turn no model's
bones. [examples/ik](../../examples/ik/) reaches with an arm, and
[examples/character-rig](../../examples/character-rig/) looks, grips and twists.

A `BoneSimulation3D` is a modifier too, run after the IK modifiers on its entity: it puts
bones where their physics bodies are ([ragdolls](#ragdolls)).

#### Bone attachments

A `BoneSocket3D` is an entity that goes where a bone of a model is posed, so what
hangs under it in its `Transform3D` `children` moves with the bone, such as a sword in a hand or
a hit box on a head. Put it in the `Transform3D` `children` of the entity that draws the model,
or name that entity in `skeleton_entity` to follow a model from anywhere in the world.

```json
"arm": {"components": {
  "Transform3D": {"children": ["grip"]},
  "Model3D": {"mesh": "models/arm.gltf"}
}},
"grip": {"components": {
  "Transform3D": {"children": ["sword"]},
  "BoneSocket3D": {"bone_name": "Hand"}
}},
"sword": {"components": {
  "Transform3D": {"position": [0, 0.4, 0]},
  "Model3D": {},
  "BoxGeometry": {"size": [0.05, 0.8, 0.05]}
}}
```

- Each tick, after the animations and skeleton modifiers (in the `skeleton_modifiers` system,
  before physics), its `Transform3D` becomes what puts it at the drawing entity's transform times
  the bone's, scale included. Bodies and areas under it move with it, so hit boxes follow the
  animation.
- A socket doesn't pose the bone from the attachment: pose a
  bone with `Skeleton3D` or an IK modifier.

| `BoneSocket3D` field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bone_name` | string | `""` | The bone (or other node) of the model it follows |
| `skeleton_entity` | entity ID | none | The entity drawing the model, in place of its `Transform3D` parent |

`scene validate` reports a bone the model hasn't (with "did you mean") and an attachment whose
`Transform3D` parent or `skeleton_entity` draws no model file.
[examples/bone-attachment](../../examples/bone-attachment/) puts a sword in a waving hand.

### ModelInstances3D

`ModelInstances3D` draws one model many times with a `MultiMesh` of 3D transforms: its `mesh` (a
model file, as `Model3D`'s, or a [made mesh](#made-textures-and-meshes)) at each of its
`instances`, each placed in the entity's space by a `position`, `rotation` (radians, YXZ) and
`scale`, as a `Transform3D`'s fields. `visible_instance_count` (default `-1`, all) draws only
the first ones; `layers`, `cast_shadow` and `lod_bias` are `Model3D`'s, and a `Surface3D` on the
entity replaces the model's materials. [`scatter.run`](commands.md#scatterrun) makes them from
[scatter rules](#scatter-rules).

```json
"trees": {"components": {
  "Transform3D": {},
  "ModelInstances3D": {"mesh": "models/tree.model.json", "instances": [
    {"position": [-2, 0, 1], "rotation": [0, 1.2, 0]},
    {"position": [3, 0, -1], "scale": [1.3, 1.3, 1.3]}]}
}}
```

`scene validate` checks the mesh as `Model3D`'s, and a mesh that can't draw is a problem
at `/components/ModelInstances3D/mesh` once, not once an instance.

### CSG shapes

Seven components are solid shapes that add to, cut from or intersect each other
to build level geometry. A shape's children (entities in its `Transform3D` `children` that are
CSG shapes too) change it in their order, each placed by its own transform; a hidden child is
left out. Only the root, a CSG shape whose parent isn't one, draws, collides and bakes into
navigation meshes: everything under it makes one mesh, with a surface per material. Faces keep
the `Surface3D` of the shape they came from, so a hole cut by a box shows that box's material,
and faces from a shape with none get a default material.

```json
"house": {"components": {
  "Transform3D": {"position": [0, 1.2, 0], "children": ["door"]},
  "SolidBox3D": {"size": [3, 2.4, 3], "use_collision": true}
}},
"door": {"components": {
  "Transform3D": {"position": [0, -0.45, 1.4]},
  "SolidBox3D": {"size": [0.8, 1.5, 1], "operation": "subtraction"}
}}
```

| Component | Fields (defaults) |
| --- | --- |
| `SolidGroup3D` | none of its own: it combines its children, as a group |
| `SolidBox3D` | `size` `[1, 1, 1]` |
| `SolidSphere3D` | `radius` `0.5`, `radial_segments` `12`, `rings` `6`, `smooth_faces` `true` |
| `SolidCylinder3D` | `radius` `0.5`, `height` `2`, `sides` `8`, `cone` `false` (a point at the top), `smooth_faces` `true` |
| `SolidTorus3D` | `inner_radius` `0.5`, `outer_radius` `1` (they can't be equal), `sides` `8`, `ring_sides` `6`, `smooth_faces` `true` |
| `SolidExtrusion3D` | `polygon` (`[x, y]` points in the entity's xy plane; default a unit square), `mode` `"depth"` (pushed `depth` `1` along -z), `"spin"` (turned `spin_degrees` `360` around y in `spin_sides` `8` steps) or `"path"` (pushed along a [path](#paths), below), `smooth_faces` `false` |
| `SolidMesh3D` | `mesh` (a `.gltf`, `.glb`, `.obj`, `.fbx` or `.blend` file, its meshes placed as at rest; `""` for the entity's primitive mesh). The mesh must be closed |

Each also has these fields:

- `operation` (`"union"`): how it changes its parent, `"union"`, `"intersection"` or
  `"subtraction"`. A root's operation is unused.
- `use_collision` (`false`), `collision_layer` and `collision_mask` (`1`): a root with
  `use_collision` is a static body with its triangles as a concave shape, for
  [3D physics](#3d-physics). Shapes under a root leave these unused.
- `calculate_tangents` (`true`): a root makes tangents for normal maps.
- `layers` (`1`) and `cast_shadow` (`"on"`): as a [`Model3D`'s](#meshes), for a root.
- `flip_faces` (`false`, not on `SolidGroup3D`): turns the shape inside out.

Shapes are combined with
[Manifold](https://github.com/elalish/manifold) in order. A root keeps its mesh until a shape under it changes; moving the root
alone doesn't remake it. [`solid.get`](commands.md#csgget) returns what a root makes.

In `"path"` mode a `SolidExtrusion3D` pushes its polygon along the `Spline3D` of the entity its
`path` names: a ring of the polygon every `path_interval` (`1`) meters (`path_interval_type`
`"distance"`), or as many rings as the path has points divided by `path_interval` (`"subdivide"`),
each facing the way the curve goes. `path_rotation` turns the rings: `"polygon"` not at all,
`"path"` to face along the curve, `"path_follow"` (the default) with its up vectors and tilt too;
`path_rotation_accurate` (`false`) takes their direction from the curve itself rather than the next
ring. `path_simplify_angle` (`0`) merges rings that turn less than that many degrees, `path_joined`
(`false`) joins the last ring to the first with no ends, and `path_continuous_u` (`true`) and
`path_u_distance` (`1`) lay the texture along it. The path's place in the world counts unless
`path_local` (`false`), so leave the CSG root at the origin, and a path that changes or moves
remakes the mesh.

A shape that can't be made is left out and reported: a `polygon` with fewer than 3 points, no
area or edges that cross, a path mode `path` that names no `Spline3D` or one with fewer than
2 points, a `SolidMesh3D` whose mesh doesn't load or isn't closed, a torus whose
radii are equal, or a root whose result is empty. An entity has at most one CSG shape and no
`Model3D` beside it, since the shape draws itself.
[examples/csg-shapes](../../examples/csg-shapes/) builds a hamlet.

### Grid maps

A `BlockMap3D` holds items of a mesh library placed in a grid of cells, one item per
cell, to build levels from blocks. Cells are in the entity's `Transform3D` space. Like a
[tile map layer](#tile-map-layers), it writes its cells as text: a `legend` of short keys, and
`floors`, each the rows of keys at one height `y`. A row is a string of keys for the cells from
the floor's `origin` (`[x, z]`) toward +x, and each row after the first is one cell further
toward +z.

```json
"level": {"components": {
  "Transform3D": {},
  "BlockMap3D": {
    "blocks": "blocks.blocks.json",
    "bake_navigation": true,
    "legend": {"f": "floor", "p": "platform", "r": "ramp:10", "w": "wall"},
    "floors": [{"y": 0, "origin": [0, 0], "rows": ["ffffpp", "ffffrp", "ffwfff", "ffwfff"]}]
  }
}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `blocks` | `""` | A [`.blocks.json`](#mesh-libraries) file, below |
| `cell_size` | `[2, 2, 2]` | Meters along x, y and z |
| `cell_octant_size` | `8` | Cells along each side of the blocks drawn, collided and remade together |
| `cell_center_x`, `cell_center_y`, `cell_center_z` | `true` | Moves items half a cell along that axis, to the cell's center; without it the item sits on the cell's corner |
| `cell_scale` | `1` | Scales each cell's item |
| `collision_layer`, `collision_mask` | `1` | As a [static body's](#3d-physics) |
| `friction`, `bounce` | `1`, `0` | Its physics material |
| `bake_navigation` | `false` | Each cell whose item has a navigation mesh is a [navigation region](#regions) |
| `legend` | `{}` | key to item: the item's name, then `:` and an orientation, `1` to `23`, when it is turned |
| `floors` | `[]` | `y` `0`, `origin` `[0, 0]` and `rows` |

- **Keys and rows** are as a tile map layer's: one to three characters, all the same length, `.`
  an empty cell. Cells are from -32768 to 32767 on each axis. Commands write the map in
  canonical form: a floor for each `y` in use, lowest first, its origin the corner of its cells
  nearest -x and -z, rows ending at their last item, keys kept for what they stood for and new
  keys going to the most used items first, each the first letter of the item's name where that
  is free.
- **Orientation** is an orthogonal index: one of the 24 ways a cell's item can face. `0` is
  unturned; `16`, `10` and `22` turn it 90, 180 and 270 degrees about y.
- **Where a cell is.** A cell's item is turned by its orientation, scaled by `cell_scale` and
  placed at `cell × cell_size`, moved half a cell along each centered axis. A point is in the
  cell `floor(point / cell_size)`.
- **Drawing.** Cells are grouped into octants of `cell_octant_size` cells a side,
  and each octant's items draw as one mesh per material and `mesh_cast_shadow`. A
  change to some cells remakes only their octants.
- **Collision.** With any item shapes, the BlockMap3D is one static body of every cell's shapes, on
  its `collision_layer` and `collision_mask`. [`physics.raycast`](commands.md#physicsraycast)
  returns the `cell` it hit and its `item`.
- **Navigation.** With `bake_navigation`, each cell whose item has a `navigation_mesh` is a
  region on the item's `navigation_layers`, and neighboring cells join where their edges meet.
  [Baking](#baking) a navigation mesh takes the BlockMap3D's meshes, or its shapes.
- **Commands.** [`blockmap.set`](commands.md#gridmapset) places or erases an item in cells or a
  box of them, and [`blockmap.get`](commands.md#gridmapget) reads the map, cells or the cells
  points are in.
- **Checks.** `scene validate` and exports report rows that don't decode, legend items the
  library doesn't have (with the closest name), cells but no library, a library that doesn't
  load, item meshes that can't be made, a `cell_size` under 0.001 meters and a BlockMap3D on a
  physics body's entity, each at its JSON Pointer.

#### Mesh libraries

A `.blocks.json` file is a mesh library: items by name (1 to 64 characters, no `:`),
each what a cell holding it draws, collides as and walks on, in the cell's space.
`slash-cli schema blocks` prints its JSON Schema, and `scene validate` and `scene format` take
it.

```json
{
  "format": 1,
  "items": {
    "wall": {
      "primitive": {"BoxGeometry": {"size": [2, 2, 2]}},
      "material": {"albedo_color": [0.4, 0.42, 0.5, 1]},
      "shapes": [{"shape": "box", "size": [2, 2, 2]}]
    },
    "floor": {
      "primitive": {"BoxGeometry": {"size": [2, 0.2, 2]}},
      "mesh_transform": {"position": [0, -0.9, 0]},
      "navigation_mesh": "nav/square.navmesh.json",
      "navigation_mesh_transform": {"position": [0, -0.8, 0]}
    }
  }
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `mesh` | `""` | A `.gltf`, `.glb`, `.obj`, `.fbx` or `.blend` file's meshes, as they are at rest |
| `primitive` | none | Or one [primitive mesh](#meshes) by its component's name, such as `{"BoxGeometry": {}}` |
| `material` | none | `Surface3D` fields: takes the place of the model's materials, or colors the primitive; a default material without one |
| `mesh_transform` | none | `position`, `rotation` and `scale` placing the mesh in the cell |
| `mesh_cast_shadow` | `"on"` | As a `Model3D`'s `cast_shadow` |
| `shapes` | `[]` | `Collider3D` fields, each placed by its `position` and `rotation`; not `world_boundary` |
| `navigation_mesh` | `""` | A [`.navmesh.json`](#navigation-meshes-and-polygons) file |
| `navigation_mesh_transform` | none | Places the navigation mesh in the cell |
| `navigation_layers` | `1` | The navigation layers its regions are in |

[examples/gridmap](../../examples/gridmap/) lays out a room with a ramp up to a platform.

### Heightmap terrains

A `Terrain3D` is a heightmap terrain: `resolution` by `resolution` heights a cell apart, from the
entity's origin toward +x and +z in its `Transform3D` space, stretched by `map_scale`. Its
heights, ground texture weights and colors are image files that the
[terrain commands](commands.md#terraingenerate) write, so no one edits them by hand.

```json
"land": {"components": {
  "Transform3D": {},
  "Terrain3D": {
    "heightmap": "terrain/land.height.png",
    "splatmap": "terrain/land.splat.png",
    "colormap": "terrain/land.color.png",
    "resolution": 513,
    "height_range": [0, 100],
    "map_scale": [2, 1, 2],
    "textures": [{"albedo_bump": "ground/grass.png", "uv_scale": 20},
                 {"albedo_bump": "ground/rock.png", "normal_roughness": "ground/rock_normal.png"}]
  }
}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `heightmap` | `""` | A 16-bit gray PNG whose name ends in `.height.png` |
| `resolution` | `513` | Heights along each side, which every map's size matches: a power of two plus one, `65` to `4097` |
| `height_range` | `[0, 100]` | The heights in meters the heightmap's `0` and `65535` stand for |
| `splatmap` | `""` | A PNG whose red, green, blue and alpha weigh the four textures |
| `colormap` | `""` | A PNG that tints the textures; alpha under 0.5 is a hole |
| `textures` | `[]` | Up to 4 ground textures, below |
| `depth_blending` | `true` | Where textures meet, the one whose bump stands higher shows |
| `specular` | `0.5` | How bright highlights are, `0` to `1` |
| `map_scale` | `[1, 1, 1]` | Meters a cell covers along x and z, and what heights are multiplied by |
| `centered` | `false` | Its middle, not its corner, is at the entity |
| `chunk_size` | `32` | Cells along each side of a chunk drawn at one level of detail: `16`, `32` or `64` |
| `lod_scale` | `2` | How far each level of detail reaches, in chunks of its size, `2` to `5` |
| `collision_enabled` | `true` | Collides as a static height field |
| `collision_layer`, `collision_mask` | `1` | As a [static body's](#3d-physics) |
| `friction`, `bounce` | `1`, `0` | Its physics material |
| `render_layers` | `1` | As a `Model3D`'s `layers` |
| `cast_shadow` | `"on"` | As a `Model3D`'s |

Each texture is Terrain3D's Classic4 ground layer:

| Field | Default | Meaning |
| --- | --- | --- |
| `albedo_bump` | `""` | An sRGB image sampled as hardware sRGB, its alpha the bump depth blending compares; `""` is white |
| `normal_roughness` | `""` | An OpenGL-style normal map with roughness in alpha; `""` is flat and rough |
| `uv_scale` | `20` | Cells one repeat of the textures covers |
| `colormap_opacity` | `1` | How much the color map tints it |

- **Maps that don't exist yet.** A heightmap file that doesn't exist reads as flat ground at
  `height_range`'s low end, a splat map as the first texture everywhere and a color map as
  white with no holes, so a new terrain needs only paths. Each map is `resolution` pixels
  square, its top row at -z.
- **Heights.** A heightmap value `v` is `low + (high - low) * v / 65535` meters, times
  `map_scale.y`. The commands widen `height_range` to whole meters that hold the heights they
  write.
- **Drawing.** As Terrain3D's quad tree (`util/quad_tree_lod.gd`), a quad splits into four finer
  ones while the camera is nearer its middle than `chunk_size` cells times 2 to the level of
  detail times `lod_scale`, so detail falls off with distance. A chunk beside a coarser one
  skips every other vertex on that side, as Terrain3D's mesher does, so no cracks show. The
  textures are mixed by the splat map (sharpened by their bumps with `depth_blending`), tinted
  by the color map and lit through the terrain's normals, as Terrain3D's Classic4 shader.
- **Collision.** With `collision_enabled`, the terrain is a static height field on its
  `collision_layer` and `collision_mask`, as Terrain3D's `HeightMapShape3D` collider, with holes
  where the color map has them. [`physics.raycast`](commands.md#physicsraycast) hits it.
- **Navigation.** [Baking](#baking) a navigation mesh takes the terrain's triangles at full
  detail, leaving out those touching a hole.
- **Commands.** [`terrain.generate`](commands.md#terraingenerate) makes heights from noise
  (Terrain3D's, or a [FastNoiseLite](#noise) of one's own),
  [`terrain.import`](commands.md#terrainimport) brings in heightmaps, splat maps and color maps
  from World Machine, Gaea, World Creator and other tools (16-bit PNG, RAW or EXR),
  [`terrain.brush`](commands.md#terrainbrush) raises, lowers, smooths, flattens, levels, paints
  textures and colors and cuts holes, and [`terrain.get`](commands.md#terrainget) reads heights,
  normals, texture weights and colors at points. Each writes the map files it changes, and
  `undo` puts them back.
- **Exports.** A `.height.png` file ships as it is, as do the splat and color maps a scene or
  prefab's `Terrain3D` names, whatever `rendering.textures` says: terrains read their pixels.
- **Checks.** `scene validate` and exports report a `resolution` that isn't a power of two plus
  one, a `chunk_size` that isn't 16, 32 or 64, more than four textures, an `Terrain3D` on a
  physics body's entity, and maps that don't load, aren't `resolution` pixels square or hold
  only compressed texels, each at its JSON Pointer.

[examples/terrain](../../examples/terrain/) makes an island, paints its slopes and cuts a hole.

#### Runtime virtual textures

A `VirtualTexture3D` caches the ground of an area drawn from above in tiles, so terrains draw
one texture lookup a pixel in place of blending four layers, and roads and paths painted with
decals cost nothing more once baked:

| Field | Default | Meaning |
| --- | --- | --- |
| `size` | `[256, 256]` | Meters along x and z, centered on the entity's global origin; never turned |
| `resolution` | `4096` | Texels across its finest level: a power of two from 256 to 65536 |
| `tile_size` | `128` | Texels across a tile: 64, 128 or 256 |
| `max_tiles` | `256` | Tiles kept baked; the least recently drawn go first |
| `tiles_per_frame` | `16` | The most tiles baked in a frame; `0` bakes all a frame needs |
| `layers` | `1` | Terrains whose `render_layers` share a bit draw from it |

Its tiles form a quad tree: one tile over the whole area, then four times as many at each
level, down to `resolution / tile_size` across. Each terrain chunk inside the area draws from the
finest tile at least as big as it is, so near chunks get fine tiles and far ones coarse. A tile is
baked on the CPU the first time a chunk needs it: the terrain's layers blended as they draw
(splat map, depth blending, color map tint), then every `Decal` under the
`VirtualTexture3D`'s entity drawn over them from above, its albedo mixed in by its alpha and
`albedo_mix`, its ORM texture's roughness and its normal map with it. Those decals draw only
into the tiles. Until a tile is baked, its chunk draws from the finest baked tile above it: the
whole area's tile is always baked first, and up to `tiles_per_frame` finer ones each frame, so
the ground sharpens over a few frames. The terrain's normal map, holes and lighting stay as they
were.

Tiles are baked again when what they were baked from changes: the terrain's maps or settings,
its layers' images, or a decal under the `VirtualTexture3D`. A terrain turned about y, and chunks
outside the area, blend their layers as before, as every terrain does on the OpenGL devices: their
GLSL ES (`SLASH_GLSL`) leaves the tiles out of `mesh.hlsl`, since Apple's software OpenGL renderer
stalls on the mesh shader with them in it. Decals baked into the tiles don't show there.

```json
"ground_cache": {"components": {
  "Transform3D": {"position": [64, 0, 64], "children": ["road"]},
  "VirtualTexture3D": {"size": [128, 128], "resolution": 2048}
}},
"road": {"components": {
  "Transform3D": {"rotation": [0, 0.4, 0]},
  "Decal": {"size": [6, 4, 120], "texture_albedo": "textures/road.png"}
}}
```

[`frame.capture`](commands.md#framecapture)'s `drawn` counts the tiles terrains drew from as
`virtual_tiles`. [examples/virtual-textures](../../examples/virtual-textures/) paints a road on a
meadow.

### Surface3D

`Surface3D` is the surface material of a mesh. Colors are sRGB; textures are
project paths of PNG, JPEG, BMP or KTX2 files, and `""` leaves one out. Textures repeat in 3D,
unless `repeat` is off.

| Field | Default | Meaning |
| --- | --- | --- |
| `albedo_color`, `albedo_texture` | `[1, 1, 1, 1]`, `""` | The surface's color, times the texture |
| `vertex_color_use_as_albedo` | `false` | Multiply by the mesh's vertex colors |
| `metallic`, `metallic_texture`, `metallic_texture_channel` | `0`, `""`, `"red"` | How metallic, times a channel of the texture (`"red"`, `"green"`, `"blue"`, `"alpha"` or `"gray"`) |
| `metallic_specular` | `0.5` | Specular strength of the non-metallic part |
| `roughness`, `roughness_texture`, `roughness_texture_channel` | `1`, `""`, `"red"` | How rough, as `metallic` |
| `emission_enabled`, `emission`, `emission_energy_multiplier`, `emission_texture` | `false`, `[0, 0, 0, 1]`, `1`, `""` | Light the surface gives off, unlit: the color (plus the texture) made linear, times the multiplier |
| `emission_intensity` | `1000` | With [physical light units](#physical-light-units), the emission's brightness in nits |
| `normal_enabled`, `normal_scale`, `normal_texture` | `false`, `1`, `""` | A tangent-space normal map |
| `shading` | `"per_pixel"` | `"unshaded"` draws the albedo with no lighting |
| `transparency`, `alpha_scissor_threshold` | `"disabled"`, `0.5` | `"alpha"` blends; `"alpha_scissor"` drops pixels under the threshold; `"alpha_hash"` drops them by a dither fixed to the mesh, so hair cards and eyelashes fade out without sorting (see below) |
| `alpha_hash_scale` | `1` | The grain of `"alpha_hash"`'s dither: above 1 finer, below 1 coarser |
| `blend_mode` | `"mix"` | How alpha meshes blend: `"mix"`, `"add"`, `"sub"`, `"mul"` or `"premul_alpha"` |
| `cull_mode` | `"back"` | Faces not drawn: `"back"`, `"front"` or `"disabled"` (both sides drawn) |
| `uv_scale`, `uv_offset` | `[1, 1, 1]`, `[0, 0, 0]` | Texture coordinates are scaled, then moved (x and y are used) |
| `disable_fog` | `false` | The environment's fog leaves it alone |
| `rim_enabled`, `rim`, `rim_tint` | `false`, `1`, `0.5` | Each light also lights the edges facing away from the camera, as skin and cloth catch light, from white toward the albedo by `rim_tint`; sharper as roughness falls |
| `clearcoat_enabled`, `clearcoat`, `clearcoat_roughness` | `false`, `1`, `0.5` | A glossy coat over the surface (car paint, lacquer, an eye's wet layer), lit about the mesh's own normal rather than the normal map's, with its own highlight and its own reflection of the sky |
| `anisotropy_enabled`, `anisotropy` | `false`, `0` | Highlights stretched along the mesh's tangents (above 0) or across them (below 0, down to -1), as hair cards and brushed metal; reflections bend the same way |

`"alpha_hash"` is hashed alpha testing (Wyman and McGuire): each pixel is
drawn whole or not at all, where the alpha reaches a threshold made from noise on cells of the
mesh about a pixel wide, at the two scales nearest the pixel's size, so a surface of alpha 0.3
keeps about 30% of its pixels, the dither stays put as the mesh moves, and it draws as an opaque
mesh: in depth order, in the prepass and with shadows that are dithered the same way. TAA or
FSR smooth the dither into a fade. The noise is a hash of whole numbers (PCG3D),
so every device keeps the same pixels; ray-traced and path-traced effects take the
surface's alpha as the share of rays it stops, as they take a blended one's.
| `subsurface_enabled`, `subsurface_strength`, `subsurface_skin_mode` | `false`, `0`, `false` | `clustered`: light [scattered under the surface](#subsurface-scattering), as skin, wax and marble; `subsurface_skin_mode` spreads red further than green and blue, as skin does |
| `subsurface_transmittance_enabled`, `subsurface_transmittance_color`, `subsurface_transmittance_depth`, `subsurface_transmittance_boost` | `false`, `[1, 1, 1, 1]`, `0.1`, `0` | With subsurface scattering, light coming through thin parts (ears, leaves, fingers) from lights behind them that cast shadows: the color it takes (skin's own with skin mode), how deep it reaches in meters, and how far round the lit side it shows |
| `look` | `"standard"` | Surface shading model: `"standard"`, `"skin"`, `"eye"` or `"enamel"` (not valid on `Terrain3D` entities) |
| `skin_roughness_2`, `skin_lobe_mix` | `0.25`, `0.85` | With `look: "skin"`, the broad specular lobe's roughness (paired with `roughness` as the tight lobe) and its share of the specular mixture, at dielectric f0 0.028 |
| `scatter_distance_mm`, `scatter_texture` | `3.6`, `""` | With `look: "skin"` or `"enamel"` and `subsurface_enabled`, red's Burley mean free path in millimetres (green and blue scale by `0.389` and `0.194`), modulated by the red channel of `scatter_texture` for skin |
| `cavity_texture`, `cavity_strength` | `""`, `0.6` | With `look: "skin"`, pore-cavity specular occlusion multiplying both direct specular lobes and ambient reflections by `1 - cavity_strength * (1 - cavity)` |
| `detail_normal_texture`, `detail_normal_scale`, `detail_uv_scale`, `detail_fade_m` | `""`, `0.4`, `40`, `0.5` | With `look: "skin"`, a tiled tangent-space pore normal map sampled at `uv * detail_uv_scale`, blended by reoriented normal mapping and faded linearly to 0 between `detail_fade_m` and `2 * detail_fade_m` by view distance |
| `eye_ior`, `eye_iris_radius_mm`, `eye_iris_depth_mm`, `eye_pupil`, `eye_limbus_mm`, `eye_radius_mm` | `1.376`, `6`, `2.5`, `0.35`, `0.5`, `12` | With `look: "eye"`, cornea refractive index (`1.0` marks an inner iris surface), iris radius and chamber depth behind the cornea apex in millimetres, pupil share of the iris radius, limbus blend width in millimetres, and eyeball radius in millimetres |
| `billboard`, `billboard_keep_scale` | `"disabled"`, `false` | Face the camera: `"enabled"`, `"fixed_y"` (turned about y only) or `"particles"` (turned by each [3D particle](#3d-particles)'s angle); `billboard_keep_scale` keeps the mesh's scale, which billboards otherwise drop |
| `particles_anim_h_frames`, `particles_anim_v_frames`, `particles_anim_loop` | `1`, `1`, `false` | With `"particles"`, the albedo texture's columns and rows of frames each particle steps through, and whether they start again after the last |
| `filter` | `"linear_with_mipmaps"` | `"nearest"` and `"nearest_with_mipmaps"` keep texels sharp; `*_with_mipmaps` builds or uploads full mip chains and enables trilinear and anisotropic filtering up to `rendering.max_anisotropy`. Albedo and emission textures sample as hardware sRGB; normal, metallic and roughness maps stay linear |
| `repeat` | `true` | Textures tile past their edges; `false` stretches the edge texels, as a glTF sampler that clamps |

Rim, clearcoat and anisotropy work on every renderer and device. Their
textures (`rim_texture`, `clearcoat_texture`, `anisotropy_flowmap`) aren't read yet: the
highlight runs along a default flow map.

### Subsurface scattering

Subsurface scattering is a screen-space blur in the clustered renderer, after Jorge
Jimenez's separable kernels. After the opaque meshes, the meshes whose material has
`subsurface_enabled` and a strength above 0 draw again where they are seen, keeping only their
emitted, diffuse and ambient light; that light is blurred across the screen and then down it by
the kernel of the project's quality
([project-format.md](project-format.md#subsurface-scattering)), each pixel by its strength (the
blur is `scale` of the screen wide at full strength, narrowing with distance by `depth_scale`)
and stopping where no such mesh shows, and the change is added to the frame before transparent
meshes draw. Specular light is left sharp. Skin mode blurs each channel
by skin's own weights.

The transmittance lights a mesh's side away from a light by how much of the mesh the light
passes through, which is measured in the light's shadow map: a light that casts no shadow lights
nothing through it. Each light's `shadow_transmittance_bias` moves where it is measured.
The compatibility renderer draws neither, nor do probe captures, path-traced frames or
[spatial shaders](#spatial-shaders); the subsurface and transmittance textures
aren't read yet.

Opaque and alpha scissor meshes draw by depth (in 16 slices out to the camera's far plane), then
by mesh, then nearest first, then alpha meshes farthest first. Copies of one
mesh with one material next to each other in that order draw as instances of one draw, each
culled on its own where the device culls. A texture that can't load is left out, with a warning and a problem in
`frame.summary`.

### Camera3D

| Field | Default | Meaning |
| --- | --- | --- |
| `projection` | `"perspective"` | Or `"orthogonal"` |
| `keep_aspect` | `"height"` | The axis `fov` or `size` spans: `"height"` or `"width"` |
| `fov` | `75` | Degrees across that axis, for a perspective camera |
| `size` | `1` | Meters across that axis, for an orthogonal camera |
| `near`, `far` | `0.05`, `4000` | The nearest and farthest it sees, in meters |
| `h_offset`, `v_offset` | `0`, `0` | Moves the view along the camera's x and y, in meters |
| `current` | `false` | The world is seen through this camera |
| `layer_filter` | `1048575` | The render layers it sees (layers 1 to 20) |
| `doppler_tracking` | `"disabled"` | `idle_step` or `physics_step`: measure how fast it moves, for [3D sound](#3d-sound) heard through it |
| `compositor` | `""` | A [`.pipeline.json` file](#compositor-shaders-and-pipeline-files) used in place of the `Environment3D`'s while this camera is current |

The camera's scale is ignored. Depth is reversed, so far scenes keep their precision.

### Lights

`SunLight3D` shines down its entity's -z everywhere, as the sun; `PointLight3D` shines
from its entity in every direction; `SpotLight3D` shines from its entity in a cone down its -z.
Up to 8 directional lights and 512 omni and spot lights shine at once, the directional ones
first and each kind in tree order, and hidden ones don't. The project's
[rendering method](project-format.md#rendering-methods) picks how: `clustered`, the default,
lights each pixel with only the omni and spot lights whose range reaches it, and
`compatibility`, as the OpenGL drivers always do, with the first 64. Their fields:

| Field | Default | Lights | Meaning |
| --- | --- | --- | --- |
| `light_color` | `[1, 1, 1, 1]` | all | sRGB |
| `light_energy` | `1` | all | Brightness |
| `light_temperature` | `6500` | all | With [physical light units](#physical-light-units), the color's black body temperature in kelvin, 1000 to 20000, which tints `light_color` |
| `light_intensity_lux` | `100000` | directional | With physical light units, its brightness in lux (100000 is the noon sun) |
| `light_intensity_lumens` | `1000` | omni, spot | With physical light units, its brightness in lumens (about a 75 W bulb's) |
| `light_projector` | `""` | omni, spot | `clustered`: project path of a texture the light casts: through a spot light's cone, or an omni light's [dual paraboloid](#light-projectors-and-ies-profiles); its color times its alpha tints the light |
| `light_projector_scroll` | `[0, 0]` | omni, spot | Moves the projector's texture coordinates by this much a second, wrapping, so it scrolls (clouds, water caustics). SlashEngine's own |
| `light_ies` | `""` | omni, spot | `clustered`: project path of an IES LM-63 profile (`.ies`) whose pattern the light shines in, baked into its projector. SlashEngine's own, after Unreal's IES textures |
| `light_specular` | `0.5` | all | How strong its highlights are |
| `light_negative` | `false` | all | Takes light away instead |
| `lit_layers` | `4294967295` | all | The render layers it lights (layers 1 to 20) |
| `omni_range`, `omni_attenuation` | `5`, `1` | omni | How far it reaches, in meters, and how it falls off |
| `spot_range`, `spot_attenuation` | `5`, `1` | spot | The same for a spot light |
| `spot_angle`, `spot_angle_attenuation` | `45`, `1` | spot | Degrees from its axis to the cone's edge, and how it fades to it |
| `shadow_enabled` | `false` | all | Casts shadows |
| `shadow_bias` | `0.1` (spot `0.03`) | all | Pushes shadow map depths away from the light, against shadow acne |
| `shadow_normal_bias` | `1` (directional `2`) | all | Moves lit points along their normals, in shadow map texels, against acne |
| `shadow_reverse_cull_face` | `false` | all | Shadow maps draw the faces meshes cull, and cull the rest |
| `shadow_opacity` | `1` | all | How dark its shadows are: `0` casts none, `1` a full one |
| `shadow_caster_mask` | `4294967295` | all | The render layers whose meshes cast its shadows |
| `directional_shadow_mode` | `"parallel_4_splits"` | directional | `"orthogonal"` covers the view with one shadow map; `"parallel_2_splits"` and `"parallel_4_splits"` with cascades, sharper near the camera; `"virtual"`, as Unreal's virtual shadow maps, with four squares round the camera (the last `directional_shadow_max_distance` each way, each before it half as wide) cut into 16 by 16 pages, of which only those the view reaches are drawn (one light a frame; others take four cascades) |
| `directional_shadow_split_1`, `_2`, `_3` | `0.1`, `0.2`, `0.5` | directional | Where the cascades end, as fractions of the shadows' reach |
| `directional_shadow_blend_splits` | `false` | directional | Blends each cascade into the next, so their seams don't show |
| `directional_shadow_fade_start` | `0.8` | directional | Where shadows start fading out, as a fraction of their reach |
| `directional_shadow_max_distance` | `100` | directional | How far from the camera shadows reach, in meters (the camera's `far` if nearer) |
| `directional_shadow_pancake_size` | `20` | directional | How far behind each cascade casters still cast, in meters |
| `light_angular_distance` | `0` | directional | Degrees across its sun's radius in the [sky](#skies), 0 to 90; [ray-traced shadows](#ray-traced-shadows) spread their rays over a disk this many degrees across, so they soften with distance from what casts them |
| `sky_mode` | `"light_and_sky"` | directional | `"light_only"` lights meshes and shows no sun in the sky; `"sky_only"` shows a sun and lights nothing |
| `light_bake_mode` | `"dynamic"` | all | How a [BakedLighting3D](#baked-lightmaps) bakes it: `"disabled"` leaves it out, `"dynamic"` bakes only its bounces and it lights live, `"static"` bakes it whole and it doesn't light lightmapped meshes live. [`VoxelLighting3D`s](#voxelgi) leave out omni and spot lights that are `"disabled"` |
| `light_indirect_energy` | `1` | all | Times its light in baked bounces |
| `light_size` | `0` | omni, spot | Its radius when baked and in [ray-traced shadows](#ray-traced-shadows), for soft shadows (a directional light's is `light_angular_distance`) |
| `shadow_blur` | `1` | all | How much its baked shadows soften |
| `light_volumetric_fog_energy` | `1` | all | `clustered`: how much it lights [volumetric fog](#volumetric-fog), times `light_energy` |
| `shadow_transmittance_bias` | `0.05` | all | Moves where its shadow map measures how deep a pixel is in its mesh for the [transmittance](#subsurface-scattering), -16 to 16 |

Shadows are the compatibility renderer's shadow maps, drawn on every device and by
`frame.capture`. A directional light's cascades share the directional atlas with the other
directional lights that cast (up to 4); omni and spot lights (up to 16) share the positional
atlas, an omni light's cube taking six tiles and a spot light's one. Edges are filtered by the
project's `rendering.shadows` ([project-format.md](project-format.md#shadows)).

### Physical light units

With project.json's `rendering.physical_light_units`
([project-format.md](project-format.md#shadows)), lights, skies and emission shine in real units:
each light's color is tinted by its `light_temperature` (Krystek's fit of the Planckian locus,
multiplied in linear light), and its `light_energy` is multiplied by `light_intensity_lux` / π
(directional), `light_intensity_lumens` / 4π² (omni) or `light_intensity_lumens` / π² (spot); a
directional light's sun in the sky is tinted and shines by its lux. The background and sky shine by
the `Environment3D`'s `background_intensity` in nits, and emission by each material's
`emission_intensity`. A [`CameraLens`](#cameraattributespractical)'s exposure is then normalized by
its `exposure_sensitivity` (ISO 100 is 100 / 3072007), so a scene in real units needs one. Lightmap
and VoxelLighting3D bakes take the same units. Without the setting, these fields change nothing.
[`light.tune`](commands.md#lighttune) scales lights to a brightness and
[examples/light-tools](../../examples/light-tools/) lights a street at dusk.

### Light projectors and IES profiles

An omni or spot light's `light_projector` casts a texture in the clustered renderer: the
texture goes into the [decal](#decals) atlas, and each pixel the light reaches is tinted by the
texture's color times its alpha where the light's ray meets it. A spot light maps it over its
cone (twice `spot_angle` across, the texture's top toward the light's +y); an omni light maps it
as a dual paraboloid, the texture's top half round the light's -z and its bottom half round +z,
each half's top row toward the light's -y. `light_projector_scroll` moves the texture's
coordinates each second, wrapping, as a light function. `compatibility` casts no projectors.

`light_ies` names an IES LM-63 profile (1986 to 2002 files with `TILT=NONE` or `INCLUDE`, type
C photometry, the kind lamp makers publish), baked into the projector the way the light maps it:
its brightest direction white, the rest by their share, the profile's axis (vertical angle 0)
down a spot light's -z or an omni light's -y. With a `light_projector` too, the two multiply.
The profile changes the light's pattern, not its brightness, which `light_energy` (or its lumens)
still sets. A 2D light's own `texture` is its pattern, and its `texture_scroll` scrolls it.
[examples/light-tools](../../examples/light-tools/) shines a street lamp's profile and a stained
glass window.

### Ray-traced shadows

With the project's `rendering.ray_tracing.shadows` on
([project-format.md](project-format.md#ray-tracing)), a frame in `clustered` traces its lights'
shadows instead of taking them from shadow maps. After the depth and normal
prepass, each pixel sends `shadow_samples` rays toward each of the first 8 lights the frame draws
with `shadow_enabled` and a `shadow_opacity` above 0, to points spread over the light's disk:
`light_angular_distance` degrees across for a directional light, `light_size` meters in radius for
an omni or spot light. The share of rays that reach it, through `shadow_opacity`, is the light's
shadow there. Rays hit every mesh the frame draws whose `cast_shadow` isn't `"off"` and whose
layers are in the light's `shadow_caster_mask`, alpha-tested ones by their textures, so shadows
reach as far as the camera sees, past `directional_shadow_max_distance`. Lights past the first 8
keep their shadow maps, and so do transparent meshes, which the prepass doesn't draw.

Rays are traced on the CPU by the software device, so `frame.capture` returns them, the same on
every machine and any number of threads, and with ray queries on Vulkan GPUs that have
`VK_KHR_ray_query` (and Mesa's software Vulkan), on Macs whose Metal GPU supports ray tracing
(`MTLDevice.supportsRaytracing`, as every Apple silicon Mac's does, on macOS 13 or later) and on
Direct3D 12 GPUs with DXR 1.1's inline ray queries (ray tracing tier 1.1 and shader model 6.5),
which match it to a few pixels along shadows' edges; there alpha-tested meshes cast whole shadows
for now. Other GPUs (`RenderDevice::ray_tracing` is false: OpenGL, the web and GPUs without ray
tracing) draw with shadow maps.
[examples/ray-traced-shadows-3d](../../examples/ray-traced-shadows-3d) traces an avenue.

### Ray-traced global illumination

With the project's `rendering.ray_tracing.global_illumination` on
([project-format.md](project-format.md#ray-tracing)), a frame in `clustered` traces each opaque
pixel's ambient light, so light bounces off what is near it. After the depth and normal prepass,
each pixel sends `global_illumination_samples` rays over the half of the sphere its normal faces,
cosine weighted, through every mesh the frame draws. What a ray meets is lit as [ray-traced
reflections](#screen-space-reflections) light it: what it gives off, the lights through ray-traced
shadows, and the environment's light; a ray that meets nothing brings the environment's light (the
sky's radiance or the ambient light) from its way. Their average is smoothed over the pixels within
two of it, each counted by how alike its normal is and how near it is to the pixel's plane, so edges
stay sharp. The result is the pixel's ambient light in place of the `Environment3D`'s, the sky's,
`VoxelLighting3D`s' and reflection probes' (lightmapped meshes keep their lightmaps), still darkened
by ambient occlusion. Out in the open it is the environment's light, as before; in corners and
beside walls it is darker and takes their colors. Transparent meshes, which the prepass doesn't
draw, keep the ambient light. The software device traces it, so `frame.capture` returns it, and so
does the GPU device on Vulkan, Metal or Direct3D 12 where the GPU traces rays, which matches it;
other GPUs light pixels as before. [examples/ray-traced-gi-3d](../../examples/ray-traced-gi-3d)
bounces a red wall's light.

### Environment3D

The first `Environment3D` made sets the background a 3D frame clears to or the sky behind its
meshes, the fog, the ambient light every lit surface gets and what happens to colors after.
Without one, the background is the project's `rendering.clear_color`, there is no ambient light
and colors stay as they are.

| Field | Default | Meaning |
| --- | --- | --- |
| `background_mode` | `"clear_color"` | `"clear_color"` (the project's), `"color"` or `"sky"` (the entity's [sky material](#skies)) |
| `background_color` | `[0, 0, 0, 1]` | The background for `"color"` |
| `background_energy_multiplier` | `1` | Brightens the background or sky |
| `background_intensity` | `30000` | With [physical light units](#physical-light-units), the background's and sky's brightness in nits |
| `sky_custom_fov` | `0` | Degrees across the target's height the sky is seen with; `0` for the camera's |
| `sky_rotation` | `[0, 0, 0]` | Turns the sky, in radians about x, y and z, as `Transform3D`'s rotation |
| `sky_radiance_size` | `256` | Texels across each face of the cube the [sky's light](#sky-light) is drawn into: 32, 64, 128, 256, 512, 1024 or 2048 |
| `ambient_light_source` | `"background"` | `"background"` (a color background's color and energy, or a sky's light), `"color"`, `"sky"` (the sky's light) or `"disabled"` |
| `ambient_light_color`, `ambient_light_energy` | `[0, 0, 0, 1]`, `1` | The ambient light for `"color"`, and what the sky's light mixes with |
| `ambient_light_sky_contribution` | `1` | How much of the ambient light is the sky's, over `ambient_light_color`, from 0 to 1 |
| `reflected_light_source` | `"background"` | What lit surfaces reflect: `"background"` (the sky, if it is the background), `"sky"` or `"disabled"` |
| `tonemap_mode` | `"linear"` | `"linear"`, `"reinhard"`, `"filmic"`, `"aces"` or `"agx"` |
| `tonemap_exposure` | `1` | Multiplies lit colors before they are tonemapped |
| `tonemap_white` | `1` | The color tonemapped to white, at least 1 with `clustered` (`"agx"` uses its own) |
| `tonemap_agx_white`, `tonemap_agx_contrast` | `16.29`, `1.25` | `clustered`: `"agx"`'s white, at least 2, and how steep its curve is |
| `glow_enabled` | `false` | Bright colors bleed into what is around them |
| `glow_levels` | `[0, 0.8, 0.4, 0.1, 0, 0, 0]` | `clustered`: how much each of glow's seven levels adds, from the sharpest to the softest |
| `glow_normalized` | `false` | `clustered`: `glow_levels` are divided by their sum |
| `glow_intensity` | `0.3` | How strong the glow is |
| `glow_strength` | `1` | `clustered`: multiplies each level as it is blurred |
| `glow_blend_mode` | `"screen"` | `clustered`: `"additive"`, `"screen"`, `"softlight"`, `"replace"` or `"mix"` |
| `glow_mix` | `0.05` | `clustered`: how much glow replaces the colors with `"mix"` |
| `glow_bloom` | `0` | How much of every color glows, from 0 to 1 |
| `glow_hdr_threshold`, `glow_hdr_scale` | `1`, `2` | Colors glow from the threshold, fully at the threshold plus the scale |
| `glow_hdr_luminance_cap` | `12` | The brightest glow |
| `adjustment_enabled` | `false` | Brightness, contrast, saturation and color correction apply |
| `adjustment_brightness`, `adjustment_contrast`, `adjustment_saturation` | `1`, `1`, `1` | Multiply colors; contrast 0 is flat gray, saturation 0 gray |
| `adjustment_color_correction` | `""` | A lookup texture colors pass through: 1 pixel tall, or as wide as its height squared |
| `compositor` | `""` | A [`.pipeline.json` file](#compositor-shaders-and-pipeline-files): the passes it turns off and the compositor effects it draws |
| `ssr_enabled` | `false` | `clustered`: [screen-space reflections](#screen-space-reflections) reflect what is on the screen in shiny surfaces |
| `ssr_max_steps` | `64` | How many steps a reflected ray takes at most, from 1 to 512 |
| `ssr_fade_in` | `0.15` | How reflections fade in where they leave the surface, as an easing curve |
| `ssr_fade_out` | `2` | How reflections fade out toward the screen's edges, as an easing curve |
| `ssr_depth_tolerance` | `0.5` | How far behind what is on the screen a ray still hits it, in meters, from 0.01 to 128 |
| `ssao_enabled` | `false` | `clustered`: [screen-space ambient occlusion](#ambient-occlusion) darkens corners and what is close to a surface |
| `ssao_radius` | `1` | How far around a pixel occludes it, in meters, from 0.01 to 16 |
| `ssao_intensity` | `2` | How dark occlusion is, from 0 to 16 |
| `ssao_power` | `1.5` | The occlusion's curve: higher darkens only what is most occluded, from 0.01 to 10 |
| `ssao_detail` | `0.5` | How much the pixels right beside a pixel occlude it, for small creases, from 0 to 5 |
| `ssao_horizon` | `0.06` | Samples below this angle above a surface don't occlude it, from 0 to 1 |
| `ssao_sharpness` | `0.98` | How much the blur keeps to edges, from 0 to 1 |
| `ssao_light_affect`, `ssao_ao_channel_affect` | `0`, `0` | How much occlusion darkens direct light too: their product mixes them, each from 0 to 1 |
| `fog_enabled` | `false` | [Fog](#fog) fades what is far away, or low down, into its color |
| `fog_mode` | `"exponential"` | `"exponential"` thickens with distance by `fog_density`; `"depth"` from `fog_depth_begin` to `fog_depth_end` |
| `fog_light_color`, `fog_light_energy` | `[0.518, 0.553, 0.608, 1]`, `1` | The fog's color, sRGB, and how bright it is |
| `fog_sun_scatter` | `0` | How much directional lights brighten the fog looked through toward them |
| `fog_density` | `0.01` | How thick exponential fog is |
| `fog_aerial_perspective` | `0` | How much the sky colors the fog in front of it, from 0 to 1 (over the sky only, as the compatibility renderer) |
| `fog_sky_affect` | `1` | How much fog covers the sky or background, from 0 to 1 |
| `fog_height`, `fog_height_density` | `0`, `0` | Fog thickens below this height, by this much; `0` for none |
| `fog_depth_curve`, `fog_depth_begin`, `fog_depth_end` | `1`, `10`, `100` | How depth fog grows, where it begins and where it is thickest; an end of `0` or less is the camera's `far` |
| `volumetric_fog_enabled` | `false` | `clustered`: [volumetric fog](#volumetric-fog) fills the view, lit by the lights and shaded by their shadows |
| `volumetric_fog_density` | `0.05` | How thick it is |
| `volumetric_fog_albedo` | `[1, 1, 1, 1]` | The color it scatters light with, sRGB |
| `volumetric_fog_emission`, `volumetric_fog_emission_energy` | `[0, 0, 0, 1]`, `1` | The light it gives off itself, sRGB, and how bright |
| `volumetric_fog_anisotropy` | `0.2` | Which way it scatters light, from -0.9 (back toward the light) through 0 (every way) to 0.9 (on, so it glows looked through toward a light) |
| `volumetric_fog_length` | `64` | How far from the camera it reaches, in meters; what is past it is seen through all of it |
| `volumetric_fog_detail_spread` | `2` | How its slices spread over its length: above 1, more of them are near the camera, from 0.5 to 6 |
| `volumetric_fog_ambient_inject` | `0` | How much the ambient light (and the sky's, as meshes take it) lights it, from 0 to 16 |
| `volumetric_fog_gi_inject` | `1` | How much the light of the [`VoxelLighting3D`s](#voxelgi) it is in lights it, from 0 to 16 |
| `volumetric_fog_sky_affect` | `1` | How much it covers the sky, from 0 to 1 |
| `volumetric_fog_temporal_reprojection_enabled`, `volumetric_fog_temporal_reprojection_amount` | `true`, `0.9` | Each frame blends in this much of the frame before's fog, from 0.5 to 0.99, smoothing it |
| `field_lighting_enabled` | `false` | `clustered`: [SDFGI](sdfgi.md), fully dynamic global illumination, bounces the lights and the sky off the meshes around the camera with nothing baked. Research: only the software device draws it |
| `field_lighting_cascades` | `4` | Cascades around the camera, each twice as far as the one before, from 1 to 8 |
| `field_lighting_min_cell_size` | `0.2` | The nearest cascade's cell size in meters; each holds 128 cells across |
| `field_lighting_y_scale` | `"75_percent"` | How far cascades reach up and down, as a share of across: `"50_percent"`, `"75_percent"` or `"100_percent"` |
| `field_lighting_use_occlusion` | `false` | Probes behind walls light less, which cuts light leaks |
| `field_lighting_read_sky_light` | `true` | Rays that leave the cascades take the sky's light (or the ambient light) |
| `field_lighting_bounce_feedback` | `0.5` | How much of the probes' light surfaces bounce again, from 0 to 1.99; `0` for one bounce |
| `field_lighting_energy` | `1` | Multiplies its light, from 0 to 8 |
| `field_lighting_normal_bias`, `field_lighting_probe_bias` | `1.1`, `1.1` | How far along a pixel's normal it reads the probes, and how far probes' rays start from them, in cells, from 0 to 4 |

How colors are finished depends on the project's [rendering
method](project-format.md#rendering-methods).

With `clustered`, the background and meshes draw linear into a texture of 16-bit floats the
frame's size, so colors keep their brightness above 1. Glow blurs the parts above
`glow_hdr_threshold` into up to seven textures, the first half the frame's size and each next
one half the last, drawing only as far as the last level of more than 0.01. A pass over the
frame then exposes every pixel, blends glow in by `glow_blend_mode`, tonemaps it, adjusts and
corrects it, and turns it to sRGB, before the 2D draws go over it. Alpha blending happens in
linear colors.

With `compatibility`, as the compatibility renderer, meshes are exposed and tonemapped as they
draw when there is no glow and no adjustments, and the background is left alone. With either, the
meshes draw exposed but not tonemapped into a texture of the frame's size, and a pass over the
frame screens glow in, tonemaps, adjusts and corrects every pixel, the background's too. Glow
blurs the texture's bright parts through four textures each half the size of the last. The
textures hold 8 bits a channel, so drawn colors reach 1 at most: glow needs `glow_hdr_threshold`
below 1, or `glow_bloom`, and `glow_levels`, `glow_strength`, `glow_blend_mode` and `glow_mix` do
nothing.

A color correction texture one pixel tall maps each channel by its value along x, as 1D LUTs (a
`gradient_1d` texture) do. One as wide as its height squared is a 3D LUT: height slices of height by
height pixels side by side, blue choosing the slice and red and green the pixel in it. A texture of
another shape, or one that can't load, is reported and left out.

### CameraLens

How a camera exposes and focuses the 3D world. A `Camera3D` uses the one on its own entity, or
else the one on the first `Environment3D`'s, as `Environment3D.camera_attributes`.

| Field | Default | Meaning |
| --- | --- | --- |
| `exposure_multiplier` | `1` | Brightens the lights, emission, the background and the sky, and so the sky's light, but not `ambient_light_color` or fog |
| `exposure_sensitivity` | `100` | The camera's ISO, which the auto exposure sensitivities are over |
| `auto_exposure_enabled` | `false` | `clustered`: exposes each frame by how bright it is |
| `auto_exposure_scale` | `0.4` | The brightness frames are exposed toward: higher is brighter |
| `auto_exposure_speed` | `0.5` | How much of the way to a new brightness the exposure moves each second of game time |
| `auto_exposure_min_sensitivity`, `auto_exposure_max_sensitivity` | `0`, `800` | The least and most brightness the exposure follows, in ISO: a scene darker than the least stays dark, and one brighter than the most stays bright |
| `auto_exposure_metering` | `"average"` | How a frame's brightness is measured: `"average"`; `"log_average"` (SlashEngine's own) averages its natural logarithm and takes the exponential, a geometric mean, as Unreal's auto exposure meters in log space, so a few bright spots darken the rest less |
| `dof_blur_far_enabled` | `false` | `clustered`: blurs what is past `dof_blur_far_distance` |
| `dof_blur_far_distance`, `dof_blur_far_transition` | `10`, `5` | Meters from the camera where the far blur starts, and over how many more it grows to full. A negative transition grows it as a lens does instead, by how far past the distance something is |
| `dof_blur_near_enabled` | `false` | `clustered`: blurs what is nearer than `dof_blur_near_distance` |
| `dof_blur_near_distance`, `dof_blur_near_transition` | `2`, `1` | Meters from the camera where the near blur starts, and over how many fewer it grows to full. A negative transition grows it as a lens does instead, by how far short of the distance something is |
| `dof_blur_amount` | `0.1` | How much it blurs, from 0 to 1: the widest blur is 64 pixels times this |
| `chromatic_aberration` | `0` | Splits red and blue apart toward the frame's edges: the shift at a corner, as a share of the frame's size (0.01 is 1%); 0 for none |
| `lens_flare` | `0` | How strong lens flares are; 0 for none. They are made from the `Environment3D`'s glow, so they need `glow_enabled` |
| `lens_flare_ghosts` | `4` | How many ghosts a flare makes, from 0 to 8 |
| `lens_flare_dispersal` | `0.3` | How far apart the ghosts are, along the line from a bright spot through the frame's middle |
| `lens_flare_halo` | `0.45` | How far from the frame's middle the halo ring is, as a share of the frame; 1 for no halo |
| `vignette` | `0` | How dark the corners get, from 0 to 1 |
| `film_grain` | `0` | How much noise film grain adds; it changes each tick of game time |
| `motion_blur` | `0` | How much of what moved since the frame before is blurred along its move, camera moves included: 1 the whole move, 0.5 half, as a shutter open half the frame; 0 for none |
| `motion_blur_max` | `0.05` | The longest blur, as a share of the frame's width |

Auto exposure measures each frame: each pixel's brightest channel is averaged in blocks of 8 by
8, then the blocks' averages, down to one value, and the frame is exposed by
`auto_exposure_scale` over it, glow too. The brightness moves toward each new frame's by
`auto_exposure_speed` per second of game time, so the same frames at the same times expose the
same way. It starts from the first frame's own brightness when auto exposure turns on, when the
camera follows other attributes, or when game time goes back, as after a restore. With
`"log_average"` metering the first pass takes each pixel's logarithm and the last the average's
exponential; the rest is the same. `compatibility` has no auto exposure.

Depth of field blurs, in the clustered renderer, by each pixel's distance in the
depth buffer, between the sky and meshes and glow. Each pixel's blur size is worked out from the
distances, then the frame is blurred by the project's bokeh shape (`rendering.depth_of_field` in
[project.json](project-format.md)) and mixed with the sharp frame by that size, so what is in
focus stays sharp. The box and hexagon blur in two passes, at half size for the `very_low` and
`low` qualities; the circle gathers a spiral of samples at half size. Frames smaller than 8 by 8
aren't blurred, and `compatibility` has no depth of field.

The lens effects run in the tonemap pass, so every renderer but `compatibility` draws them, and
they're the same on every device. Chromatic aberration reads red from one side of each pixel and
blue from the other, by the pixel's distance from the middle. A lens flare reflects the glow's
brightest level through the frame's middle: `lens_flare_ghosts` copies spaced by
`lens_flare_dispersal`, plus a halo ring, faded toward the edges and added before tonemapping. A
flare on a lens whose environment has no glow is reported and isn't drawn. The vignette and film
grain come last, on the final colors; the grain's pattern follows the tick, so a replay draws
the same grain.

Motion blur runs after depth of field, before auto exposure and glow, in every renderer but
`compatibility`. Each mesh's pixels move by how far the mesh and the camera moved since the
frame before; where nothing drew, as the sky, by the camera's move alone. Each pixel takes the
longest blur of its own and of the pixels around it that are no farther away and whose blur
reaches it, and averages 8 points along it, so a moving mesh smears over what is behind it as
well as over itself. A frame with no frame before, as a target's first, doesn't blur.

### Skies

A `"sky"` background draws the sky material on the `Environment3D`'s entity behind the meshes,
worked out for each pixel's view direction: a `SkyGradient`, a `SkyScattering`, a
`SkyAtmosphere` or a `SkyPanorama`. An entity with none has a default procedural sky; one with two
is reported, and the first of those four draws. A `VolumetricClouds` on the same entity draws
clouds over whichever it is. Colors are sRGB and textures project paths, and
`background_energy_multiplier` brightens the sky. The clustered renderer works the sky out from
its colors, textures and suns made linear, and leaves the result linear; `compatibility` works
it out in sRGB and makes the result linear, so the same material is darker and grayer there.

The sky shows the sun of each `SunLight3D` whose `sky_mode` isn't `"light_only"`, up to
four in tree order, where the light shines from, in its `light_color` and `light_energy`, sized
by its `light_angular_distance`. `sky_rotation` turns the sky and `sky_custom_fov` sees it
through another field of view. The sky also lights the meshes, as its [light](#sky-light).

`SkyGradient` is a gradient from the horizon up to the sky's top and down to the
ground's bottom, with each sun on it:

| Field | Default | Meaning |
| --- | --- | --- |
| `sky_top_color`, `sky_horizon_color` | `[0.385, 0.454, 0.55, 1]`, `[0.6463, 0.6558, 0.6708, 1]` | The sky straight up and at the horizon |
| `sky_curve` | `0.15` | How quickly the sky turns from the horizon's color to the top's |
| `sky_energy_multiplier` | `1` | Brightens the sky above the horizon |
| `sky_cover`, `sky_cover_tint` | `""`, `[1, 1, 1, 1]` | A panorama over the sky, such as clouds, tinted; its alpha says how much shows |
| `ground_bottom_color`, `ground_horizon_color` | `[0.2, 0.169, 0.133, 1]`, `[0.6463, 0.6558, 0.6708, 1]` | The ground straight down and at the horizon |
| `ground_curve`, `ground_energy_multiplier` | `0.02`, `1` | The same for the ground |
| `sun_angle_max`, `sun_curve` | `30`, `0.15` | Degrees from a sun's edge its glow reaches, and how it fades |
| `use_debanding` | `true` | A little noise, so gradients don't band |
| `energy_multiplier` | `1` | Brightens all of it |

`SkyScattering` scatters the first sun's light through the air, after Preetham:

| Field | Default | Meaning |
| --- | --- | --- |
| `rayleigh_coefficient`, `rayleigh_color` | `2`, `[0.3, 0.405, 0.6, 1]` | How much the air scatters light, and the color it scatters |
| `mie_coefficient`, `mie_eccentricity`, `mie_color` | `0.005`, `0.8`, `[0.69, 0.729, 0.812, 1]` | How much haze scatters, how much of it toward the sun, and its color |
| `turbidity` | `10` | How hazy the air is |
| `sun_disk_scale` | `1` | Scales the sun's disk |
| `ground_color` | `[0.1, 0.07, 0.034, 1]` | Below the horizon |
| `energy_multiplier` | `1` | Brightens it |
| `use_debanding` | `true` | As the procedural sky's |
| `night_sky` | `""` | A panorama behind the sky, such as stars |

`SkyAtmosphere` marches each pixel's view through a planet's air, after Hillaire's 2020 sky and
atmosphere: each sun's light scattered by the air (Rayleigh) and by haze (Mie) and absorbed by
ozone, dimmed on its way in, so the sky is blue overhead, pale at the horizon and red round a low
sun; below the horizon is the ground, lit through the air. Lengths are kilometers and
coefficients per kilometer, and colors are linear ratios; the defaults are Earth's. The camera's
height is `altitude` plus its own y in meters, so a camera high up sees the sky darken overhead.
It is worked out linear in both renderers.

| Field | Default | Meaning |
| --- | --- | --- |
| `planet_radius`, `atmosphere_height` | `6360`, `100` | The planet's radius and how high its air goes, kilometers |
| `altitude` | `0` | Kilometers the ground is below the world's y = 0 |
| `rayleigh_scattering`, `rayleigh_scale`, `rayleigh_height` | `[0.175287, 0.409607, 1, 1]`, `0.0331`, `8` | The air's scattering color, times its scale per kilometer, and the kilometers it thins to 1/e over |
| `mie_scattering`, `mie_absorption` | `0.003996`, `0.000444` | How much haze scatters and darkens, per kilometer |
| `mie_anisotropy`, `mie_height` | `0.8`, `1.2` | How much of the haze's light goes on forward (the glow round the sun), and the kilometers it thins over |
| `ozone_absorption`, `ozone_scale` | `[0.345561, 1, 0.045189, 1]`, `0.001881` | Ozone's absorption, 10 to 40 kilometers up, times its scale per kilometer |
| `ground_albedo` | `[0.4, 0.4, 0.4, 1]` | How much light the ground below the horizon gives back |
| `multi_scattering` | `1` | How much light scattered more than once adds, 0 to 2 |
| `sun_disk_scale` | `1` | Scales the sun's disk |
| `energy_multiplier` | `1` | Brightens it |

`VolumetricClouds` is a layer of clouds over the sky, marched for each pixel through noise that
the wind carries by game time, lit by the first sun (red at sunset over a `SkyAtmosphere`, as its
light comes through the air) and on their shadowed sides by the sky behind them. Heights and
lengths are meters of the world; a camera above the layer sees them from above. They turn with
`sky_rotation`. The sky's [light](#sky-light) is drawn without them, so it isn't drawn again each
frame they move.

| Field | Default | Meaning |
| --- | --- | --- |
| `bottom`, `thickness` | `1500`, `2500` | The layer's bottom above y = 0, and how far its top is above that |
| `coverage`, `density` | `0.5`, `0.02` | How much of the sky they cover, 0 to 1, and the light the thickest cloud stops a meter |
| `albedo`, `ambient` | `[1, 1, 1, 1]`, `1` | Their color, linear, and how much of the sky lights their shadowed sides |
| `anisotropy` | `0.6` | How much more light goes on forward, the silver lining toward the sun, 0 to 0.95 |
| `scale`, `detail` | `4000`, `0.5` | Meters across the noise's biggest features, and how much of the smaller ones show |
| `wind` | `[10, 0]` | Meters a second they move along x and z |
| `distance` | `30000` | Meters away they fade out |
| `steps`, `shadow_steps` | `24`, `4` | Samples along each pixel's view (4 to 128) and toward the sun from each (1 to 16); more is smoother and slower |

`SkyPanorama` is an equirectangular texture all round, x once round the horizon and y from
straight up to straight down:

| Field | Default | Meaning |
| --- | --- | --- |
| `panorama` | `""` | The texture; with none the sky is black |
| `filter` | `true` | Samples it smoothly; `false` takes its nearest texel |
| `energy_multiplier` | `1` | Brightens it |

### Sky light

The sky lights meshes and shines in them. The sky material on the `Environment3D`'s entity (or the
default procedural sky) is drawn into a cube of `sky_radiance_size` texels a side, with its suns but
without fog, and blurred into smaller levels for rougher surfaces, down to four texels a side, each
filtered by GGX samples. It is drawn again only when the sky changes.

Ambient light comes from it when `ambient_light_source` is `"sky"`, or `"background"` with a sky
background: each surface gets the blurriest level's light from where its normal faces, times
`background_energy_multiplier`, mixed with `ambient_light_color` times `ambient_light_energy` by
`ambient_light_sky_contribution`. Reflections come from it when `reflected_light_source` is
`"sky"`, or `"background"` with a sky background: a smooth surface reflects the sharp level and a
rough one a blurrier level, and dark ambient light dims them. Either can use the sky while the
background is a color: the sky then lights the meshes without being drawn behind them.

### Fog

Fog is the compatibility renderer's. After lighting and before exposure, each mesh fades toward
the fog's color by distance (exponential fog, or depth fog between its begin and end) and below
`fog_height`, and directional lights brighten the fog toward them by `fog_sun_scatter`. The sky
fades by `fog_sky_affect`, after `fog_aerial_perspective` mixes its colors into the fog's. A
`"color"` or `"clear_color"` background is fogged as a sky of that color, which the background's
energy multiplies twice. A material's `disable_fog` leaves it clear.

### Volumetric fog

With `clustered`, `volumetric_fog_enabled` fills the view with fog that the lights shine through and
the shadows fall in. Each frame, the view out to `volumetric_fog_length` is cut into froxels (cells
across, down and into the screen, set by the project's `rendering.volumetric_fog`, see
[project-format.md](project-format.md#volumetric-fog)), more of them near the camera by
`volumetric_fog_detail_spread`. A compute pass works out each froxel's light: its emission, the
directional lights through their shadow maps, the omni and spot lights that reach it (through the
meshes' clusters, with their shadows), the ambient light by `volumetric_fog_ambient_inject`, the
light of the first eight `VoxelLighting3D`s whose boxes hold it by `volumetric_fog_gi_inject` (every
level of each), each scattered toward the camera by `volumetric_fog_anisotropy` (the
Henyey-Greenstein phase) and times each light's `light_volumetric_fog_energy`. With temporal
reprojection, each froxel is sampled at a point that moves each frame and blends in the frame
before's light where it was then. The volume is blurred across and down, then gathered along each
column into the light the fog in front of each point adds and how much of it the fog lets through.

Meshes are seen through the volume at their depth, after the [fog](#fog),
and the sky through all of it by `volumetric_fog_sky_affect` (a `"color"` or `"clear_color"`
background is left as it is unless the fog draws it as a sky). Transparent meshes take it too; a
material's `disable_fog` leaves it out. Frames with no meshes and reflection probes' cubes go
without it, and `compatibility` has none. Every device draws the same passes (the software
device on the CPU, so `frame.capture` shows it), and a target's first frame starts from its own
density instead of fading in from none.

#### Fog volumes

A `FogVolume` adds fog to the volumetric fog in a shape: mist in a hollow, a glowing cloud,
or a box of clear air in fog where its material's density is below 0. It is filled as the
`FogVolumeLook` on its entity says, and with none: a density of 1, white, filling the shape and
stopping at its edge. A material's density fades toward the shape's edges by `edge_fade`, and
with height above the entity by `height_falloff`.

Each volume fills the froxels between its corners' froxels (the whole view across
while the camera is near it), up to 32 a frame, those after left out and reported, and adds to
each froxel in fixed point: its density in 1024ths, and the light it scatters and its
glow held to what 11, 11 and 10 bits a channel carry. A `"world"` volume fills every froxel, as
big as twice the froxels in each direction, so a material on one fades by `edge_fade` (0 keeps
it whole). Volumes only show with `volumetric_fog_enabled`, in `clustered`, to cameras whose
`layer_filter` has one of their `layers`.
[examples/fog-volumes-3d](../../examples/fog-volumes-3d/) fills a cellar with them.

| `FogVolume` field | Default | Meaning |
| --- | --- | --- |
| `size` | `[2, 2, 2]` | The shape's size, centered on the entity, in its space; at 0 or more |
| `shape` | `"box"` | `"ellipsoid"`, `"cone"` (pointing up), `"cylinder"` (upright), `"box"` or `"world"` (everywhere) |
| `layers` | `1` | The render layers it is on, which cameras' `layer_filter` see |

| `FogVolumeLook` field | Default | Meaning |
| --- | --- | --- |
| `density` | `1` | Added to the fog's own; below 0 takes fog away |
| `albedo` | `[1, 1, 1, 1]` | The color it scatters light with, sRGB |
| `emission` | `[0, 0, 0, 1]` | The light it gives off itself, sRGB |
| `height_falloff` | `0` | How fast it thins above the entity: it halves every 1 / `height_falloff` meters |
| `edge_fade` | `0.1` | How it fades toward the shape's edges, as an exponent on the depth into it: 0 doesn't fade |

### Ambient occlusion

With `clustered`, `ssao_enabled` darkens what light can't easily reach (corners, creases and what is
close to a surface), following Intel's ASSAO. Before the meshes' color pass, a prepass draws the
opaque meshes' depth and view-space normals. The depth is made linear and split into four slices of
every other pixel; each slice's occlusion is gathered from the depth within `ssao_radius` of each
pixel, blurred along edges by `ssao_sharpness`, and the slices are put back together at the frame's
size. The color pass multiplies each opaque mesh's ambient light by the occlusion, which dims its
reflections too, and its direct light by `ssao_light_affect` times `ssao_ao_channel_affect` of it.
Occlusion fades out with distance, and the project's `rendering.ssao`
([project-format.md](project-format.md#ssao)) sets its quality, size, blur and fade. Transparent
meshes get none, and `compatibility` has no SSAO. The software device draws the same passes on the
CPU, so `frame.capture` shows it too.

With the project's `rendering.ray_tracing.ambient_occlusion` on
([project-format.md](project-format.md#ray-tracing)), devices that trace rays trace the occlusion
instead of gathering it from the screen. After the prepass, each opaque pixel sends
`ambient_occlusion_samples` rays over the half of the sphere its normal faces, cosine weighted, up
to `ssao_radius` meters. The share that hits a mesh whose `cast_shadow` isn't `"off"`, times
`ssao_intensity` (at most 0.98) and to `ssao_power`, is its occlusion, and lights it as above. Rays
find what the screen doesn't show, such as the backs of things and what is off the screen, so
creases come out darker than SSAO's; there is no fade with distance, and `rendering.ssao`'s settings
don't apply. `ssao_enabled` still turns it on and off. As with [ray-traced
shadows](#ray-traced-shadows), the software device traces it on the CPU and Vulkan, Metal and
Direct3D 12 GPUs that trace rays on the GPU, alpha-tested meshes there occluding whole; other
devices draw SSAO. [examples/ray-traced-ao-3d](../../examples/ray-traced-ao-3d) traces a room's
corners.

### Screen-space reflections

With `clustered`, `ssr_enabled` reflects what is on the screen in shiny surfaces. From the prepass's
depth and normals (halved first at half size, keeping the nearest of each 2x2 pixels), a pyramid of
the nearest depths is made. Each opaque pixel's reflected ray steps across it, up to `ssr_max_steps`
times, dropping a level where it might hit something and climbing one where it can't, and hits what
it passes behind by no more than `ssr_depth_tolerance`. Where it lands it reads the frame before,
moved to where it is now, fading in near the surface by `ssr_fade_in` and out toward the screen's
edges by `ssr_fade_out`. Rougher pixels read blurrier levels of a pyramid of the reflections, and
the result is resolved to the frame's size along its depths and normals. The color pass puts the
reflections over the sky's (see [Sky light](#sky-light)), weighed by how much the ray found, and
then the material's Fresnel. A target's first frame is drawn once without them, for the next to
reflect.

Only what is on the screen is reflected: what is off it, or hidden behind something nearer,
isn't. Surfaces from roughness 0.7 up and transparent meshes take none, and `compatibility` has
no SSR. The project's `rendering.ssr`
([project-format.md](project-format.md#screen-space-reflections)) sets its resolution. The
software device draws the same passes on the CPU, so `frame.capture` shows them too.

With the project's `rendering.ray_tracing.reflections` on
([project-format.md](project-format.md#ray-tracing)), devices that trace reflections trace them
instead of finding them on the screen. After the prepass, each opaque pixel smoother than roughness
0.7 sends `reflection_samples` rays off its surface, each reflected about one of GGX's microfacet
normals for its roughness, through every mesh the frame draws. What a ray meets is lit as the [path
tracer](commands.md#framecapture)'s bounces light it: what it gives off, the lights through
ray-traced shadows (for those with `shadow_enabled`), and the environment's light along its normal
and its mirror direction. The light the rays bring back, and the share of them that meet something,
go where SSR's reflections go, so the color pass covers the sky's reflections with them as above,
fading them out from roughness 0.6. Rays find what the screen doesn't show: what is off it or behind
something nearer. `ssr_enabled` still turns them on and off, and the other `ssr_*` fields and
`rendering.ssr` don't apply. The software device traces them, so `frame.capture` returns them, and
so does the GPU device on Vulkan, Metal or Direct3D 12 where the GPU traces rays, shading what rays
meet from its material's colors and its albedo, metallic, roughness, emission and normal textures
(the first 64 textures a frame's draws use; the rest read white), its vertex colors and the sky's
radiance at its sharpest. Hits on terrains, lightmapped meshes and `VoxelLighting3D`s are lit as
plain materials. Other GPUs draw SSR.
[examples/ray-traced-reflections-3d](../../examples/ray-traced-reflections-3d) reflects a banner
above the screen.

### Reflection probes

A `ReflectionProbe` is a box whose meshes reflect a cube drawn from inside it: shiny floors and
metal in a room reflect its walls instead of the sky. With `clustered`, the renderer draws the world
into the probe's cube from `origin_offset` through six 90-degree views, out to the box's sides or
`max_distance` if that is further, with the `layer_filter` layers' meshes, the frame's lights
(shadows with `enable_shadows`), sky and fog, but no post-processing, SSAO, SSR or probes. The cube
is filtered into blurrier levels as the [sky's light](#sky-light) is. `"once"` draws it when the
probe first shows and again when it moves or its box, offset, distance, layers or shadows change;
`"always"` draws it every frame, which costs six frames' worth of drawing. With `interior`, the cube
shows no sky, fog or ambient light, only the project's clear color behind the meshes, as for a room.

| Field | Default | Meaning |
| --- | --- | --- |
| `update_mode` | `"once"` | `"once"` or `"always"` |
| `intensity` | `1` | How bright its reflections are |
| `blend_distance` | `1` | How far in from the box's sides it fades in, in meters |
| `max_distance` | `0` | How far the cube sees, when further than the box's sides |
| `size` | `[20, 20, 20]` | The box, centered on the entity, in meters |
| `origin_offset` | `[0, 0, 0]` | Where the cube is drawn from, inside the box |
| `box_projection` | `false` | Aims reflections at the box's walls, for a room shaped like the box |
| `interior` | `false` | Draws the cube without the sky, fog or ambient light |
| `enable_shadows` | `false` | Draws shadows into the cube |
| `layer_filter` | `1048575` | The layers whose meshes the cube shows |
| `reflection_mask` | `1048575` | The layers whose meshes reflect it |
| `mesh_lod_threshold` | `1` | Pixels of the atlas's cube size a model's coarser [LODs](#mesh-lods) may be off by in the cube; `0` draws every mesh in full |
| `ambient_mode` | `"environment"` | Ambient light inside it: `"disabled"` (the environment's), `"environment"` (the cube's blurriest level) or `"color"` |
| `ambient_color` | `[0, 0, 0, 1]` | The ambient light for `"color"`, in sRGB |
| `ambient_color_energy` | `1` | `ambient_color`'s energy |

Each opaque pixel inside a probe's box, on a mesh in its `reflection_mask`, reflects the cube's
level for its roughness in place of the sky's, times `intensity`, and with `ambient_mode` takes
its ambient light from it too. Toward the box's sides the probe fades out over `blend_distance`.
Where probes overlap they blend: probes are sorted largest first, smaller ones take the pixel
first and larger ones fill what is left, and the sky fills the rest. The probe's rotation turns
its box; its scale is ignored. Probes share one atlas of cubes, `rendering.reflections` in
project.json ([project-format.md](project-format.md#reflection-probes)), which sets their size and
how many a frame draws (at most 42; the smallest past that reflect nothing). `compatibility` draws
no probes yet. The software device draws the same captures and reflections on the CPU, so
`frame.capture` shows them too.

### Baked lightmaps

A `BakedLighting3D` bakes light into textures: light that bounces off walls and floors, soft shadows
and sky light, worked out once rather than every frame. [`lightmap.bake`](commands.md#lightmapbake)
traces it on the CPU on the GPU, and writes a `.lightmap.json` file and its `.hdr` texels, naming
the file in `light_data`. It bakes the `Model3D`s whose `lighting_mode` is `"static"`, visible under
the entity's parent (the whole world for a root), lit by the lights there whose `light_bake_mode`
isn't `"disabled"`:

- Each mesh is unwrapped into lightmap UVs with xatlas, at 0.2 meters a texel times
  `texel_scale` and its `lightmap_texel_scale`. Meshes alike are unwrapped once, and the unwraps
  are packed into slices no larger than `max_texture_size`.
- Every texel takes the direct light of the lights, with shadows softened by their size, and
  rays traced from it (`quality`: 32, 128, 512 or 2048) bring the light of `bounces` bounces
  and of the environment. Emissive materials light their surroundings.
- The denoiser smooths the noise, and seams between charts are blended.

A bake is the same on every machine and for any number of threads, and takes seconds for a
room at `"medium"`. A model part with a skin isn't baked, since its bones move it.

| Field | Default | Meaning |
| --- | --- | --- |
| `quality` | `"medium"` | `"low"`, `"medium"`, `"high"` or `"ultra"`: 32, 128, 512 or 2048 rays a texel |
| `supersampling`, `supersampling_factor` | `false`, `2` | Bakes at the factor times the texels, then shrinks them |
| `bounces` | `3` | Times light bounces, 0 to 16 |
| `bounce_indirect_energy` | `1` | Times the light each bounce carries |
| `use_texture_for_bounces` | `true` | Bounces take direct light from the lightmap rather than tracing the lights again |
| `use_denoiser`, `denoiser_strength`, `denoiser_range` | `true`, `0.1`, `10` | Smooths the noise |
| `bias` | `0.0005` | How far rays start off surfaces, against self-shadowing |
| `texel_scale` | `1` | Times every mesh's texels across |
| `max_texture_size` | `16384` | The widest and tallest a slice may be |
| `environment_mode` | `"scene"` | What rays that leave the world bring: `"disabled"`, `"scene"` (the [Environment3D's](#worldenvironment) ambient light or sky) or `"custom_color"` |
| `environment_custom_color`, `environment_custom_energy` | `[1, 1, 1, 1]`, `1` | The light for `"custom_color"` |
| `camera_attributes` | `""` | An entity whose `CameraLens`'s `exposure_multiplier` it bakes with |
| `generate_probes_subdiv` | `"8"` | Where [light probes](#light-probes) go: `"disabled"` for the bounds' corners only, or `"4"`, `"8"`, `"16"` or `"32"` cells along the longest side of an octree over the static meshes |
| `interior` | `false` | Moving meshes inside its probes' bounds take only interior `BakedLighting3D`s' light |
| `light_data` | `""` | The `.lightmap.json` file it bakes into and draws from |

Each baked mesh then draws with its texels as its ambient light, in place of the
Environment3D's and the probes' (it still reflects the sky and probes), bicubically filtered
and scaled by the camera's exposure over the one it was baked with. A `"static"` light isn't
drawn on lightmapped meshes, since the lightmap holds its light; a `"dynamic"` one still is. A
mesh that changed since the bake draws without its lightmap, with a problem saying to bake again.
Every device draws lightmaps, including the software one, so `frame.capture` shows them.

A `.lightmap.json` file holds baked lightmap data in text (`slash-cli schema lightmap`): the
`texture` (an `.hdr` file of the slices one above the other), each slice's `width` and `height`,
the `slices`, the `baked_exposure`, the unwraps in `meshes` by a hash of each mesh (lightmap UVs,
the vertices they came from and the triangles, as base64), and the `users`: each baked entity, the
model `part`, its `mesh`, `slice` and `uv_rect`, then its `probes` (below). `scene validate` checks a BakedLighting3D's
`light_data` and `camera_attributes`, and exports ship both files.

#### Light probes

A BakedLighting3D also bakes light probes, which light the meshes that move: a `Model3D` whose
`lighting_mode` is `"dynamic"` takes its ambient light from them, at its bounds' middle, in place
of the Environment3D's and the reflection probes'. Lights still light it live, `"static"` ones
included.

- Probes go at the corners of the bounds around the static meshes and at the corners of the octree
  cells (`generate_probes_subdiv` along the longest side) that their triangles touch. An entity with
  a `LightProbe3D` component (no fields) adds one where light changes quickly, as in a doorway;
  generated probes within half a cell of it are left out.
- Each probe traces rays (`quality`: 64, 256, 512 or 2048) for its light from every direction,
  kept as nine spherical harmonics coefficients, with the lightmap's bounces.
- The probes are joined into Delaunay tetrahedra and a BSP tree finds the one around a point. A
  moving mesh takes its four probes' light blended by where it is, turned with the BakedLighting3D
  and scaled by the camera's exposure over the one it was baked with, then eased toward it as it
  moves (15 times the frame's time). Where BakedLighting3Ds' bounds overlap,
  their light blends by how far inside each the mesh is, and an `interior` one stands in for the
  rest. Outside every BakedLighting3D's bounds, it takes the scene's ambient light.

The `.lightmap.json` file keeps them in `probes`: the `bounds` (position, then size), `interior`,
and as base64 the `points`, their `sh` light (27 floats each), the `tetrahedra` (four probe
indices each) and the `bsp` tree (24-byte nodes: a plane, then the node or tetrahedron on each
side). `scene validate` reports light, tetrahedra or nodes that don't fit the points.

### VoxelLighting3D

A `VoxelLighting3D` lights what is in a box with light that bounces: the static meshes in it are
voxelized into cells once, and the lights are injected into the cells as the game runs, so lights
that move or change bounce too. Meshes in the box take their ambient light and reflections from it,
by tracing cones through the cells. It is the clustered renderer only.

[`voxel_lighting.bake`](commands.md#voxel_gibake) voxelizes the `Model3D`s whose `lighting_mode` is
`"static"`, visible under the entity's parent (the whole world for a root), that touch its box:
each triangle goes down an octree to cells `subdiv` across the box's longest side, and each cell
takes the albedo, emission and normal of the triangles in it. It writes a `.voxellight.json` file
and names it in `data`. A bake is the same on every machine.

As the game runs, the renderer:

- Injects the lights into the cells whenever they, the VoxelLighting3D's place or its settings
  change on the GPU, here on the CPU on the job pool: the omni and spot lights whose
  `light_bake_mode` isn't `"disabled"` and whose range reaches the box, then every directional
  light, at most 32, each at its `light_energy` times its `light_indirect_energy`, shadowed through
  the cells where it casts shadows. A second bounce is traced through the first with
  `use_two_bounces`, and the light spreads up the octree by `propagation`.
- Plots the `"dynamic"` meshes whose bounds touch the box into the cells' light, again each frame
  one moves or changes: each is drawn from the six faces of its box into maps 16 times finer than
  the cells, the albedo, normal and emission of its nearest surfaces lit by the same lights, then
  shrunk down to the cells and blended over each level of the light. So a moving mesh bounces light
  onto what is near it, and glows on it where it is emissive. Moving meshes don't shadow the cells,
  a skinned model part is plotted at rest, and emission is plotted at an exposure of 1.
- Gives each mesh the VoxelLighting3Ds its bounds touch, at most two in the order they were
  made. Lightmapped meshes, `"dynamic"` meshes lit by [light probes](#light-probes),
  terrains and meshes drawn only into shadows take none.
- Traces cones from each pixel through the cells' light: four cones of 45 degrees for its
  ambient light, or six narrower ones with project.json's `rendering.voxel_lighting.quality` set
  to `"high"`, and one as wide as its roughness for its reflection. Where the cones find cells,
  their light goes over the environment's ambient light and sky reflections by how much they
  cover, before [reflection probes](#reflection-probes); where they find none, the environment
  shows through, except in an `interior` VoxelLighting3D.

Every device of the clustered renderer traces `VoxelLighting3D`s, including the software one, so
`frame.capture` shows them; the compatibility renderer draws without them.

| Field | Default | Meaning |
| --- | --- | --- |
| `subdiv` | `"128"` | Cells along the box's longest side: `"64"`, `"128"`, `"256"` or `"512"` |
| `size` | `[20, 20, 20]` | The box, centered on the entity, in its space |
| `camera_attributes` | `""` | An entity whose `CameraLens`'s `exposure_multiplier` emission is baked with; a camera's over it scales the light |
| `data` | `""` | The `.voxellight.json` file it bakes into and draws from |
| `dynamic_range` | `2` | The brightest light the cells hold, 1 to 8 |
| `energy` | `1` | Times the light meshes take |
| `bias` | `1.5` | Cells cones start out from surfaces, against lighting themselves |
| `normal_bias` | `0` | Cells cones start out along surfaces' normals |
| `propagation` | `0.5` | How much light spreads up into bigger cells, 0 to 1 |
| `use_two_bounces` | `true` | Light bounces twice inside the cells, not once |
| `interior` | `false` | Leaves out the environment's light: meshes take only the cells' |

A `.voxellight.json` file holds voxelized lighting data in text (`slash-cli schema voxel_light`):
the `bounds` it voxelized (position, then size, in the VoxelLighting3D's space), its `octree_size`
(cells along each axis), the `baked_exposure`, the `level_counts` of the octree from the root, and
its `cells` as base64, level by level, each sorted: a cell's place, albedo, emission and normal.
`scene validate` checks a VoxelLighting3D's `subdiv`, `size`, `camera_attributes` and `data`, and
exports ship the file.

### Decals

A `Decal` projects textures down its -Y onto the surfaces in a box: paint on a wall, a puddle on the
street, a scorch mark. Where its albedo texture covers a surface, the surface takes its color by
`albedo_mix`, its normal texture's bumps, and its ORM texture's ambient occlusion, roughness and
metallic (red, green and blue); its emission texture glows on top, whatever the albedo covers. A
decal with neither an albedo nor an emission texture draws nothing. Textures load as sprites' do, at
most 16384 texels across.

Decals go into the frame's clusters with the lights: up to 512 a frame, those nearest the camera
(less their `sorting_offset`) drawn last, on top. Each frame's textures are packed into one atlas,
with mipmaps that project.json's `rendering.textures.decals.filter` samples (see [Texture
forms](project-format.md#texture-forms)). The atlas holds 2^25 texels over its levels, so a texture
2048 texels across fits with room to spare; decals whose textures overflow it are left out and
reported, those before them kept. Every device of the clustered renderer draws decals, including the
software one, so `frame.capture` shows them, on unshaded meshes too; the compatibility renderer
draws without them. A mesh takes a decal when its `layers` share a bit with the decal's
`layer_filter`, and a camera sees a decal on its `layer_filter` layers.
[examples/decals-3d](../../examples/decals-3d/) paints a street with three.

| Field | Default | Meaning |
| --- | --- | --- |
| `size` | `[2, 2, 2]` | The box, centered on the entity, in its space; textures span its x and z |
| `texture_albedo` | `""` | Its color, sRGB with alpha, which covers the surface by alpha |
| `texture_normal` | `""` | Its bumps, Y down as most tools draw normal maps, where the albedo covers |
| `texture_orm` | `""` | Ambient occlusion, roughness and metallic in red, green and blue, where the albedo covers |
| `texture_emission` | `""` | Light it gives off, sRGB |
| `emission_energy` | `1` | Times the emission |
| `modulate` | `[1, 1, 1, 1]` | sRGB color times the albedo and emission; its alpha fades the decal |
| `albedo_mix` | `1` | How much of the surface's color the albedo replaces, 0 to 1; its normal, ORM and emission apply by alpha either way |
| `normal_fade` | `0` | Fades the decal on surfaces turned away from its -Y: 0 doesn't, 1 shows it only on surfaces facing it head on |
| `upper_fade` | `0.3` | How sharply it fades toward the top of its box, as an exponent: 0 doesn't fade |
| `lower_fade` | `0.3` | The same toward the bottom |
| `distance_fade_enabled` | `false` | Fade it out with distance from the camera |
| `distance_fade_begin` | `40` | Meters from the camera the fade starts |
| `distance_fade_length` | `10` | Meters over which it fades out; past them it isn't drawn |
| `layer_filter` | `0xFFFFF` | The mesh layers it projects onto |
| `layers` | `1` | The render layers it is on, which cameras' `layer_filter` see |
| `sorting_offset` | `0` | Meters taken off its distance when ordering decals, so it draws over closer ones |

### Occlusion culling

Before any of this, every mesh outside the camera's view is left out. On the GPU device (Vulkan,
Metal, Direct3D 12) and WebGPU the frustum test runs on the GPU, a thread a draw, which writes each
draw's indirect arguments (no instances when its box is wholly past one edge of the view), so the
CPU sends every draw and the GPU skips those out of view; the software device runs the same test on
the CPU, and OpenGL draws them all. A mesh's box counts as in view up to 1/64 of the view past an
edge, so TAA's and FSR 2's jitter never cut off what shows. Meshes drawn with a spatial shader that
has a `vertex()` are never culled, since it can move their corners anywhere, and shadow maps and
reflection probes draw every mesh.

An `Occluder3D` hides the meshes behind it from the camera: while project.json's
[`rendering.occlusion_culling.enabled`](project-format.md#occlusion-culling) is on, each frame the
renderer casts a ray through each texel of a small depth buffer into every occluder's triangles (on
a bounding volume hierarchy of its own), keeps the farthest depth in each texel of its mipmaps, and
leaves out each mesh whose bounds are behind that depth everywhere they cover. Occluders draw
nothing; put them a little inside the walls they stand for, so they don't hide what shows past the
walls' edges.

- The buffer has `occlusion_rays_per_thread` times 8 texels, at the view's aspect, and at most a
  quarter of the view's pixels. With `jitter_projection` on, its rays move through nine places
  across a texel, one a frame, and a mesh that was seen stays drawn for nine frames, so thin
  gaps don't make meshes flicker.
- Each mesh is tested by its own bounds where it is placed. Meshes whose `cast_shadow` is
  `"double_sided"` or `"shadows_only"` and those with `skip_occlusion` are never hidden. A
  hidden mesh still casts its shadow unless its `cast_shadow` is `"off"`, and shadow maps and
  [reflection probes](#reflection-probes) draw every mesh.
- Hidden occluders (`visible` off in their tree) hide nothing.

| Field | Default | Meaning |
| --- | --- | --- |
| `shape` | `"quad"` | The occluder's shape: `"quad"` (`size`'s x and y, facing +Z), `"box"` (`size`), `"sphere"` (`radius`), `"polygon"` or `"array"` (as `occluder.bake` writes it) |
| `size` | `[1, 1, 1]` | `quad` and `box`: meters across, centered on the entity |
| `radius` | `1` | `sphere`: meters |
| `polygon` | `[]` | `polygon`: at least 3 points `[x, y]` in the entity's XY plane, in meters, triangulated |
| `vertices` | `[]` | `array`: points `[x, y, z]` in the entity's space |
| `indices` | `[]` | `array`: into `vertices`, every three a triangle |
| `bake_mask` | `0xFFFFFFFF` | `occluder.bake` takes the meshes whose `layers` share a bit with it |
| `bake_simplification_distance` | `0.1` | `occluder.bake` simplifies meshes until they would stray this many meters; `0` keeps them whole |

```json
"wall": {"components": {
  "Transform3D": {"position": [0, 2, 0]},
  "Model3D": {}, "BoxGeometry": {"size": [12, 4, 0.5]},
  "Occluder3D": {"shape": "box", "size": [11.8, 3.8, 0.3]}
}}
```

[`occluder.bake`](commands.md#occluderbake) makes an `"array"` occluder of the scene's meshes: every
visible `Model3D` on `bake_mask`, whose material isn't transparent, simplified with meshoptimizer to
`bake_simplification_distance`, its duplicate corners and triangles merged.
[`frame.capture`](commands.md#framecapture)'s `drawn` counts the meshes hidden as `occluded`.
[examples/occlusion-culling](../../examples/occlusion-culling/) hides three houses behind a wall.

### Gaussian splats

A `Splat3D` draws scenery captured from photos: a 3D Gaussian Splatting `.ply` file of small,
see-through 3D Gaussians, placed by the entity's `Transform3D` and blended over the opaque meshes
in the clustered renderer, nearest first, where no mesh is in front of them. It is a research
feature of SlashEngine's own, and only the software device draws it yet; see
[gaussian-splats.md](gaussian-splats.md) for how it draws and what it doesn't do.

| `Splat3D` field | Default | Meaning |
| --- | --- | --- |
| `splats` | `""` | Project path of the `.ply` file; `""` draws nothing |
| `sh_degree` | `3` | The most spherical harmonics degree its colors use, 0 to 3: 0 looks the same from every side, higher shines as the capture did |
| `opacity` | `1` | Times each splat's opacity, 0 to 1 |
| `layers` | `1` | Cameras whose `layer_filter` shares a bit see it |

[examples/gaussian-splats](../../examples/gaussian-splats/) puts a captured boulder behind a post.

### Checks

`scene validate` and exports report an entity with two primitive meshes (at
`/entities/<id>/components`), a `Model3D` with none (at its `Model3D`), a `TorusGeometry` whose
radii are equal, and a `mesh` that isn't a `.gltf`, `.glb`, `.obj` or `.fbx` file in the project,
doesn't load, or sits beside a primitive mesh (at its `mesh`), as drawing would, and [CSG
shapes](#csg-shapes) that can't be made, [grid maps](#grid-maps) whose cells can't be made, [path
followers](#paths) that can't follow, [`BakedLighting3D`s](#baked-lightmaps) whose `light_data`
doesn't load and [`VoxelLighting3D`s](#voxelgi) whose `data` doesn't load, and
[occluders](#occlusion-culling) whose `polygon` or `indices` can't make triangles (too few, an index
out of range, or a polygon that can't be triangulated), and [`Splat3D`s](#gaussian-splats) whose
`splats` isn't a `.ply` file of splats or whose `sh_degree` isn't 0 to 3. Exports check every
`.gltf`, `.glb`, `.obj` and `.fbx` file as `scene validate` does, and ship them with their `.bin`
buffers, `.mtl` libraries and images. `frame.summary` doesn't describe 3D meshes yet.

## Canonical form

Every scene has exactly one canonical text form, which `scene.save` and `slash-cli scene format`
write:

- Keys sorted alphabetically at every level.
- Two-space indent, one entity per block, short arrays of numbers on one line.
- Fields equal to their defaults removed, and entities with no components written as `{}`.
- Numbers normalized: `1` in a float field becomes `1.0`, `2.50` becomes `2.5`.
- A newline at the end of the file.

For example, this valid but non-canonical file:

```json
{"format":1,"entities":{"b":{"components":{"Transform2D":{"scale":[1,1],"position":[1,2.50]}}},"a":{}}}
```

formats to:

```json
{
  "entities": {
    "a": {},
    "b": {
      "components": {
        "Transform2D": {
          "position": [1.0, 2.5]
        }
      }
    }
  },
  "format": 1
}
```

`slash-cli scene format --check` prints `{"canonical":false}` and exits with 1 for a file that is
not canonical, which makes it usable as a CI or pre-commit check.

## Validation errors

`slash-cli scene validate` and `scene.open` report every error at once. Each error carries the
JSON Pointer of the bad value:

```json
{"errors":[{"message":"expected number, got string","path":"/entities/player/components/Transform2D/position/1"},{"message":"unknown property \"rotaton\"; did you mean \"rotation\"?","path":"/entities/player/components/Transform2D/rotaton"},{"message":"unknown property \"Transfrom3D\"; did you mean \"Transform3D\"?","path":"/entities/player/components/Transfrom3D"},{"message":"expected 1, got 2","path":"/format"}],"valid":false}
```

An invalid scene never loads partly: the open scene stays as it was.

## Editing scenes

- Agents should change scenes through commands (`entity.create`, `component.set`, `batch`, then
  `scene.save`) rather than editing the file. Commands are checked, undoable and return only what
  changed.
- When a scene is edited by hand, run `slash-cli scene validate` and then `slash-cli scene format`
  before committing it.
- Don't edit a scene file by hand while a server has it open: the server holds the scene in
  memory and its next `scene.save` overwrites the edit.

## Prefabs

A prefab is one entity's components in a `.prefab.json` file; for several entities, instance a scene
([instanced scenes](#instanced-scenes)). An entity that `"extends"` it starts with the prefab's
components, and its own fields override the prefab's. With `Health` as a game's component,
`prefabs/enemy.prefab.json`:

```json
{
  "components": {
    "Health": {
      "current": 50.0,
      "max": 50.0
    },
    "Transform2D": {
      "scale": [2.0, 2.0]
    }
  },
  "format": 1
}
```

and an entity in a scene:

```json
"enemy_01": {
  "components": {
    "Health": {
      "current": 20.0
    },
    "Transform2D": {
      "position": [200.0, 40.0]
    }
  },
  "extends": "prefabs/enemy.prefab.json"
}
```

`enemy_01` has `Health` with `current` 20 and `max` 50, and a `Transform2D` at `[200, 40]` with
the prefab's scale. A `null` component removes one the prefab has: `"Health": null` gives an
instance no `Health`. Changing the prefab file changes every instance, except for the fields an
instance overrides.

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `components` | No | Components keyed by type name, as in a scene entity |
| `extends` | No | Another prefab this one starts from, so prefabs can build on each other |

- Paths are relative to the project folder and use `/`, such as `"prefabs/enemy.prefab.json"`;
  they cannot leave the folder, contain `.` or `..` parts, or use a name Windows keeps for a
  device, such as `con` or `aux`.
- Saving writes only what differs from the prefab: a field equal to the prefab's value is left
  out, even when the prefab's value is not the default.
- A missing prefab, a prefab that extends itself through a chain, or a `null` that names a
  component the prefab lacks is a load error at the entity's `/extends` or component path.
- `slash-cli scene validate` and `scene format` accept `.prefab.json` files too. They read the
  prefabs a file extends from its project: the nearest folder above it with a `project.json`.
- Exports copy and validate every prefab with the scenes.
- `entity.create` with `"extends"` makes an instance and `prefab.save` writes an entity to a
  prefab file (see the [command reference](commands.md)).

## Instanced scenes

A scene can be instanced by other scenes: an entity that `"extends"` a `.scene.json` file
becomes the scene's root entity, and the scene's other entities come with it. A scene names its
root in `"root"`, which `scene.save` sets ([commands](commands.md#scenesave)).
`scenes/player.scene.json`:

```json
{
  "entities": {
    "gun": {
      "components": {
        "Transform2D": {
          "position": [8.0, 0.0]
        }
      }
    },
    "player": {
      "components": {
        "Transform2D": {
          "children": ["sprite", "gun"]
        }
      }
    },
    "sprite": {
      "components": {
        "Sprite2D": {
          "texture": "art/player.png"
        }
      }
    }
  },
  "format": 1,
  "root": "player"
}
```

and a level that instances it:

```json
"hero": {
  "components": {
    "Transform2D": {
      "position": [64.0, 32.0]
    }
  },
  "extends": "scenes/player.scene.json"
},
"hero/sprite": {
  "components": {
    "Sprite2D": {
      "flip_h": true
    }
  }
},
"hero/gun": null
```

`hero` has the player's components with its own position. The scene's other entities are
`hero/sprite` and `hero/gun`: the instance's ID, `/`, and their ID in the scene. References
inside the scene follow them, so `hero`'s `Transform2D` `children` are `hero/sprite` and
`hero/gun`, and a joint's `body_a` naming `sprite` names `hero/sprite`.

- An entry keyed with `/` holds only that entity's overrides, as an instance's own entry does,
  and `null` leaves the entity out. It cannot have `extends`: the instanced scene decides that.
  An entry for an entity no instanced scene brings is a load error that says why, unless it is
  a bone of a `Character2D`'s or `Creature2D`'s cut-out under an entity an instance brings
  (`hero/body_head` for `hero/body`), which is saved whole as other cut-out bones are. Such a
  bone is one that its owner's entry, or another of its bones', lists among its `Transform2D`
  `children`; any other `hero/body_...` entry is still an error.
- A scene can instance scenes in turn, so IDs nest: a gun scene instanced as `gun` in the player
  scene gives `hero/gun/muzzle`. Scenes that instance each other in a loop are a load error.
- Saving writes the instance's `extends` and overrides, an entry for each brought entity that
  differs from the scene, and `null` for each one destroyed.
- Changing the scene file changes every instance, keeping their overrides; entities added to the
  scene appear in each instance, and removed ones go.
- `entity.create` with `"extends"` makes an instance, and `entity.destroy` on an instance takes
  the entities it brought. A prefab file holds one entity, so it can extend another prefab but
  not a scene, and `prefab.save` refuses an instance of a scene.
- Only a scene with a `"root"` can be instanced. The root must be an entity of its own, not one
  an instanced scene brings.

## Textures

Fields that name a texture take a PNG, JPEG (`.jpg` or `.jpeg`), BMP or KTX2 file, a
[`.texture.json`](#procedural-textures) file the engine makes as it loads, or a texture gameplay
code [made](#made-textures-and-meshes) while the game runs. PNG, JPEG and
BMP files are RGBA8 texels. JPEG files, baseline or progressive, decode with stb_image's integer
decoder, so they give the same texels on every machine. A
KTX2 file holds texels the way GPUs take them: RGBA8 (Vulkan format 37 or 43), BC7 (145 or 146)
or ASTC 4x4 (157 or 158), in one 2D level that is not supercompressed; only the first mip level
is read. BC7 and ASTC take a byte a texel, a quarter of RGBA8's memory, in blocks of 4x4 texels,
so their sides are multiples of 4.

A device that samples a file's format gets its blocks as they are: BC7 on most desktop GPUs, and
ASTC on phones, Apple GPUs and browsers with `WEBGL_compressed_texture_astc`. Any other device
gets the texels decoded, exactly as the format specifies, so a texture looks the same everywhere;
the software device behind `frame.capture` always decodes. `perf.stats` counts each texture's
bytes in the form the device keeps it.

## Procedural textures

A `.texture.json` file is a texture made from settings as it loads: noise (`noise`), a gradient
one pixel high (`gradient_1d`) or a gradient filling it (`gradient_2d`). Any field that names a texture can name
one: a sprite, a tile set's atlas, a material's or style box's texture, a `Picture`, a
`Surface3D`'s maps and a terrain's textures. The pixels are the same on every machine,
so a game ships settings rather than images and [`texture.generate`](commands.md#texturegenerate)
measures them without drawing a frame. `slash-cli schema texture` prints the schema, and
`slash-cli scene validate` and `scene format` accept them; exports ship the file as it is.

```json
{
  "color_ramp": {
    "points": [
      {"color": [0.05, 0.2, 0.45, 1], "offset": 0},
      {"color": [0.3, 0.7, 0.9, 1], "offset": 1}
    ]
  },
  "format": 1,
  "height": 64,
  "noise": {"frequency": 0.08, "noise_type": "cellular", "seed": 3},
  "seamless": true,
  "type": "noise",
  "width": 64
}
```

Every key but `format` and `type` is optional, with a default.

| Key | Types | Default | Meaning |
| --- | --- | --- | --- |
| `format` | all | required | Format version. Must be `1` |
| `type` | all | required | `noise`, `gradient_1d` or `gradient_2d` (the old `NoiseTexture2D`, `GradientTexture1D` and `GradientTexture2D` still load) |
| `width`, `height` | all | `512` (noise), `256` x 1 (1D), `64` (2D) | Size in pixels, 1 to 16384; a 1D gradient is one pixel high |
| `noise` | noise | the default noise | The [noise](#noise) to draw |
| `invert` | noise | `false` | Light becomes dark and dark light |
| `in_3d_space` | noise | `false` | Sample 3D noise at z 0 rather than 2D noise |
| `seamless` | noise | `false` | Tile without seams: noise a skirt larger, its quarters swapped and the skirt blended over the seams |
| `seamless_blend_skirt` | noise | `0.1` | The share of the size blended across the seams, 0.05 to 1 |
| `normalize` | noise | `true` | Stretch the values over 0 to 255; off, -1 to 1 maps onto them |
| `color_ramp` | noise | none | A [gradient](#gradients) each pixel's brightness picks its color from; left out, gray |
| `as_normal_map` | noise | `false` | Turn the result into a tangent-space normal map, wrapping at the edges |
| `bump_strength` | noise | `8` | How steep the normal map's bumps are |
| `gradient` | 1D, 2D | black to white | The [gradient](#gradients) to fill with |
| `fill` | 2D | `linear` | `linear` along `fill_from` to `fill_to`, `radial` out from `fill_from`, or `square` out from it as squares |
| `fill_from`, `fill_to` | 2D | `[0, 0]`, `[1, 0]` | Where offsets 0 and 1 are, in UV (0 to 1 across the texture) |
| `repeat` | 2D | `none` | Past `fill_to`: `none` holds the last color, `repeat` starts again, `mirror` comes back |

Textures here are one level of 8 bits a
channel. An error names the bad value's JSON Pointer, and an unknown `type` lists the three.

### Noise

A noise object is Auburn's FastNoiseLite noise, with its enums in snake case. Gameplay code samples
the same noise with `procedural::Noise` (`slash/procedural/noise.hpp`): `get_noise_2d(x, y)`, about
-1 to 1.

| Key | Default | Values |
| --- | --- | --- |
| `noise_type` | `simplex_smooth` | `simplex`, `simplex_smooth`, `cellular`, `perlin`, `value_cubic`, `value` |
| `seed` | `0` | Any integer |
| `frequency` | `0.01` | Higher is busier |
| `offset` | `[0, 0, 0]` | Added to every point before sampling |
| `fractal_type` | `fbm` | `none`, `fbm`, `ridged`, `ping_pong` |
| `fractal_octaves` | `5` | 1 to 16 layers |
| `fractal_lacunarity`, `fractal_gain` | `2`, `0.5` | Each layer's frequency and strength against the last |
| `fractal_weighted_strength`, `fractal_ping_pong_strength` | `0`, `2` | The weighted and ping-pong fractals' strengths |
| `cellular_distance_function` | `euclidean` | `euclidean`, `euclidean_squared`, `manhattan`, `hybrid` |
| `cellular_return_type` | `distance` | `cell_value`, `distance`, `distance2`, `distance2_add`, `distance2_sub`, `distance2_mul`, `distance2_div` |
| `cellular_jitter` | `1` | How far cell points stray from the grid |
| `domain_warp_enabled` | `false` | Warp each point before sampling |
| `domain_warp_type` | `simplex` | `simplex`, `simplex_reduced`, `basic_grid` |
| `domain_warp_amplitude`, `domain_warp_frequency` | `30`, `0.05` | How far and how busily it warps |
| `domain_warp_fractal_type` | `progressive` | `none`, `progressive`, `independent` |
| `domain_warp_fractal_octaves`, `domain_warp_fractal_lacunarity`, `domain_warp_fractal_gain` | `5`, `6`, `0.5` | As the noise's fractal |

### Gradients

A gradient object is colors at offsets from 0 to 1. Colors are sRGB
`[r, g, b]` or `[r, g, b, a]`, each 0 to 1.

| Key | Default | Meaning |
| --- | --- | --- |
| `points` | black at 0, white at 1 | `{"offset", "color"}` objects, sorted by offset as they load |
| `interpolation_mode` | `linear` | `linear`, `constant` (each color until the next point) or `cubic` |
| `interpolation_color_space` | `srgb` | `srgb`, `linear_srgb` or `oklab`, the space colors blend in |

Before the first point and after the last, the gradient holds their colors.

### Texture graphs

A `.texture.json` file of `"type": "graph"` is a texture made by a node graph, in the spirit of
Substance Designer, Unreal's Texture Graph and Houdini's COPs. Each node is one op over a whole
image (`width` by `height`, up to 4096), and named `outputs` pick the nodes the graph makes. A
texture field takes the first output, or another by name after `::`
(`"textures/wall.texture.json::normal"`). Graphs bake in a compute pass on the GPU devices
(Vulkan, Metal and WebGPU) and with the CPU twin everywhere else (`render::run_texture_graph`).
The software device always uses the twin, and a test holds every device to it, so the pixels are
the same either way.

```json
{
  "format": 1,
  "type": "graph",
  "width": 64,
  "height": 32,
  "parameters": {"across": "=rows / 2", "mortar": 0.08, "rows": 4},
  "nodes": {
    "bricks": {"op": "bricks", "across": "$across", "down": "$rows", "mortar": "$mortar"},
    "grain": {"op": "noise", "noise": {"noise_type": "cellular", "frequency": 0.12}},
    "height": {"op": "blend", "base": "bricks", "layer": "grain", "mode": "multiply"},
    "normal": {"op": "normal_from_height", "height": "height", "strength": 4}
  },
  "outputs": [{"name": "albedo", "node": "height"}, {"name": "normal", "node": "normal"}]
}
```

- **Parameters** are numbers, lists of numbers (colors and points) or `=` expressions over the
  other parameters. Any setting reads one as `"$name"` or computes an expression with `"=..."`.
  `texture.generate`'s `parameters` overrides them for one call.
- **`extends`** names another graph, by its project path, that this one is a JSON Merge Patch over. A variant usually
  changes only its `parameters`, and it reloads when the graph it extends changes.
- **`tiling`** (default `true`) makes filters, warps and seamless noise wrap across the edges,
  so the texture repeats without seams.
- **Outputs** are `color` (the node's RGBA) or `gray` (its red in every channel).
- **`expect`** holds ranges the outputs should keep, which
  [`texture.check`](commands.md#texturecheck) checks: keys are `"<output>.<measure>"`, each a
  `[min, max]` range from 0 to 1 for `value`, `r`, `g`, `b`, `a`, `low`, `high` and `contrast`,
  or `true` or `false` for `tiles`.

| Ops | What they make |
| --- | --- |
| `constant`, `noise`, `gradient`, `shape`, `bricks`, `checker`, `waves`, `image` | Generators: a color, FastNoiseLite noise (with domain warp and `seamless`), a `gradient_2d` gradient, shapes and bricks in cells, bands, an image file (`path`) or a [text stamp](#text-stamps) (`text`) |
| `levels`, `invert`, `clamp`, `gradient_map`, `hsv`, `grayscale`, `threshold`, `posterize`, `swizzle`, `remap` | Color and value adjustments |
| `blur`, `sharpen`, `warp`, `transform`, `edge_detect` | Filters and moves |
| `normal_from_height`, `ao_from_height`, `curvature_from_height` | Maps from a height's red |
| `blend`, `math`, `merge` | Blend modes with a mask, per-channel math, channels packed as an ORM or mask texture |

`slash-cli schema texture` lists each op's settings with their defaults. `scene validate` reports
each mistake at its JSON Pointer with a "did you mean". A node no output reaches is left out, and
nodes share slots once nothing later reads them.

### Layer stacks

A `.paint.json` file of `"type": "paint"` is a model's or a sprite's texturing as layers, bottom
to top, in the spirit of Substance Painter's layer stacks. Each layer is a material (flat values,
a texture graph, decals, strokes) laid over the channels below it through a mask: the model's
[mesh maps](commands.md#modelbake_maps) over thresholds (curvature for worn edges, ambient
occlusion for dirt, the world normal for dust), part and material names, noise in the model's
space, a graph, and strokes along points. A stack compiles to a texture graph whose images are
the mesh maps and the masks worked out on the CPU, so it bakes as graphs do: in compute on the GPU
devices and with the CPU twin elsewhere. [`paint.bake`](commands.md#paintbake) writes its
textures and a material, [`paint.edit`](commands.md#paintedit) changes it by layer name and
[`paint.preview`](commands.md#paintpreview) draws it, and [`paint.draft`](commands.md#paintdraft)
has a model write one from a brief.

```json
{
  "format": 1,
  "type": "paint",
  "model": "props/chest.obj",
  "size": 1024,
  "parameters": {"wear": 0.5},
  "layers": [
    {"name": "wood", "fill": {"albedo": [0.45, 0.3, 0.18], "roughness": 0.7}},
    {"name": "iron", "fill": {"albedo": [0.3, 0.3, 0.32], "metallic": 1, "roughness": 0.4},
     "mask": {"part": "bands"}},
    {"name": "worn", "fill": {"albedo": [0.7, 0.7, 0.72], "roughness": 0.25},
     "mask": [{"part": "bands"}, {"map": "curvature", "above": "=0.75 - wear * 0.2",
                                 "breakup": {"amount": 0.1, "scale": 12}}]}
  ]
}
```

| Field | Type | Meaning |
| --- | --- | --- |
| `model` | string | The model it paints; its first mesh's texture coordinates place the texels |
| `high` | string | A detailed model the mesh maps bake from, as `model.bake_maps`'s `high` |
| `sprite` | string | An image it paints instead of a model, with `normal_map` (its normal map) and `edge_width` (default 4 pixels) |
| `size` | integer or `[w, h]` | The textures' size (default 1024, or the sprite's); mesh maps need a square |
| `maps` | object | `rays`, `distances` and `padding` for the mesh map bake |
| `extends` | string | A stack this one changes, by project path, or a smart material the engine ships (`builtin:paint/worn_painted_metal`, `rusty_iron`, `mossy_stone`, `dusty_wood`, `scuffed_plastic`) |
| `parameters` | object | Numbers, colors or `=` expressions, read by any setting as `"$name"` or `"=..."` |
| `base` | object | The channels under the first layer, by name (default: the sprite's colors, or mid gray) |
| `layers` | array | The layers, bottom to top |
| `outputs` | array | The textures to bake (default: `albedo`, `orm` on a model, `normal`, and `height` and `emission` when a layer paints them) |
| `height_normal` | number | How strongly painted height bends the normal (default 2) |
| `material` | string | The `.standard_material.json` `paint.bake` writes (default: next to the stack) |
| `seed` | integer | Added to every noise's seed: the same stack, worn anew (default 0) |
| `variants` | object | Stacks [`paint.bake`](commands.md#paintbake) draws from this one: `count`, `seed`, and `ranges`, parameters by name each `[low, high]` (numbers, or two colors) |
| `damage` | object | Wear from damage: `profile` (a [`.damage.json`](#damage-profiles) file, made when missing), `parameter` (default `wear`) and `states`, each `below` (a share of health) and the parameter's `value` (default `[{below 0.66, value 0.5}, {below 0.33, value 1}]`); `paint.bake` bakes a look per state and points the profile's states at them |
| `expect` | object | Ranges for [`texture.check`](commands.md#texturecheck): `"<output>.<measure>"` or `"mask.<layer>"` (the mask's mean) |

Channels are `albedo`, `roughness`, `metallic`, `ao`, `height`, `normal` and `emission`; outputs
add `orm` (ambient occlusion, roughness and metallic in red, green and blue).

A layer has a `name` (unique), and any of:

- **`fill`**: values by channel, each a number, a color or a parameter.
- **`graph`**: a texture graph (a path or a document) whose outputs named after channels fill
  them, with `parameters` and `repeat` (how many times it tiles across the texture).
- **`decals`**: images projected onto the model, each with `image` or `text`, `at`,
  `direction`, `up`, `size`, `depth` and `rotation`; on a sprite, `at` is in pixels. `text` is a
  [text stamp](#text-stamps).
- **`strokes`**: `points` (in the model's units, or a sprite's pixels) with `size`, `hardness`
  and `erase`, painted into the mask.
- **`mask`**: one term or a list of them. A term reads a `map` (`ao`, `curvature`, `thickness`,
  `sky`, `height`, `world_normal` and `position` with an `axis`, `noise` with `scale`, `seed` and
  `octaves`, `facing`, `streaks`, or `alpha`), a `part` or `material` name, a `point`, a `group`
  of terms, or a `graph` output, then shapes it with
  `range`, `above`, `below`, `softness`, `breakup` (`amount`, `scale`, `seed`) and `invert`. Each
  term after the first joins the ones before it by its `op`: `multiply` (default), `add`,
  `subtract`, `max` or `min`.
- **`blend`** (a mode, or modes by channel), **`opacity`**, **`channels`** (the ones it paints)
  and **`enabled`**.
- **`weather`**: in place of the above, ages what's below (see [Weathering](#weathering)).

The newer terms:

- `facing` is how far a face turns toward `direction` (default up): 1 facing it, 0.5 side on, 0
  turned away.
- `streaks` are runs along `direction` (default down) on the faces that stand, none on faces
  turned along it: noise `length` times longer than wide (default 8), with `scale`, `seed` and
  `octaves`.
- `point` is 1 at a place, falling smoothly to 0 at `radius` (default a tenth of the model's
  size): a name (a part's center, or a node's origin in the model's rest pose) or `[x, y, z]`
  (a sprite's `[x, y]` pixel). A name that isn't there names the nearest.
- `group` is a list of terms joined as a mask of its own, read as one term, so `op` can join
  whole masks.

On a sprite, `direction`'s y runs up the screen.

Fill wins over a graph or decals for the same channel. With `extends`, objects merge as a JSON
Merge Patch and layers merge by name: a layer of the same name is changed in place and the others
go on top. On a sprite, `curvature` is the outline's edge (1 at the edge, 0.5 `edge_width` pixels
in), `alpha` is its alpha, and `ao`, `sky` and `thickness` read 1.

#### Weathering

A layer with `weather` stands for four layers, each a material under a mask grown by its amount
times `age`, kept inside the layer's own `mask` and `opacity`; at age 0 none shows:

| Field | Default | Meaning |
| --- | --- | --- |
| `age` | 0.5 | 0 new to 1 old; a number, `"$name"` or `"=..."` |
| `rain` | 1 | Dark streaks down the faces that stand, along `gravity`, under open sky |
| `rust` | 0 | Rust on the edges and in the crevices, with runs below |
| `dust` | 1 | Dust on the faces turned up, under open sky, more on the side the `wind` comes from |
| `moss` | 0 | Moss in the shade and on the tops, in patches |
| `gravity` | `[0, -1, 0]` | The way rain runs |
| `wind` | | The way the wind blows, as `[x, y, z]` |

Each part's mask is the layer's name and the part's, so `paint.bake` returns `rain.rain`,
`rain.dust` and so on for a layer named `rain`, and `expect` can hold them.
[examples/weathering](../../examples/weathering/) ages a market stall.

#### Text stamps

A decal's or an `image` node's `text` draws words with the project's fonts, shaped by HarfBuzz,
so any script and a translated string draw as well:

| Field | Default | Meaning |
| --- | --- | --- |
| `text` | | What it says; a line break starts a line |
| `font` | the engine's | A font file, project path |
| `size` | 48 | The font's size in pixels |
| `color` | white | RGB or RGBA, 0 to 1 |
| `at` | `[0.5, 0.5]` | `image` node: its center, 0 to 1 across and down |
| `language` | | BCP 47; picks fonts and glyphs |

A decal's image is the words' own box; an `image` node's is the graph's size, clear round the
words.

## Scatter rules

A `.scatter.json` file says what to place over terrains, meshes, tile maps and areas and how
thickly, a layer at a time, as Unreal's PCG graphs do. [`scatter.run`](commands.md#scatterrun)
places what it asks for; the same rules over the same ground place the same things on every machine,
since places come from a seeded random number generator (PCG32) and the module builds with no fused
multiply-adds. `slash-cli schema scatter` prints the schema, and `scene validate` and `scene format`
take the files. Scatter rules are a game's source: what they placed is saved in its scenes, and
exports leave the rules out.

```json
{
  "format": 1,
  "seed": 3,
  "layers": [
    {"name": "trees", "mesh": "models/tree.model.json", "as": "multimesh",
     "on": ["ground", "hill"], "density": 0.15, "spacing": 1.2, "slope": [0, 20],
     "noise": {"frequency": 0.15}, "noise_range": [-0.1, 1],
     "rotate_random": 1, "scale_random": 0.25},
    {"name": "rocks", "prefab": "props/rock.prefab.json", "on": ["ground"], "count": 10,
     "spacing": 1, "avoid": ["trees"], "rotate_random": 1, "scale_random": 0.3}
  ]
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `space` | `"3d"` | `"3d"` places `Transform3D`s, `"2d"` places `Transform2D`s |
| `seed` | `0` | Seed of the random places; each layer draws from its own stream |
| `layers` | required | What to scatter, in order: later layers can avoid earlier ones |

Each layer:

| Field | Default | Meaning |
| --- | --- | --- |
| `name` | required | Up to 32 letters, digits, `_` and `-`; names the entities it makes |
| `mesh` | | The model each place draws (3D) |
| `prefab` | | The `.prefab.json` each place's entity extends, its `Transform3D` or `Transform2D` set to the place |
| `as` | `"entities"` | An entity a place, or `"multimesh"`: one [`ModelInstances3D`](#multimeshinstance3d) drawing `mesh` at every place (3D) |
| `on` | | IDs of the entities to scatter over, with those under them: in 3D their geometry as navigation bakes read it (meshes, CSG, terrains, grid maps, static bodies' shapes); in 2D `TileLayer2D`s' cells, each its rectangle. Without, the `area` itself, on y = 0 in 3D |
| `area` | | `[min x, min z, max x, max z]` in 3D, `[min x, min y, max x, max y]` in 2D, in world space: only within it |
| `tiles` | | 2D: only cells whose legend key or tile is one of these |
| `count` | | How many places |
| `density` | | Places per square unit of ground within the area (meter in 3D, pixel in 2D) |
| `spacing` | `0` | Least distance across the ground between two places of the layer, and from those of the layers it avoids |
| `avoid` | | Earlier layers whose places keep `spacing` away |
| `slope` | `[0, 90]` | 3D: `[min, max]` degrees of the ground's slope from flat |
| `height` | | 3D: `[min, max]` world height of the ground |
| `noise` | | [Noise settings](#noise), sampled at (x, z) in 3D or (x, y) in 2D |
| `noise_range` | `[0, 1]` | Only where the noise, about -1 to 1, is within this |
| `align_to_normal` | `false` | 3D: stand along the ground's normal; else upright |
| `rotate_random` | `0` | Turn about the up axis by up to this many half turns either way: `1` is any heading |
| `tilt_random` | `0` | 3D: tilt by up to this many half turns either way |
| `scale` | `1` | Uniform scale |
| `scale_random` | `0` | Add up to this much to the scale either way |
| `offset` | `0` | Move along the up axis by this much; negative sinks it |

Give `mesh` or `prefab`, and `count` or `density`, one of each; and `on`, `area` or both. A layer
picks a triangle of its ground by area, then a point in it, and keeps it when it is in the area, on
a slope and at a height in range, where the noise is in range and `spacing` from every place kept
before; kept places turn and scale by the layer's rotation and scale settings. It stops at the count
wanted or after 30 tries a place, so rules that leave too little room place fewer, and `scatter.run`
says which rules threw tries away. [examples/scatter-rules](../../examples/scatter-rules/) grows a
forest over a field and a hill.

## Procedural graphs

A `.pcg.json` file is a graph of steps over points, after Unreal's PCG graphs,
that [`pcg.run`](commands.md#pcgrun) follows to fill a world with what every other tool makes:
samplers make points, modifiers keep, thin, move and turn them, and spawners place things at
them: prefabs, meshes, foliage, routes, and any command that places something (creatures,
characters, vehicles, lights, wind, physics fields, fluids, water, effects, destructible props).
Every random choice hashes the graph's seed, the node's index and the point's own seed, so a
graph over the same world makes the same points on every machine. `slash-cli schema pcg` prints
the schema, and `scene validate` and `scene format` take the files. Graphs are a game's source:
what they made is saved in its scenes, and exports leave them out.

```json
{
  "format": 1,
  "seed": 7,
  "budget": {"points": 5000, "entities": 400},
  "nodes": [
    {"name": "ground", "op": "surface", "on": ["valley"], "density": 0.4, "slope": [0, 25]},
    {"name": "meadow", "op": "filter", "from": ["ground"],
     "noise": {"frequency": 0.05}, "noise_range": [0, 1]},
    {"name": "grass", "op": "foliage", "from": ["meadow"], "type": "plants/grass.foliage.json"},
    {"name": "clear", "op": "difference", "from": ["ground"], "story": ["place/farm"],
     "distance": 12},
    {"name": "herd", "op": "prune", "from": ["clear"], "spacing": 6},
    {"name": "deer", "op": "command", "from": ["herd"], "keep": 0.3,
     "command": "creature.place",
     "params": {"recipe": "fauna/deer.creature.json", "id": "$id", "at": "$local",
                "yaw": "$yaw", "parent": "$parent"},
     "expect": {"min": 3, "reachable": true}}
  ]
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `description` | | What the graph makes, for whoever reads it |
| `space` | `"3d"` | `"3d"` makes `Transform3D`s, `"2d"` makes `Transform2D`s |
| `seed` | `0` | Seed of every random choice |
| `budget` | | `points`: the most any node may hold; `entities`: the most the spawners may make in all (a `foliage`, `multimesh` or `route` node makes one). `pcg.run` refuses a graph over it and `pcg.check` reports it |
| `nodes` | required | The steps, in order: a node reads only nodes before it |

Every node has a `name` (up to 32 letters, digits, `_` and `-`, naming the entities it makes),
an `op`, and, unless it is a sampler, `from`: the earlier nodes whose points it takes, one after
another. `description` notes what it is for and `expect` what [`pcg.check`](commands.md#pcgcheck)
holds its points to: `min` and `max` counts, `density` (`[min, max]` points per square unit of
`expect`'s `area`, else of their bounds) and `reachable` (every point walkable from `pcg.check`'s
`reach_from` by the navigation map). A point has a place, a turn, a scale, a density (0 to 1),
the ground's normal under it and a seed of its own. Distances between points are measured across
the ground: x and z in 3D, x and y in 2D. Each op takes only its own fields:

| Op | Fields | Points |
| --- | --- | --- |
| `surface` | `on`, `area`, `tiles`, `count` or `density`, `spacing`, `slope`, `height` | Over the ground, as a [scatter layer](#scatter-rules) picks them: the geometry of `on` and what is under it in 3D, `TileLayer2D` cells in 2D (only those `tiles` name), else the `area` itself |
| `grid` | `area`, `spacing`, `jitter`, `on`, `tiles` | A grid over `area`, centered in it, each point moved by up to `jitter` (0 to 1) times `spacing` either way; with `on`, dropped onto the highest ground under it (3D) or kept over a cell (2D), and left out where there is none |
| `points` | `points` | Those listed, `[x, y, z]` (`[x, y]` in 2D) in world space |
| `path` | `path`, `spacing`, `side` | Every `spacing` along a `Spline3D`'s or `Spline2D`'s curve, turned to face along it, moved `side` to its right |
| `entities` | `ids`, `with`, `story` | At these entities, those with all the `with` components, and those whose `StoryRef` names one of the `story` entries (storyboard places such as `"place/harbor"`), turned as they are |
| `filter` | `slope`, `height`, `noise` and `noise_range`, `density_range`, `keep`, `limit`, `area` | Those on a slope, at a height, where the noise is, with a density in range and within the area; `keep` keeps that share at random; `limit` the first so many |
| `density` | `noise`, `noise_range`, `multiply` | All, each density set from the noise at it, mapped from `noise_range` (default `[-1, 1]`) to 0..1, or multiplied by it |
| `prune` | `spacing` | Those `spacing` apart, the densest kept first (ties in order), back in their order |
| `difference` | `to`, `targets`, `story`, `distance` | Those at least `distance` from every point of the `to` nodes, the `targets` entities and the `story` places |
| `near` | `to`, `targets`, `story`, `range` | Those whose nearest of the same is within `range` `[min, max]` |
| `transform` | `offset`, `offset_up`, `rotation_degrees`, `rotate_random`, `tilt_random`, `scale`, `scale_random`, `align_to_normal` | All, moved by `offset` in the world and `offset_up` along each one's up, stood along the ground's normal with `align_to_normal` (3D), turned by `rotation_degrees` and up to `rotate_random` half turns about up (`tilt_random` about the others), their scale times `scale` plus up to `scale_random` either way |
| `merge` | | All of them |
| `spawn` | `prefab`, `components`, `keep` | An entity a point, `<into>_<node>_<n>`, extending `prefab` with `components` over it, its transform the point's |
| `multimesh` | `mesh`, `keep` | One [`ModelInstances3D`](#multimeshinstance3d) `<into>_<node>` drawing `mesh` at every point (3D) |
| `foliage` | `type`, `keep` | One `Foliage3D` or `Foliage2D` `<into>_<node>` holding an instance of the [foliage type](#foliage) at every point |
| `command` | `command`, `params`, `keep` | Calls the command once a point with `params`, which may use the point's `$` names below |
| `route` | `closed`, `components`, `keep` | One `Spline3D` or `Spline2D` `<into>_<node>` through the points, from the first to the nearest not yet visited each time, for vehicles, followers or NPC routes |

A spawner's `keep` keeps that share of its points at random first. In `command` params and
`spawn` and `route` components, a string that is one of these names becomes the point's value:
`$position` (world), `$local` (in `into`'s space, for a `parent`), `$rotation` (Euler angles, or
the 2D rotation), `$yaw` (radians about up, or the 2D rotation), `$scale`, `$density`, `$index`
(from 1), `$seed`, `$id` (`<into>_<node>_<n>`), `$parent` (`into`) and `$node`; and
`{"$pick": [a, b, c]}` becomes one of them, chosen by the point's seed. Validation finds names
that aren't IDs or are used twice, `from` and `to` naming no earlier node, samplers given `from`
and other ops given none, fields the op doesn't take, what an op needs and lacks, ranges out of
order, 3D-only fields in 2D and noise settings, each at its JSON Pointer.
[examples/procedural-worlds](../../examples/procedural-worlds/) fills a valley and a 2D island.

## Made textures and meshes

Gameplay code can make textures and meshes while a game runs. Each is an asset named `made:` and a
name of letters, digits and `_-./`, such as `made:minimap`, which any field that names a texture
or a model can name: a `Sprite2D`'s `texture`, a `Picture`, a `Surface3D`'s maps, a
`Model3D`'s `mesh` or a particle emitter's.

- `procedural::make_texture(world, "minimap", image)` (`slash/procedural/texture.hpp`) makes a
  texture of RGBA8 pixels; `procedural::make_image` gives a `.texture.json` texture's pixels for
  it, with settings the code chose.
- `scene3d::SurfaceTool` (`slash/scene3d/surface_tool.hpp`) takes `set_color`,
  `set_normal`, `set_tangent`, `set_uv`, `set_uv2` and `set_smooth_group` before each
  `add_vertex`, `add_index`, `index`, `deindex`, `generate_normals` and `generate_tangents`
  (MikkTSpace, as models' importers), then `commit` adds the surface, with its `set_material`, to
  a `scene3d::Model`. Triangles' front faces wind clockwise. `scene3d::make_mesh(world, "ground",
  model)` makes the model an asset.

Making one again with the same name changes it in place, and renderers draw the new one. Made
assets stay until the code drops them (`asset::Assets::drop`). Until it is made, a sprite or mesh
naming one draws nothing and logs no warning (`frame.summary` lists it as
what can't draw); `scene validate` and exports don't look for them, since only the
running game has them. `asset.list` lists them, and [`texture.generate`](commands.md#texturegenerate)
and [`model.inspect`](commands.md#modelinspect) read them in a running game.

## Sprite frames

A `.frames.json` file holds named flipbook animations. An entity with `Flipbook2D` plays one of
them on its `Sprite2D`, adding a `Sprite2D` if it has none: each tick the `animated_sprite_2d`
system moves the animation on and sets the sprite's `texture`, `hframes`, `vframes` and `frame`.
`slash-cli schema frames` prints the schema, and `slash-cli scene validate` and `scene format`
accept `.frames.json` files. [`sprite.sheet`](commands.md#spritesheet) writes one animation's
atlas and entry, from listed frames, a sliced sheet or frames generated from a reference, and
[`sprite.check`](commands.md#spritecheck) measures how well each frame follows the last.

```json
{
  "animations": {
    "idle": {
      "fps": 2,
      "frames": ["sprites/idle_0.png", "sprites/idle_1.png"]
    },
    "jump": {
      "fps": 10,
      "frames": [2, 3],
      "hframes": 4,
      "loop": false,
      "texture": "sprites/hero.png"
    },
    "walk": {
      "fps": 8,
      "hframes": 4,
      "texture": "sprites/hero.png"
    }
  },
  "format": 1
}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `animations` | Yes | Animations keyed by name |
| `animations/<name>/frames` | No | The frames in order. Each is a texture path (the whole image) or a frame number in the animation's sheet, counted along rows from 0. Left out, every frame of the sheet in order, which may then have at most 65536 frames |
| `animations/<name>/texture` | No | The sprite sheet that frame numbers pick from |
| `animations/<name>/hframes`, `vframes` | No | Columns and rows of frames in the sheet, 1 to 16384 (default 1) |
| `animations/<name>/fps` | No | Frames per second, 0 or more (default 5) |
| `animations/<name>/durations` | No | How long each frame shows, in frames at `fps` (each `1` by default, more than 0): one per frame, in order |
| `animations/<name>/loop` | No | Start again after the last frame (default `true`) |

- A frame changes every `1 / (fps * speed_scale)` seconds of game time, so animations play at
  the same speed at any tick rate. A negative `speed_scale` plays backwards.
- An animation that doesn't loop stops on its last frame (its first, when playing backwards),
  sets `playing` to `false` and emits an `animation_finished` event with
  `{"animation": "<name>"}`, which `events.subscribe` can wait for.
- A frame number needs the animation's `texture`, and must be inside its sheet. An animation
  needs `frames`, or a `texture` to play every frame of.
- An unknown `animation` name logs one warning, with the closest name ("did you mean"), and the
  sprite keeps its last frame.
- Files reload when they change, like every asset.

## Materials

A `.material.json` file colors each pixel of a sprite, written as a node graph, or as a game's own
[shader](#shaders) in HLSL. `Sprite2D`'s `material` names the file and `material_params` sets its
params, so one material serves many sprites. `slash-cli schema material` prints the schema,
`slash-cli scene validate` and `scene format` accept `.material.json` files, and the
[`material.eval`](commands.md#materialeval) command returns the colors a material draws.
[examples/materials](../../examples/materials/) has three.

```json
{
  "color": {"op": "vec4", "args": [
    {"op": "mix", "args": ["base.rgb", "flash_color.rgb", "flash"]}, "base.a"]},
  "format": 1,
  "nodes": {
    "base": {"op": "mul", "args": [{"op": "texture", "args": ["texture", "uv"]}, "color"]}
  },
  "params": {
    "flash": {"type": "float", "value": 0, "min": 0, "max": 1},
    "flash_color": {"type": "color", "value": [1, 1, 1, 1]}
  }
}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `color` | No | The pixel's color, a vec4 from 0 to 1. Left out, the texture times the vertex color, as a sprite with no material draws |
| `nodes` | No | Named nodes, `{"op": ..., "args": [...]}`, for values used more than once: each is computed once |
| `params` | No | Values sprites set through `material_params`, by name |
| `params/<name>/type` | Yes | `float`, `vec2`, `vec3`, `vec4`, `color` (a vec4; `[r, g, b]` means alpha 1) or `texture` |
| `params/<name>/value` | No | The default: a number, an array of numbers, or a texture path (`""` samples white). Left out, 0, or white for colors and textures |
| `params/<name>/min`, `max` | No | Numbers: the range every component must be in |
| `params/<name>/repeat` | No | Textures: tile past the edges instead of stretching them (default `false`) |
| `params/<name>/filter` | No | Textures: `inherit` (the sprite's filter, the default), `linear` or `nearest` |
| `params/<name>/doc` | No | What the param does, for whoever sets it |
| `blend` | No | How the color combines with what is under it: `mix` (default), `add`, `sub`, `mul` or `premul_alpha` |
| `light_mode` | No | How [2D lights](#2d-lights) shade it: `normal` (default), `unshaded` (lights and `AmbientTint2D` leave it alone) or `light_only` (visible only where lights reach) |
| `shader` | No | A game's own shader instead of `color` and `nodes`: an `.hlsl` file's project path (see [Shaders](#shaders)), or a `.texture.json` graph worked out as it draws (see [Live texture graphs](#live-texture-graphs)) |
| `compiled` | No | The shader compiled for each backend. Exports write it; never written by hand |

An arg is a number, an array of 2 to 4 numbers, a node written in place, or a name: a node in
`nodes`, a param, or an input. A name can pick components after a dot, from `xyzw` or `rgba`:
`"base.rgb"`, `"uv.yx"`, `"color.aaaa"`. Names of nodes and params use lowercase letters, digits
and `_`, don't start with a digit, and can't be an input's.

| Input | Type | Shader name | Value |
| --- | --- | --- | --- |
| `uv` | vec2 | `UV` | The texture coordinate, from 0 to 1 across the sprite's frame |
| `color` | vec4 | `COLOR` | The vertex color: the sprite's `tint` |
| `texture` | texture | `TEXTURE` | The sprite's texture, for the `texture` op |
| `texture_pixel_size` | vec2 | `TEXTURE_PIXEL_SIZE` | One over the texture's width and height |
| `fragcoord` | vec2 | `FRAGCOORD.xy` | The pixel's position in the target, in pixels from the top left |
| `time` | float | `TIME` | Seconds of game time, wrapping every hour |

Ops work on each component, as in shaders. Args of one op have one size, and a float stands in
for any size: `["uv", 2]` doubles both components. Each op's result has the size of its args
unless the table says otherwise.

| Ops | Args | Result |
| --- | --- | --- |
| `add`, `sub`, `mul`, `div`, `min`, `max` | a, b | |
| `mod` | a, b | `a - b * floor(a / b)`, as GLSL's `mod` |
| `pow` | a, b | `a` to the power `b`; a negative `a` gives 0 |
| `step` | edge, x | 1 where `x >= edge`, else 0 |
| `abs`, `sign`, `floor`, `ceil`, `fract`, `sqrt`, `exp`, `log` | a | |
| `round` | a | `floor(a + 0.5)` |
| `sin`, `cos`, `tan`, `asin`, `acos` | a | In radians |
| `atan` | y_over_x, or y, x | With two args, the angle of (x, y), as `atan2` |
| `saturate`, `one_minus`, `negate` | a | Clamped to 0 to 1; `1 - a`; `-a` |
| `mix` | a, b, t | `a + (b - a) * t` |
| `clamp` | x, min, max | |
| `smoothstep` | edge0, edge1, x | 0 below `edge0`, 1 above `edge1`, smooth between |
| `dot`, `distance` | a, b | A float; both args the same size |
| `length` | a | A float |
| `normalize` | a | `a` with length 1; zero stays zero |
| `vec2`, `vec3`, `vec4` | floats and vectors | A vector made of the args' components in order, as `vec4(rgb, 1)`; one float fills every component |
| `texture` | texture, uv | The vec4 color of `texture` (the input) or a texture param at `uv` |
| `rgb_to_hsv`, `hsv_to_rgb` | a vec3 | The color as hue, saturation and value, each from 0 to 1, or back |

- The color is clamped to 0 to 1 before blending, and NaN draws as 0.
- A material runs on the GPU as one program of at most 64 instructions (most ops take one; a
  `vecN` takes one per arg) and 32 constants (each different number, number param and the time
  take one), with 28 values alive at once and 3 texture params besides the sprite's texture. It has at most 64 nodes, nested in place at most
  16 deep. A graph past a limit fails with what to change.
- Mistakes fail when the file loads, each with the JSON Pointer of the bad value and the closest
  name: an unknown op, name or param, args of the wrong size or number, a cycle between nodes, a
  value outside its param's range. A sprite whose material fails to load, or whose
  `material_params` name a param the material doesn't have or give a bad value, is left out
  with one warning in the log.
- `material.eval` computes colors on the CPU the way the GPU does, so an agent checks a material
  without a screenshot.
- Material files reload when they change, like every asset, and exports check and ship them.

### Shaders

For what a graph can't say, `shader` names a game's own shader: an `.hlsl` file with a
`fragment()` function, a `vertex()` function or both in HLSL. The functions take nothing and
return nothing; they read and write shader built-ins, which are globals, and the material's
params, by name. Helper functions, loops and `discard` are plain HLSL.
[examples/custom-shaders](../../examples/custom-shaders/) has a dissolve and a flag that sways.

```hlsl
// shaders/dissolve.hlsl, with params amount (float) and edge_color (color).
void fragment() {
    float n = texture(noise_map, UV).r;
    if (n < amount) {
        discard;
    }
    COLOR.rgb = lerp(edge_color.rgb, COLOR.rgb, smoothstep(amount, amount + 0.1, n));
}
```

```json
{
  "format": 1,
  "params": {
    "amount": {"max": 1, "min": 0, "type": "float", "value": 0},
    "edge_color": {"type": "color", "value": [1, 0.5, 0, 1]},
    "noise_map": {"repeat": true, "type": "texture", "value": "noise.png"}
  },
  "shader": "shaders/dissolve.hlsl"
}
```

| Built-in | Type | In | Value |
| --- | --- | --- | --- |
| `VERTEX` | float2 | both | The vertex position in the canvas, in pixels; `vertex()` can move it |
| `UV` | float2 | both | The texture coordinate, from 0 to 1 across the sprite's frame |
| `COLOR` | float4 | both | In `vertex()`, the vertex color (the sprite's `modulate`); in `fragment()`, the texture times it, and what the pixel draws |
| `TIME` | float | both | Seconds of game time, wrapping every hour |
| `WIND` | float2 | both | The wind at the node in the world, in pixels per second, from the world's [`WindSource2D`s](#wind) |
| `TEXTURE` | texture | both | The sprite's texture |
| `TEXTURE_PIXEL_SIZE` | float2 | both | One over the texture's width and height |
| `FRAGCOORD` | float4 | `fragment()` | The pixel's center in the target, in pixels from the top left (`xy`); `z` is 0 and `w` 1 |
| `NORMAL_MAP` | float3 | `fragment()` | The sprite's `normal_texture` texel (green up), or `(0.5, 0.5, 1)`, which lights shade with |
| `SPECULAR_SHININESS` | float4 | `fragment()` | The specular color and shininess lights use: the sprite's `specular_texture` texel times its specular color |

- `texture(t, uv)` samples `TEXTURE` or a texture param, with the texture's filter and repeat;
  `PI`, `TAU` and `E` are defined.
- Params are globals of their type: a `float` param is a `float`, `vec2` a `float2`, `vec3` a
  `float3`, `vec4` and `color` a `float4`, and `texture` a texture. A shader takes at most 30
  number params (`WIND` and the time take the last two constants) and 3 textures. Names HLSL or the code
  around the shader uses (keywords, types, intrinsic functions such as `length`, and the code's
  own globals) are refused with the param's path.
- A `vertex()` that moves `VERTEX`, `UV` or `COLOR` moves or recolors the corners, and
  `fragment()` gets those, interpolated. Lights shade the color `fragment()` leaves, as the
  material's `light_mode` says; writing `NORMAL_MAP` or `SPECULAR_SHININESS` makes lights use
  them even when the sprite has no normal or specular texture.
- `slash-cli` and `slash-mcp` compile shaders with glslang, SPIRV-Cross and Tint when they first
  draw, for Vulkan, Metal, Direct3D 12, OpenGL ES, WebGL 2 and WebGPU, and the CPU, which the software device
  ([`frame.capture`](commands.md#framecapture)) and `material.eval` run. Games can't compile
  shaders, so `slash-cli export` writes each material's shader, compiled for the platform, into
  the staged material file as `compiled`, and leaves the `.hlsl` files out.
- A mistake is reported with the shader file and line, as
  `shaders/dissolve.hlsl:4: 'amout' : unknown variable`: by `slash-cli scene validate` on the
  material (at `/shader`), by exports, by `material.eval`, and in the log for a sprite whose
  shader doesn't compile, which is left out. Shader files reload when they change.
- `material.eval` runs `fragment()` alone, with derivatives (`ddx`, `ddy`, `fwidth`) of 0, and a
  discarded pixel comes back as `[0, 0, 0, 0]`. Functions such as `sin` and `pow` run with the C
  library on the CPU, which can differ from a GPU's in the last bits.
- Not yet: passing a texture to a function of your own (sample it in `fragment()` instead).

#### Live texture graphs

`shader` can name a [texture graph](#texture-graphs) (a `.texture.json` file of `"type": "graph"`)
in place of an `.hlsl` file: the graph is worked out per pixel as the material draws instead of
baked, so its parameters can move every frame. `procedural::texture_graph_shader` writes it as a
shader with a function per pass (each a copy of `shaders/texture_graph_ops.hlsl` with its op,
size and inputs fixed), and it compiles, exports and reloads as any shader does.

```json
{
  "format": 1,
  "params": {"glow": {"type": "color", "value": [1, 0.45, 0.1, 1]}},
  "shader": "textures/lava.texture.json"
}
```

- A material param named as one of the graph's parameters, with as many numbers, moves it: set
  it with `material_params` or animate it as any param. A graph parameter named `time` follows
  `TIME` (seconds) unless the material has a `time` param, so `"offset": ["=time * 3", 0, 0]`
  makes noise flow.
- Each setting a moved parameter reaches must follow it in a straight line (`"=speed * 4"`, not
  `"=speed * speed"`), and moving it must not change which nodes run; the material reports the
  parameter otherwise.
- `canvas_item`: `COLOR` is the first output times what the sprite draws (its texture and
  `modulate`), so draw it over a white texture of the size wanted, such as a graph of one
  `constant` node. `spatial`: outputs named `albedo` (or `color`), `normal`, `roughness`,
  `metallic`, `ao`, `emission` and `alpha` set `ALBEDO` (made linear), `NORMAL_MAP`,
  `ROUGHNESS`, `METALLIC`, `AO`, `EMISSION` (made linear) and `ALPHA`, and `orm` sets `AO`,
  `ROUGHNESS` and `METALLIC` from red, green and blue; others are left out. Compositor effects
  can't use one.
- Each output is filtered as a texture of the graph's `width` and `height`, clamped to 0-1 a
  texel, so at texel centers it draws what the graph bakes to.
- Every pixel drawn works its nodes out again, and each node pixel the nodes before it at each
  pixel its op reads, so blurs and ambient occlusion multiply: an output may cost at most 2048
  node pixels a pixel (four texels filtered). `image` nodes can't be live; bake those graphs.
- The shader holds only the kinds of noise, fractal and domain warp the graph's `noise` nodes
  use (all of them where a parameter moves a kind), and the compiler folds its fixed settings
  and drops the code they rule out before writing each backend's code, so drivers compile it in
  seconds. Compiling one takes the tools a few seconds more than an `.hlsl` shader.

#### Spatial shaders

A material with `"shader_type": "spatial"` is a spatial shader: its shader's
`vertex()` moves a mesh's corners and its `fragment()` gives the mesh's surface, which the
engine's 3D lighting then lights as it lights a `Surface3D`, with every light, shadow,
reflection, the sky, fog, SSAO, SSR and the rest. A `Model3D` draws one through its
`material`.
[examples/spatial-shaders](../../examples/spatial-shaders/) has a crystal, a fence and a glass
ball.

```hlsl
// shaders/crystal.hlsl, with params tint and glow (colors) and speed (float).
void fragment() {
    ALBEDO = tint.rgb;
    ROUGHNESS = 0.15;
    float rim = pow(1.0 - saturate(dot(NORMAL, VIEW)), 2.0);
    EMISSION = glow.rgb * rim * (0.5 + 0.5 * sin(TIME * speed));
}
```

```json
{
  "format": 1,
  "params": {
    "glow": {"type": "color", "value": [0.4, 0.8, 1.0]},
    "speed": {"type": "float", "value": 3.0},
    "tint": {"type": "color", "value": [0.3, 0.2, 0.8]}
  },
  "render_mode": ["cull_disabled"],
  "shader": "shaders/crystal.hlsl",
  "shader_type": "spatial"
}
```

`render_mode` is a line of modes: one of `blend_mix` (the default), `blend_add`,
`blend_sub` and `blend_mul`, which blend a transparent mesh; one of `cull_back` (the default),
`cull_front` and `cull_disabled`; and `unshaded`, `fog_disabled`, `shadows_disabled` and
`world_vertex_coords`, which gives `vertex()` its corner in the world rather than in the mesh's
own space. A spatial material has no `blend` or `light_mode`.

```hlsl
// shaders/sway.hlsl: the top of a fence leans in the wind, and its shadow with it.
void vertex() {
    VERTEX.x += sin(TIME * 2.0 + NODE_POSITION_WORLD.x) * 0.1 * max(VERTEX.y, 0.0);
}
```

In `fragment()`:

| Built-in | Type | Value |
| --- | --- | --- |
| `ALBEDO` | float3 | Out: the base color, linear; `(1, 1, 1)` |
| `ALPHA` | float | Out: the opacity. Writing it makes the mesh transparent, blended by the blend mode; `1` |
| `ALPHA_SCISSOR_THRESHOLD` | float | Out: writing it cuts the mesh out where `ALPHA` is under it instead of blending |
| `METALLIC` | float | Out; `0` |
| `ROUGHNESS` | float | Out; `1` |
| `SPECULAR` | float | Out: the reflection at facing angles; `0.5` |
| `EMISSION` | float3 | Out: light the surface gives off, linear, added after lighting; `(0, 0, 0)` |
| `AO` | float | Out: ambient occlusion, which darkens ambient light; `1` |
| `AO_LIGHT_AFFECT` | float | Out: how much `AO` darkens direct light too; `0` |
| `NORMAL_MAP` | float3 | Out: a tangent-space normal map texel (green up), which bends the normal; `(0.5, 0.5, 1)` |
| `NORMAL_MAP_DEPTH` | float | Out: how far `NORMAL_MAP` bends it; `1` |
| `NORMAL` | float3 | In and out: the surface's normal in view space, facing the camera on back faces |
| `TANGENT`, `BINORMAL` | float3 | The surface's tangent and binormal in view space |
| `VERTEX` | float3 | The pixel's position in view space |
| `VIEW` | float3 | The direction from the pixel to the camera, in view space |
| `UV`, `UV2` | float2 | The mesh's texture coordinates |
| `COLOR` | float4 | The mesh's vertex color |
| `FRAGCOORD` | float4 | The pixel's center in the target, in pixels from the top left (`xy`), and its depth (`z`) |
| `SCREEN_UV` | float2 | `FRAGCOORD.xy` over `VIEWPORT_SIZE`, from 0 to 1 across the frame |
| `FRONT_FACING` | bool | Whether the camera sees the triangle's front |
| `TIME` | float | Seconds of game time, wrapping every hour |
| `WIND` | float3 | The wind at the mesh's origin in the world, in meters per second, from the world's [`WindSource3D`s](#wind) |
| `MODEL_MATRIX`, `VIEW_MATRIX`, `INV_VIEW_MATRIX`, `PROJECTION_MATRIX`, `INV_PROJECTION_MATRIX`, `MODELVIEW_MATRIX` | float4x4 | The mesh's place in the world, the world to view space, and view space to clip space, and back, and the mesh to view space |
| `MODEL_NORMAL_MATRIX`, `MODELVIEW_NORMAL_MATRIX` | float3x3 | What turns the mesh's normals into the world's and into view space |
| `CAMERA_POSITION_WORLD`, `CAMERA_DIRECTION_WORLD` | float3 | Where the camera is and the way it looks, in the world |
| `NODE_POSITION_WORLD`, `NODE_POSITION_VIEW` | float3 | The mesh's origin in the world and in view space |
| `VIEWPORT_SIZE` | float2 | The size of what the frame draws, in pixels |

In `vertex()`, which runs once a corner:

| Built-in | Type | Value |
| --- | --- | --- |
| `VERTEX` | float3 | In and out: the corner, in the mesh's space (in the world's with `world_vertex_coords`) |
| `NORMAL`, `TANGENT`, `BINORMAL` | float3 | In and out: its normal, tangent and binormal, in the same space |
| `UV`, `UV2` | float2 | In and out: its texture coordinates, which `fragment()` then reads |
| `COLOR` | float4 | In and out: its vertex color |
| `TIME`, `WIND`, the matrices, `CAMERA_*`, `NODE_*` and `VIEWPORT_SIZE` | | As in `fragment()` |

`texture()` works in `vertex()` too, reading the texture's largest level.

A `light()`, lights the surface in place of the engine's light model: it runs once for each light
that reaches the pixel, adding what that light gives to `DIFFUSE_LIGHT` and `SPECULAR_LIGHT`. The
engine then multiplies `DIFFUSE_LIGHT` by `ALBEDO` and by 1 minus `METALLIC`, and adds the ambient
light, reflections and `EMISSION`, which `light()` doesn't change. A light the shader adds nothing
for leaves the surface dark but for those.
[examples/custom-lighting-3d](../../examples/custom-lighting-3d/) cel-shades a ball.

```hlsl
// shaders/toon.hlsl, with params tint (a color) and steps (a float).
void fragment() {
    ALBEDO = tint.rgb;
}

void light() {
    float lit = saturate(dot(NORMAL, LIGHT)) * ATTENUATION;
    DIFFUSE_LIGHT += floor(lit * steps + 0.5) / steps * LIGHT_COLOR / PI;
}
```

In `light()`:

| Built-in | Type | Value |
| --- | --- | --- |
| `DIFFUSE_LIGHT`, `SPECULAR_LIGHT` | float3 | In and out: the light summed over the lights before this one; `(0, 0, 0)` at the first |
| `ALPHA` | float | In and out: the opacity `fragment()` gave, which a transparent mesh draws with |
| `LIGHT` | float3 | The direction from the pixel to the light, in view space |
| `LIGHT_COLOR` | float3 | The light's color times its energy times pi, linear |
| `LIGHT_IS_DIRECTIONAL` | bool | Whether it is a `SunLight3D` |
| `ATTENUATION` | float | How much of it reaches the pixel: its fade with distance and a spot light's cone, times its shadow |
| `SPECULAR_AMOUNT` | float | The light's `light_specular`, doubled for omni and spot lights |
| `NORMAL` | float3 | The surface's normal in view space, after `NORMAL_MAP` and decals |
| `VIEW` | float3 | The direction from the pixel to the camera, in view space |
| `ALBEDO`, `METALLIC`, `ROUGHNESS` | | The surface `fragment()` gave, after decals |
| `BACKLIGHT` | float3 | `(0, 0, 0)` |
| `UV`, `UV2`, `FRAGCOORD`, `SCREEN_UV`, `TIME`, the matrices and `VIEWPORT_SIZE` | | As in `fragment()` |

Globals `fragment()` sets keep their values in `light()`. `discard` in `light()` drops the
pixel. `DIFFUSE_LIGHT`, `LIGHT` and the rest of `light()`'s own built-ins are refused in
`fragment()` and `vertex()`.

- Params are globals as in canvas shaders. A spatial shader takes up to 5 textures, and a texture
  param with `"source_color": true` holds sRGB colors that `texture()` makes linear. A `color`
  param's value is made linear before the shader reads it. The names `mesh.hlsl` and its wrappers
  declare are refused with the param's path, as `albedo_texture` is.
- The shader is compiled into each of the mesh shader's fragment stages: the compatibility
  renderer's, the clustered renderer's, and the prepasses that draw normals for SSAO and SSR and
  motion for TAA and FSR 2, so `NORMAL_MAP`, `ROUGHNESS` and cut-outs show in them too.
  `frame.capture` draws it on the CPU, where derivatives (`ddx`, `ddy`, `fwidth`) work as on a
  GPU.
- `vertex()` is compiled into the mesh shader's vertex stage, the motion prepass's (which runs
  it again with the mesh's place and `TIME` of the frame before, so TAA and FSR 2 see what it
  moves) and the shadow pass's, so a mesh's shadow moves with it. Shadow passes see the light's
  view and projection in `VIEW_MATRIX` and `PROJECTION_MATRIX`.
- A mesh whose material's shader writes `ALPHA` draws after the opaque ones, farthest first, and
  casts no shadow; one that writes `ALPHA_SCISSOR_THRESHOLD` runs its `fragment()` in the shadow
  pass too and casts only what it keeps.
- `light()` runs in the compatibility and the clustered renderer color stages, for every light,
  the clustered ones included; the prepasses and shadow passes don't light anything, so they
  leave it out. On the CPU, `frame.capture` runs it once a pixel and light, where `ddx` and
  `ddy` give 0.

#### Compositor shaders and pipeline files

A material with `"shader_type": "compositor"` is a screen pass: its `fragment()` or `compute()`
runs once a pixel over the 3D world drawn so far and writes the world's new color. Defining both
`fragment()` and `compute()` in one shader is an error. A `.pipeline.json` file
(`$cli schema pipeline`) lists such effects and the passes it turns off;
a `Environment3D`'s `compositor` names one, and a current `Camera3D`'s `compositor` takes its
place. [examples/compositor-effects](../../examples/compositor-effects/) inks outlines and
grades a scene.

```json
{
  "effects": [
    {"effect_callback_type": "post_opaque", "material": "fx/outline.material.json",
     "name": "outline", "needs_normal_roughness": true},
    {"material": "fx/grade.material.json", "material_params": {"vignette": 2.5},
     "name": "grade", "code": "pulse"}
  ],
  "passes": {"glow": false, "ssao": false}
}
```

```hlsl
// shaders/grade.hlsl, with params tint (a color) and vignette (a float).
void fragment() {
    float2 from_center = SCREEN_UV - 0.5;
    COLOR.rgb *= tint.rgb * saturate(1.0 - vignette * dot(from_center, from_center));
}
```

An effect's fields:

| Field | Default | Value |
| --- | --- | --- |
| `name` | | Unique in the file |
| `kind` | `"screen"` | `"screen"` (compositor fragment pass) or `"mesh_pass"` (layer-filtered 3D mesh pass) |
| `material` | | For `"screen"`: a `.material.json` file with `"shader_type": "compositor"`. For `"mesh_pass"`: optional override material (`.standard_material.json` or spatial `.material.json`); leave empty to keep each mesh's own material |
| `material_params` | `{}` | Its params' values over the material's |
| `effect_callback_type` | `"post_transparent"` | Where it draws: `pre_opaque` before the opaque meshes and sky; `post_opaque` after the opaque meshes and subsurface scattering and before the sky; `post_sky` and `pre_transparent`, in that order, after the sky; `post_transparent` after the blended meshes, before TAA, FSR2/FSR3 and post-processing; `post_upscale` after temporal upscaling at the clustered renderer's output size in linear HDR before depth of field, motion blur, glow and tonemapping (with `depth_texture()` returning `0.0` and `normal_roughness_texture()` returning `(0, 0, 1, 1)`); `post_tonemap` after tonemapping at the same output size in LDR before 2D canvas drawing and spatial upscaling (same depth and normal fallbacks). `"mesh_pass"` supports the five depth-bearing points (`pre_opaque` through `post_transparent`) and rejects `post_upscale` and `post_tonemap` |
| `needs_normal_roughness` | `false` | Screen passes only: draws the prepass, so `normal_roughness_texture` reads the meshes' normals and roughness |
| `inputs` | `{}` | Screen passes only: maps material texture parameter names to named textures declared in the file's root `textures` array |
| `outputs` | `["screen"]` | For `"screen"`: 1 to 4 output targets (`"screen"` or declared texture names) matching the shader's `COLOR`..`COLOR3` outputs; all outputs in one effect must share compatible dimensions. For `"mesh_pass"`: optional single entry (`"screen"` or a declared scene-space texture; must match full scene resolution when `depth_test` or `depth_write` is `true`) |
| `layer_mask` | `1048575` | Mesh passes only: bitmask (`1..1048575`) selecting which `Model3D` (and other 3D renderable) layers draw |
| `queue` | `"opaque"` | Mesh passes only: `"opaque"`, `"transparent"`, or `"all"` (filtered against each mesh's original material transparency before `override_material` is applied) |
| `clear_output` | `false` | Mesh passes only: clears the target to `clear_color` before drawing (first write to a non-history transient texture always clears) |
| `clear_color` | `[0, 0, 0, 0]` | Mesh passes only: RGBA clear color used when `clear_output` is `true` or on a transient target's first write |
| `depth_test` | `true` | Mesh passes only: enables depth testing (if `false` while `depth_write` is `true`, overwrites depth unconditionally) |
| `depth_write` | `true` | Mesh passes only: enables depth writes (depth-writing passes are kept even when writing only to an unread transient texture) |
| `depth_compare` | `"less"` | Mesh passes only: standard camera-distance comparison (`never`, `less`, `less_equal`, `equal`, `greater_equal`, `greater`, `not_equal`, `always`), mapped internally to reversed-Z |
| `override_cull` | | Mesh passes only: optional cull mode override (`"back"`, `"front"`, or `"disabled"`) |
| `enabled` | `true` | Whether it draws |
| `code` | `""` | A C++ callback the game's code registers with `scene3d::add_compositor_code(name, fn)` (`slash/scene3d/pipeline.hpp`) in its `SLASH_GAME_MODULE` function: run each frame before the effect draws, with the world and the effect to change (its params, `enabled` and the rest) |

Root `textures` declares up to 16 named compositor textures that effects read via `inputs` and
write via `outputs`:

| Field | Default | Value |
| --- | --- | --- |
| `name` | | Unique in the file, and not `"screen"` |
| `format` | `"rgba16f"` | One of `rgba16f`, `rgba8`, `rg16f`, `r16f`, `r8` |
| `size_space` | `"scene"` | `scene` (clustered render size) or `output` (display size) when scaled |
| `filter` | `"linear"` | Clamp-to-edge sampling filter: `linear` or `nearest` |
| `scale` | `1.0` | Resolution scale in `(0, 1]`; mutually exclusive with `width`/`height` |
| `width`, `height` | | Explicit fixed dimensions (`1..8192`), specified together |
| `history` | `false` | Double-buffered per render target across frames; zero-initialized on creation, resize, or format change, and may be read before write or read and written by the same effect |

`passes` turns off what the environment and project.json would draw, by name: `ssao`, `ssr`,
`glow`, `adjustments`, `subsurface`, `volumetric_fog`, `sdfgi`, `dof`, `auto_exposure`, `taa`,
`decals`, `fog`, `mesh_blend`, `shadows`, `sky`, `probes`, `ray_tracing`, `motion_blur` and
`scaling`. `true`, or leaving one out, leaves it to them. The renderer reads the file before it
gathers sky data, lights' shadows, decals, fog volumes, ray tracing, motion blur, scaling and
reflection probes and keeps TAA's or motion blur's previous transforms, so with `shadows`, `sky`,
`probes`, `ray_tracing`, `motion_blur`, `scaling`, `decals`, `volumetric_fog` or `taa` off that
work is skipped (other enabled passes still keep previous transforms when needed); decal problems,
such as a missing texture or an atlas overflow, aren't reported while `decals` is off, nor fog
volume problems while `volumetric_fog` is, nor sky texture problems while `sky` is (unless
`Environment3D` radiance still reads the sky).
`apply_pipeline_passes` then runs again after the project's settings as the final say for every
pass. Reflection probes' captures are copied from the frame before that, so they leave out decals,
shadows, sky, volumetric fog and ray tracing a pipeline turns off too.

#### Ordering built-in render passes

Use `order` to request a relative order. For example, the
[motion blur scene](../../examples/motion-blur/) can build the glow pyramid from the
sharp signs before the camera blurs them.

```json
{"order": ["glow", "motion_blur"]}
```

Omitting `order` or supplying `[]` keeps the default sequence. The renderer chooses the earliest
stage in the default sequence whenever several stages are ready. Each name can occur once.
Naming a pass leaves its enable switch alone. The loader checks dependencies even for disabled
or unavailable stages. For example, `["opaque", "ssao"]` fails at `/order/1` because opaque
shading consumes the occlusion result. The camera's file takes precedence over the environment's
file, including its order.

| Default sequence | Constraints |
| --- | --- |
| `shadows`, `volumetric_fog`, `prepass`, `ssao`, `ray_tracing`, `sdfgi` | Fog follows shadows. The last three consume prepass data. The shadow and prepass sequences can interleave. |
| `ssr`, `opaque`, `subsurface`, `mesh_blend`, `sky`, `transparent` | Reflections need the lighting inputs above. Subsurface scattering and mesh blending may swap places between opaque shading and sky. |
| `taa`, `scaling` | These follow transparency. Scaling here means temporal upscaling. |
| `dof`, `motion_blur`, `auto_exposure`, `glow`, `tonemap` | The first four may change order if exposure precedes glow. Tonemapping comes last. |

`prepass`, `opaque`, `transparent` and `tonemap` mark boundaries and have no on/off switch.
Four switches have no independent stage. Mesh shading applies `decals` and `fog`, final color
processing applies `adjustments`, and `probes` controls captures prepared before the frame.
The `ray_tracing` stage covers ray effects within a raster frame. Path tracing has its own path.
Compatibility and OpenGL use the supported subset of stages. Unsupported stages remain inactive.

In a compositor shader's `fragment()` or `compute()`:

| Built-in | Type | Value |
| --- | --- | --- |
| `COLOR` | float4 | In and out: initialized to the active screen color at `SCREEN_UV` (linear HDR before tonemap, LDR at `post_tonemap`; bilinearly sampled when the target size differs from the screen size) and written to `SV_Target0` / `compositor_out0` (`outputs[0]`) |
| `COLOR1`..`COLOR3` | float4 | Optional extra outputs (`SV_Target1`..`SV_Target3` / `compositor_out1`..`compositor_out3`), initialized to `(0, 0, 0, 0)`; referencing `COLORn` selects `n + 1` outputs |
| `PIXEL` | uint2 | `compute()` only: integer texel coordinates `(x, y)` (`SV_DispatchThreadID.xy`) |
| `TARGET_SIZE` | uint2 | `compute()` only: active output target width and height in pixels |
| `FRAGCOORD` | float4 | The pixel's center, in pixels from the top left of the active output target |
| `SCREEN_UV` | float2 | From 0 to 1 across the active output target |
| `SCREEN_PIXEL_SIZE` | float2 | One over the active output target's width and height |
| `TIME` | float | Seconds of game time |
| `PROJECTION_MATRIX`, `INV_PROJECTION_MATRIX`, `VIEW_MATRIX`, `INV_VIEW_MATRIX` | float4x4 | The camera's, as in spatial shaders |
| `screen_texture(uv)` | float4 | The world as drawn so far, filtered linearly |
| `depth_texture(uv)` | float | The nearest pixel's reversed depth, 1 near and 0 at the far plane (0 before the meshes draw) |
| `normal_roughness_texture(uv)` | float4 | The decoded view-space normal and the roughness, or `(0, 0, 1, 1)` without `needs_normal_roughness` |

- `compute()` shaders dispatch `[numthreads(8, 8, 1)]` with one writer per texel (bounds-checked
  to `TARGET_SIZE`) and reject `groupshared`, memory/control barriers (`GroupMemoryBarrier*`,
  `AllMemoryBarrier*`, `DeviceMemoryBarrier*`), `Interlocked*` atomics, `discard`/`clip`, and
  fragment derivatives (`ddx`, `ddy`, `fwidth`).
- Compute effects run on software (`ShaderVm` `GLCompute`), Vulkan, Metal, Direct3D 12, and
  WebGPU (merging consecutive independent compute passes into one compute pass encoder).
  `Rgba16f` transients keep a storage-write usage bit in `FrameGraph` pooling so they never alias
  render-target-only transients; non-`Rgba16f` targets and `post_tonemap` stage through an
  `Rgba16f` storage transient followed by a fullscreen copy pass. OpenGL accepts compute
  compositor shaders and skips drawing them with a warning.

- Effects draw in both the clustered and compatibility renderers (including OpenGL 3.3 / OpenGL ES
  3.0 / WebGL 2 for fragment effects, with neutral `(0, 0, 1, 1)` normals because compatibility has
  no normal/roughness prepass; compute effects run in compatibility on software, Vulkan, Metal,
  Direct3D 12, and WebGPU, and are skipped with a warning on OpenGL). Reflection probes' captures
  and path-traced frames draw none. A frame draws up to 16.
- Effects run through one per-frame `FrameGraph` across all seven callback points on the
  software, GPU (Vulkan, Metal, Direct3D 12) and WebGPU devices, aliasing non-overlapping
  transient textures and culling passes that write only unread transients. Passes that write
  `"screen"` snapshot the active screen into a transient copy and preserve pixels on `discard`;
  non-screen targets clear to `(0, 0, 0, 0)` before rendering.
- In execution order among enabled effects, a non-history texture cannot be read before it is
  written or be both read and written by the same effect; history textures can.
- A compositor material takes up to 4 texture params; its params are globals as in canvas
  shaders. Validating, formatting and exporting take `.pipeline.json` files, and a scene's
  problems name the `compositor` field whose file, effect or material can't draw.

## Animations

A `.anim.json` file holds keyframe animations by name. An entity's `Animator` names the file (or a
[model](#skeletons-and-model-animations), to play its animations as they are) in `library` and plays
one of them: each tick the `animation_player` system moves `time` on, sets every field the
animation's value tracks name on the entity's own components (adding a component it lacks), and
emits the events its event tracks name. A track with a `target` acts on another entity instead, the
one the player's `targets` maps that name to. A node track moves a node or bone of the model the
entity's `Model3D` draws, rotation and scale tracks move a `Node3D` or a `Skeleton3D` bone (see
[node tracks](#node-tracks)). `slash-cli schema animation` prints the schema, `slash-cli scene
validate` and `scene format` accept `.anim.json` files, and the
[`animation.eval`](commands.md#animationeval) command returns the values an animation sets.
[examples/keyframe-animation](../../examples/keyframe-animation/) has two. Bezier tracks, animation
tracks, camera cuts and markers make [cinematics](#cinematics).

```json
{
  "animations": {
    "walk": {
      "length": 0.5,
      "loop": "linear",
      "tracks": [
        {"interpolation": "cubic", "path": "Sprite2D/offset/y",
         "keys": [{"time": 0, "value": 0}, {"time": 0.25, "value": -4}]},
        {"path": "Sprite2D/frame",
         "keys": [{"time": 0, "value": 0}, {"time": 0.25, "value": 1}]},
        {"event": "footstep",
         "keys": [{"time": 0, "data": {"foot": "left"}}, {"time": 0.25, "data": {"foot": "right"}}]},
        {"target": "sword", "path": "Transform2D/rotation",
         "keys": [{"time": 0, "value": 0}, {"time": 0.25, "value": 0.3}]}
      ]
    }
  },
  "format": 1
}
```

and the entity that plays it, whose child `sword` the last track turns:

```json
"hero": {
  "components": {
    "Animator": {"animation": "walk", "library": "anim/hero.anim.json",
                        "targets": {"sword": "sword"}},
    "Transform2D": {"children": ["sword"]}
  }
}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `animations` | Yes | Animations by name |
| `animations/<name>/from` | No | A model's animation it plays on the nodes of the model the entity's `Model3D` draws: `{"model": "models/hero.glb", "animation": "Walk"}` ([model animations](#skeletons-and-model-animations)) |
| `animations/<name>/length` | Unless `from` | Seconds, more than 0. Left out, the length of the model's animation it comes from |
| `animations/<name>/loop` | No | What happens at the end: `none` stops there, `linear` starts over, `pingpong` turns round. Left out, the model animation's (`linear` if it loops), else `none` |
| `animations/<name>/speed` | No | With `from`: how fast the model's animation plays, more than 0 and up to 10 (default 1); a left-out `length` is the model animation's divided by it |
| `animations/<name>/layers` | No | With `from`: up to 16 [animation layers](#animation-layers) of bone changes over the model's animation, applied in order |
| `animations/<name>/tracks` | Unless `from` | Value tracks, event tracks and node tracks, and [cinematics](#cinematics)' bezier, animation and audio tracks |
| `animations/<name>/markers` | No | Named times in seconds: `{"close_up": 4}`. [`animation.seek`](commands.md#animationseek) takes them |
| `tracks/<n>/type` | No | What it does: `value`, `bezier`, `event`, `node`, `animation` or `audio`. Left out, a track with `path` is a value track, with `event` an event track and with `node` a node track; bezier, animation and audio tracks say so |
| `tracks/<n>/path` | One of these | A value or bezier track: the field it sets, as a component, a field and optionally a part of the field |
| `tracks/<n>/event` | One of these | An event track: the event kind it emits |
| `tracks/<n>/node` | One of these | A [node track](#node-tracks): the node of the drawn model it moves |
| `tracks/<n>/property` | Node tracks | What it moves: `position`, `rotation` (Euler angles in radians, as `Transform3D`'s) or `scale` |
| `tracks/<n>/target` | No | The entity it acts on: a name the `Animator`'s `targets` maps to an entity. Left out, the player's own entity |
| `tracks/<n>/keys` | Yes | At least one key, in time order, each later than the one before and no later than the length |
| `keys/<n>/time` | Yes | Seconds from the start |
| `keys/<n>/value` | Value, bezier and node tracks | A value the field takes; for a bezier track, a number; for a node track, `[x, y, z]` |
| `keys/<n>/data` | No | Event tracks: the event's data, any JSON |
| `keys/<n>/in`, `keys/<n>/out` | No | Bezier tracks: the key's handles, `[seconds, value]` from the key; `in`'s seconds 0 or less, `out`'s 0 or more. Left out, `[0, 0]` |
| `keys/<n>/animation` | Animation tracks | The animation the target's player plays from this key, or `"[stop]"` to stop it |
| `keys/<n>/stream` | Audio tracks | The project path of the sound the target's player plays from this key: a `.wav`, `.ogg`, `.mp3` or `.audio.json` file |
| `keys/<n>/start_offset`, `keys/<n>/end_offset` | No | Audio tracks: seconds cut from the sound's start and end. Left out, 0 |
| `tracks/<n>/use_blend` | No | Audio tracks: in an [animation tree](#animation-trees), whether the sound's volume follows how much its animation counts in the blend (default `true`) |
| `keys/<n>/transition` | No | Easing on the way to the next key: 1 (default) is linear, above 1 eases in, between 0 and 1 eases out, below 0 eases in and out, 0 holds the value until the next key |
| `tracks/<n>/interpolation` | No | Value tracks: `linear` (default), `nearest` (each key's value until the next), `cubic` (a smooth curve through the keys), or `linear_angle` and `cubic_angle`, which turn the short way round, for rotations in radians. Node tracks: `linear` or `nearest` |
| `tracks/<n>/update` | No | Value tracks: `continuous` sets the value every tick, `discrete` sets a key's value when playback reaches it. `auto` (default) is continuous for float fields and discrete for others: integers, strings, booleans and entity references |
| `tracks/<n>/loop_wrap` | No | Value and node tracks in a looping animation: before the first key and after the last, move between the last key and the first across the loop's end (default `true`); `false` holds them |

A path's part picks one number out of a vector or color field, by `x`, `y`, `z` or `w`, `r`, `g`,
`b` or `a`, or by index (`Sprite2D/modulate/a`, `Transform2D/position/y`), or a field of a struct
field. Values are absolute: a track on `Transform2D/position` places the entity, so animate
`Sprite2D/offset` to move a sprite around its entity instead.

- Playback passes the keys after where it was, up to and including where it gets to: at 60 ticks
  a second, a key at 0.25 seconds is passed on the 15th tick. When playback starts at the start
  of an animation, a key there is passed too. Event keys emit their event then, with the ID of
  the entity the track acts on and the key's `data`, and discrete tracks set their key's value.
- The names in `targets` are entity references, so they follow the entities when a scene is
  instanced: a hero scene whose player targets `sword` targets `knight/sword` in the knight
  instance. Two tracks may set one path on different targets. A target missing from `targets`,
  `null` or naming a destroyed entity logs one warning, and its tracks don't play.
- An animation that doesn't loop stops at its end (at the start when playing backwards), sets
  `playing` to `false` and emits `animation_finished` with `{"animation": "<name>"}`. Playing it
  again from there starts it over. A linear loop passes keys at both its end and its start as it
  wraps; a pingpong loop passes a key at each end once and flips `backwards`. Whole loops in a
  single tick pass no keys.
- Fields a new animation doesn't set keep their last values.
- Given the components, mistakes fail with the JSON Pointer of the bad value: keys out of order
  or past the length, an unknown component or field (with "did you mean"), a part a field doesn't
  have, a key value the field doesn't take, a string or boolean on a continuous track, two
  tracks on one path, or an event kind the engine uses itself (`command`, `entity.*`).
  `slash-cli scene validate` and exports check all of these, and in a scene or prefab, that
  each `Animator`'s library loads and has its `animation` (with "did you mean"), that
  each animation `from` a model names one the model has, and that its `targets` name every target
  its tracks use. A player whose file, animation or track can't
  be used logs one warning and plays what it can.
- Animation files reload when they change, like every asset, and exports check and ship them.

### Animation layers

An animation that comes `from` a model's animation can change it with `layers`, as a creature
recipe's [`motion`](#creatures) changes a creature's, so an agent tunes a character's, a
creature's or any rigged model's animation without keys: each layer's bones are turned and timed
over the model's own keys, and the result plays wherever the animation does (`Animator`,
`AnimationGraph`, `skeleton.get`). `animation.edit` writes them and `animation.tune` sets them
toward goals (see [commands](commands.md#animationedit)).

```json
{"format": 1, "animations": {"walk": {
  "from": {"model": "models/hero.glb", "animation": "Walk-loop"}, "speed": 1.2,
  "layers": [{"name": "tired", "weight": 0.5, "amplitude": 0.8,
              "bones": {"Spine": {"pitch": 0.15}, "LeftUpperLeg": {"scale": 0.9, "shift": 0.05}},
              "add": [{"bone": "Head", "axis": "roll", "angle": 0.05, "cycles": 2}]}]}}}
```

| Layer key | Default | Meaning |
| --- | --- | --- |
| `name` | Required | The layer's name, unique in the animation |
| `weight` | `1` | How much of the layer counts, 0 to 1 |
| `amplitude` | `1` | Scales every moving bone's swing about its rest |
| `bones/<bone>/scale` | `1` | Scales the bone's swing about its rest, times `amplitude` |
| `bones/<bone>/shift` | `0` | Plays the bone later by this share of the cycle |
| `bones/<bone>/pitch`, `yaw`, `roll` | `0` | A turn in radians held through the cycle |
| `add` | `[]` | Waves added on top, as a motion's `waves`: `bone`, `axis` (`pitch`, `yaw` or `roll`), `angle` (radians each way), `offset`, `cycles` a loop and `shift` |

A bone a layer names that the model lacks is an error at its path with the closest name. Layers
are baked when the library loads into one animation keyed 60 times a second, so they cost
nothing to play.

### Cinematics

Cutscenes are animations, where a cinematic is an `Animator` whose tracks move cameras, start
other players and fire events. An animation that directs one usually sits on an entity of its
own whose `targets` name the cameras and actors.

```json
"intro": {
  "length": 6,
  "markers": {"door": 2, "close_up": 4},
  "tracks": [
    {"type": "bezier", "target": "wide", "path": "Transform3D/position/z",
     "keys": [{"time": 0, "value": 9, "out": [1.5, 0]}, {"time": 4, "value": 5, "in": [-1.5, 0]}]},
    {"type": "animation", "target": "door", "keys": [{"time": 2, "animation": "open"}]},
    {"type": "audio", "target": "door", "keys": [{"time": 2, "stream": "sounds/creak.wav"}]},
    {"target": "close", "path": "Camera3D/current", "keys": [{"time": 4, "value": true}]},
    {"event": "title", "keys": [{"time": 1, "data": {"text": "Chapter One"}}]}
  ]
}
```

- A bezier track sets one number (`Camera3D/fov`, `Transform3D/position/y`) along a curve:
  between two keys it is the cubic Bézier from the first key through its `out` handle and the
  second key's `in` handle, found at the time by
  ten halvings. With no handles the curve is a straight line; before the first key and after the
  last it holds, and it never wraps round a loop. It sets the value every tick, and has no
  `interpolation`, `update`, `loop_wrap` or key `transition`.
- An animation track plays the `Animator` of its `target`, which it needs: when playback passes
  a key, the target plays the key's `animation` (another animation starts
  from its start, the same one goes on, or starts over once it ended), and `"[stop]"` stops it
  and moves it back to its start, as `stop()`. Players run newest entity first, so a player made
  after the one it starts begins playing on the same tick.
- A value track that sets a `Camera3D`'s `current` to `true` cuts to it: every other
  `Camera3D`'s `current` turns off.
  [Animation trees](#animation-trees) cut the same way.
- [`animation.seek`](commands.md#animationseek) jumps a player to a time or a marker and sets what
  its tracks set there at once: value and bezier tracks'
  values, and for each animation track the animation its last key started, moved to where it
  would be (held at its end, round its loop or back and forth) and set in turn. Event tracks wait
  for playback.
- [Animation trees](#animation-trees) play animation tracks: playback plays the last key passed,
  as a player does, and a seek in the tree (an animation's first tick, a `TimeSeek`) moves the
  target to where the key at or before the time started its animation and plays it from there,
  unless that animation doesn't loop and has ended.
- An audio track plays sounds on the audio player of its `target` (an `SoundPlayer`,
  `SoundPlayer2D` or `SoundPlayer3D`, which it needs): when playback passes a key, the key's
  `stream` starts there, `start_offset` seconds into the sound, and stops `end_offset` seconds
  before its end. Each sound plays on a voice of the player's own, beside the player's own
  `stream`, at the player's volume, pitch, bus and place; up to 32 play at once on a player. A
  sound stops when the animation stops, pauses or ends, when its key plays again, and, in an
  animation that doesn't loop, when playback goes back before its key. `animation.seek` starts
  none. [`audio.state`](commands.md#audiostate) counts each player's `track_streams`.
- [Animation trees](#animation-trees) play audio tracks: a seek in the tree starts the sound of
  the key at or before the time from that far in, and each sound's volume follows the weight its
  animation has in the blend unless `use_blend` is off. A tree that stops being `active` stops
  its sounds.
- [examples/cinematics](../../examples/cinematics/) dollies a camera, opens a door and cuts, and
  [examples/cinematic-sound](../../examples/cinematic-sound/) plays a cutscene's sounds.

### Node tracks

A node track moves one node of the model the playing entity's `Model3D` draws, a bone
or any other node. It plays as a model's own animations do: the player poses the model, an
[animation tree](#animation-trees) blends it with the model's animations and uses it for root
motion, and nodes no track moves keep their rests. Rotations are Euler angles in radians, as
`Transform3D`'s, and turn the shorter way round from key to key.

```json
"wave": {
  "length": 1,
  "loop": "linear",
  "tracks": [
    {"node": "Elbow", "property": "rotation",
     "keys": [{"time": 0, "value": [0, 0, 0]}, {"time": 0.5, "value": [0, 0, 1.2]}]},
    {"node": "Hand", "property": "scale", "interpolation": "nearest",
     "keys": [{"time": 0, "value": [1, 1, 1]}, {"time": 0.5, "value": [1.2, 1.2, 1.2]}]}
  ]
}
```

- Node tracks have no `target`, `update` or key `transition`, and an animation `from` a model
  moves the model's nodes by its own tracks, so it has none. Two tracks may not move one node's
  same property.
- `scene validate` checks that an entity whose player plays node tracks draws a model, and that
  each node they name is one of its nodes (with "did you mean").
- [`animation.eval`](commands.md#animationeval) returns their values under `nodes`.

## Animation trees

A `.animtree.json` file is a tree of animation nodes, `AnimationNodeStateMachine` and the nodes
they hold: animations blended, added, faded in and out, switched between and played as states. An
entity's [`AnimationGraph`](#built-in-components) names the file in `root` and the libraries its
animations come from in `libraries` (`.anim.json` files or models). Each tick the `animation_tree`
system, after `animation_player`, processes the tree with the entity's `parameters`, keeps what
the nodes need in `state`, and mixes the animations they play: value tracks blend by weight into
the entity's (or a target's) components, event tracks emit their events, and a model's animations
pose the skeleton of the model its `Model3D` draws in place of its `Animator`'s. `slash-cli schema
animtree` prints the schema, `slash-cli scene validate` and `scene format` accept `.animtree.json`
files, and the [`animation.tree`](commands.md#animationtree) and
[`animation.set_parameters`](commands.md#animationset_parameters) commands list and set
parameters. [examples/animation-tree](../../examples/animation-tree/) points a waving arm.

```json
{
  "format": 1,
  "root": {
    "type": "BlendTree",
    "nodes": {
      "wave": {"type": "Animation", "animation": "Wave-loop"},
      "point": {"type": "Animation", "animation": "Point"},
      "speed": {"type": "TimeScale", "inputs": {"in": "wave"}},
      "shot": {"type": "OneShot", "inputs": {"in": "speed", "shot": "point"},
               "fadein_time": 0.2, "fadeout_time": 0.2,
               "filter_enabled": true, "filters": ["Shoulder"]}
    },
    "output": "shot"
  }
}
```

`root` is an `Animation`, a `BlendTree`, a blend space or a `StateMachine`. A `BlendTree` holds nodes by name and connects them by the names in each
node's `inputs`; `output` names the node whose result it gives. The node types:

| Type | Inputs | Fields | Parameters |
| --- | --- | --- | --- |
| `Animation` | | `animation` (its name in the library `""`, or `"library/name"`), `play_mode`, `advance_on_start`, `use_custom_timeline` with `timeline_length`, `start_offset`, `loop_mode` and `stretch_time_scale` | |
| `BlendTree` | | `nodes`, `output` | its nodes' |
| `Blend2`, `Blend3` | `in`, `blend` / `in`, `-blend`, `+blend` | `sync`; filters on `Blend2` | `blend_amount` |
| `Add2`, `Add3` | `in`, `add` / `in`, `-add`, `+add` | `sync`, filters | `add_amount` |
| `Sub2` | `in`, `sub` | `sync`, filters | `sub_amount` |
| `OneShot` | `in`, `shot` | `fadein_time`, `fadeout_time`, their `_curve`s, `mix_mode` (`blend`, `add`), `break_loop_at_end`, `autorestart` with its delays, `sync`, filters | `request`: `"fire"`, `"abort"`, `"fade_out"` |
| `TimeScale` | `in` | | `scale` |
| `TimeSeek` | `in` | `explicit_elapse` | `seek_request`: seconds |
| `Transition` | a list of `{name, node, auto_advance, break_loop_at_end, reset}` | `xfade_time`, `xfade_curve`, `allow_transition_to_self`, `sync` | `transition_request`: an input's name |
| `BlendSpace1D`, `BlendSpace2D` | | `points` (`{position, node}`, each node an `Animation`, a `BlendTree`, a blend space or a `StateMachine`), `blend_mode` (`interpolated`, `discrete`, `discrete_carry`), `min_space`, `max_space`, `sync`; 2D: `auto_triangles` (Delaunay) or `triangles` | `blend_position`: a number, or `[x, y]` |
| `StateMachine` | | `states` (by name, `{node, position}`), `transitions`, `state_machine_type` (`root`, `nested`, `grouped`), `allow_transition_to_self`, `reset_ends` | `travel`, `start`: a state's name; `next`, `stop`: `true`; `conditions/<name>` |

Filters (`filter_enabled` and `filters`) name the tracks a node blends: a model node's name for
the tracks that move it, a value track's path, `@` and an event track's event, or `[animation]`
for an animation track and `[audio]` for an audio track, each after its target and `:` if it has
one (`"sword:Transform2D/rotation"`, `"door:[animation]"`). The rest pass through.

A `StateMachine` plays one of its `states` at a time, and moves between them through its
`transitions`:

```json
{
  "type": "StateMachine",
  "states": {
    "idle": {"node": {"type": "Animation", "animation": "Idle"}, "position": [0, 0]},
    "run": {"node": {"type": "Animation", "animation": "Run"}, "position": [200, 0]},
    "jump": {"node": {"type": "Animation", "animation": "Jump"}, "position": [100, -100]}
  },
  "transitions": [
    {"from": "Start", "to": "idle", "advance_mode": "auto"},
    {"from": "idle", "to": "run", "xfade_time": 0.2},
    {"from": "run", "to": "idle", "xfade_time": 0.2},
    {"from": "idle", "to": "jump", "advance_mode": "auto", "advance_condition": "jumping"},
    {"from": "jump", "to": "idle", "advance_mode": "auto", "switch_mode": "at_end",
     "xfade_time": 0.1}
  ]
}
```

- `Start` and `End` are the machine's own states and play nothing; an auto transition from
  `Start` picks the first state. In `states` they take only a `position`.
- A transition's `advance_mode` is `enabled` (the default: travels take it), `auto` (also taken
  on its own once its `advance_condition`, if it has one, is `true` in the parameter
  `conditions/<name>`, and its `advance_expression`, below, holds) or `disabled`. Of the auto transitions that can be taken, the lowest
  `priority` goes. `switch_mode` is `immediate`, `sync` (the next state goes on from where the
  last one was) or `at_end` (once the current state has `xfade_time` left; `break_loop_at_end`
  ends a loop). `xfade_time` and `xfade_curve` cross-fade the two states, and `reset` (the
  default) starts the next one over. Transitions taken one after another happen in one tick
  until one cross-fades.
- `travel` names a state to go to by the cheapest way through transitions that aren't disabled: A*
  over the states' `position`s, each step costing its length times its `priority`, a direct
  transition first. With no way there, it jumps there. `start` jumps to a state and starts it over,
  `next` takes the next transition (a travel's next step or an auto transition) now, without waiting
  for `at_end`, and `stop` plays nothing for a tick and leaves the machine stopped, so the next
  `travel` sets out from `Start`; the tree sets them back once it acts on them. `state` keeps the
  machine's `playback` (`"move/playback"`): `current`, `fading_from` with the cross-fade's
  `fading_time` and `fading_pos`, the travel's `path`, and `playing`.
- `state_machine_type`: a `root` machine (the default) starts over when its parent seeks it to
  its start, as the tree's first tick and a Transition switching to it do; a `nested` one
  carries on, starting over only once it reached `End`; a `grouped` one is a state of another
  machine and plays as part of it. Its transitions from `Start` and to `End` stand for the
  parent's into and out of it, so there are as many of each, and a travel goes into it by a
  path, `"combat/shoot"`, through its `End` when it leaves.
- A state's node's parameters are named after the state: `"move/run/blend_position"`.
- An auto transition's `advance_expression` must also run to a value that counts as true: `"speed >
  0.1 and not crouching"`. It reads the tree's `variables`, which the file declares at its top with
  their defaults (a number, `true`, `false` or `null`) and games set as parameters of their own
  (`"speed"`, beside the root's `travel`), which expressions can read. `triggers` names variables
  that start `false` and go back to `false` once a transition that reads them is taken on its own,
  as Unity's Animator triggers: set `jump` and the next transition whose expression holds uses it
  up.

  ```json
  {"format": 1, "variables": {"speed": 0.0}, "triggers": ["jump"], "root": {"type": "StateMachine",
   "states": {"...": {}},
   "transitions": [{"from": "run", "to": "jump", "advance_mode": "auto",
                    "advance_expression": "jump and speed < 4"}]}}
  ```

  Expressions have numbers, strings, `true`, `false`, `null`, `PI`, `TAU`, `INF` and `NAN`; the
  operators `**`, `~`, unary `-`, `* / %`, `+ -`, `<< >>`, `&`, `^`, `|`, comparisons, `not` (`!`),
  `and` (`&&`) and `or` (`||`); and the functions `abs`, `sign`, `min`, `max`, `clamp`, `floor`,
  `ceil`, `round`, `sqrt`, `pow`, `lerp`, `fmod`, `is_equal_approx`, `is_zero_approx`, `int`,
  `float` and `bool`. Values follow these rules: whole numbers divide as integers, and comparing a
  number with `null` or a string fails. An expression that fails isn't taken. `validate` reports one
  that doesn't parse, with the character it stops at, and a name that isn't a variable or trigger,
  with "did you mean". [examples/animation-expressions](../../examples/animation-expressions/) jumps
  on a trigger.

- A parameter's name is its node's path in the tree and its own: `"shot/request"`,
  `"locomotion/walk/blend_amount"` for a node inside a blend tree inside the root's, and
  `"blend_position"` for a root blend space; the tree's variables and triggers go by their own
  names. Games set them in `parameters`; requests go back to
  their defaults once the tree acts on them. Everything else the nodes keep (times, fades, the
  current input, `shot/active`) is in `state`. A blend space's points' nodes are named by their
  index: `"space/0/..."`.
- The first tick after the tree starts (or `state` is emptied) seeks every node to its start:
  nothing moves until the second tick. Animations at zero weight don't move on unless a node's
  `sync` keeps them playing.
- With `deterministic` (the default), every track any animation in the tree has is set each
  tick: tracks no playing animation moves blend back toward their rest values, the first key of
  the `RESET` animation in the library `""` (model nodes' rest poses for model animations). Off,
  only played tracks are set and their weights are scaled to add up to 1.
- Root motion: `root_motion_track` names a model node whose motion is taken out of the pose and
  reported each tick in `root_motion_position`, `root_motion_rotation` and `root_motion_scale`
  (the change) and the `_accumulator`s (where the animations put it), for gameplay code to move
  the entity by. `root_motion_local` turns the position into the node's own frame.
- An `Animation` node whose animation doesn't loop emits `animation_started` when it starts and
  `animation_finished` when it reaches its end, with `{"animation": "<name>"}`, before the
  events of event tracks.
- A tree that can't play, such as an animation the libraries lack or an input connected to
  nothing, plays nothing and says why in `invalid`. A file that doesn't load logs one warning.
- `slash-cli scene validate` and exports check, in a scene or prefab, that each tree and library
  loads, that the tree's animations and filters' tracks are in its libraries (with "did you
  mean"), that `root_motion_track` is a node some animation moves, that `parameters` names
  parameters the tree has with values they take (a `travel` a state the machine has), that
  `targets` has every target the tracks
  name, and, for a deterministic tree, that every value track has a key in a `RESET`
  animation. Tree files reload when they change, and exports check and ship them.

## Tile sets

A `.tileset.json` file cuts atlas textures into tiles, names the terrains that connect them and
gives tiles collision polygons, occluders and custom data with `TileSetAtlasSource`s. A
[`TileLayer2D`](#tile-map-layers) draws its tiles. `slash-cli schema tileset` prints the schema,
`slash-cli scene validate` and `scene format` accept `.tileset.json` files, and exports check
and ship them. [examples/tilemaps](../../examples/tilemaps/) has one with grass, water and the
tiles between.

```json
{
  "format": 1,
  "tile_size": [16, 16],
  "terrain_sets": {"ground": {"terrains": ["grass", "water"]}},
  "physics_layers": [{"friction": 0.8}],
  "sources": {
    "ground": {
      "texture": "tiles/ground.png",
      "tiles": {
        "1,1": {"name": "grass", "terrain": "grass"},
        "1,0": {"name": "grass_n", "terrain": "grass",
                "peering": {"n": "water", "ne": "water", "nw": "water"}},
        "3,0": {"name": "water", "terrain": "water"},
        "3,2": {"name": "rock",
                "collision": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}],
                "alternatives": {"1": {"modulate": [1, 1, 1, 0.5]}}}
      }
    }
  }
}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `format` | Yes | Format version. Must be `1` |
| `tile_shape` | No | The cells' shape: `square` (default), `isometric` (diamonds), `half_offset_square` (bricks) or `hexagon`. See [tile shapes](#tile-shapes) |
| `tile_layout` | No | How cells of the shapes other than squares are numbered: `stacked` (default), `stacked_offset`, `stairs_right`, `stairs_down`, `diamond_right` or `diamond_down` |
| `tile_offset_axis` | No | Which way those shapes' rows run: `horizontal` (default), offset rows, or `vertical`, offset columns |
| `tile_size` | No | A cell's width and height in pixels, the box its shape fills; default `[16, 16]` |
| `terrain_sets` | No | Terrain sets by name |
| `terrain_sets/<name>/mode` | No | How tiles connect: `match_corners_and_sides` (default) by their sides and corners, `match_corners` by their corners only, `match_sides` by their sides only |
| `terrain_sets/<name>/terrains` | Yes | Terrain names, unique in the file |
| `physics_layers` | No | Physics layers: each tile's collision polygons are on one, by index from 0 |
| `physics_layers/<n>/collision_layer` | No | The layer bits its polygons are on; default `1` |
| `physics_layers/<n>/collision_mask` | No | The layer bits its polygons collide with; default `1` |
| `physics_layers/<n>/friction`, `bounce` | No | Its physics material: friction from 0 (default `1`) and bounce from 0 to 1 (default `0`) |
| `occlusion_layers` | No | Occlusion layers: each tile's [occluders](#tile-occluders-and-custom-data) are on one, by index from 0 |
| `occlusion_layers/<n>/light_mask` | No | Lights whose `shadow_layers` shares a bit take shadows from its occluders; default `1` |
| `occlusion_layers/<n>/sdf_collision` | No | [GPU particles](#gpu-particle-collision) collide with its occluders; default `false` |
| `navigation_layers` | No | Navigation layers: each tile's [navigation outlines](#tile-navigation) are on one, by index from 0 |
| `navigation_layers/<n>/layers` | No | The `navigation_layers` bits of the regions its outlines make; default `1` |
| `custom_data_layers` | No | Values every tile has, each with a `name` (unique in the file) and a `type`: `bool`, `int`, `float`, `string`, `vector2`, `vector2i` or `color` |
| `sources` | Yes | Atlas sources by name, at least one |
| `sources/<name>/texture` | Yes | Project path of a PNG, BMP or KTX2 file |
| `sources/<name>/normal_texture` | No | Project path of a normal map laid out as the texture, which [2D lights](#2d-lights) shade its tiles with |
| `sources/<name>/specular_texture` | No | Project path of a specular map laid out as the texture: highlight color and, in alpha, shininess. Needs a `normal_texture` |
| `sources/<name>/specular_color` | No | Multiplies the specular map's color, as [r, g, b, a] from 0 to 1; default `[1, 1, 1, 1]` |
| `sources/<name>/specular_shininess` | No | Multiplies the specular map's alpha, from 0 to 1; default `1` |
| `sources/<name>/region_size` | No | Each tile's width and height in the texture; default `tile_size` |
| `sources/<name>/margins` | No | Pixels before the first column and row; default `[0, 0]` |
| `sources/<name>/separation` | No | Pixels between columns and rows; default `[0, 0]` |
| `sources/<name>/tiles` | No | Tiles by `"column,row"` in the texture's grid, as `"2,0"` |
| `tiles/<cell>/name` | No | What legends and `tilemap.set` call the tile: unique in the file, no `:`. A tile without one is `"source:column,row"` |
| `tiles/<cell>/terrain` | No | The terrain it paints |
| `tiles/<cell>/peering` | No | The terrain each side and corner must touch for the tile to fit, by compass direction: `n`, `ne`, `e`, `se`, `s`, `sw`, `w`, `nw` for squares; the [shape](#tile-shapes) says which directions it has. A direction left out must have the tile's own terrain; `null` means none |
| `tiles/<cell>/probability` | No | How often painting picks the tile over others that fit as well; default `1`, and `0` only when nothing else fits |
| `tiles/<cell>/texture_origin` | No | Pixels to move its texture by, up and to the left: `[0, 8]` draws it 8 pixels higher in its cell. It turns with the cell; collision polygons stay put. Default `[0, 0]` |
| `tiles/<cell>/size_in_atlas` | No | Its width and height in the texture's cells: `[2, 1]` is two cells wide. Default `[1, 1]`. See [animated and large tiles](#animated-and-large-tiles) |
| `tiles/<cell>/animation_frames` | No | Each frame's duration in seconds, above 0, 1 to 256 frames; default `[1]`, one frame |
| `tiles/<cell>/animation_columns` | No | Frames per row before they wrap to the next, 0 to 256; default `0`, all in one row |
| `tiles/<cell>/animation_separation` | No | Texture cells to skip between frames, across and down; default `[0, 0]` |
| `tiles/<cell>/animation_speed` | No | Multiplies the animation's speed, above 0; default `1` |
| `tiles/<cell>/animation_mode` | No | `default`, every cell in step, or `random_start_times`, each cell from its own point of the loop |
| `tiles/<cell>/collision` | No | Its [collision polygons](#tile-collision) |
| `tiles/<cell>/occlusion` | No | Its [occluders](#tile-occluders-and-custom-data) |
| `tiles/<cell>/navigation` | No | Its [navigation outlines](#tile-navigation) |
| `tiles/<cell>/custom_data` | No | Its [values](#tile-occluders-and-custom-data) by custom data layer name |
| `tiles/<cell>/alternatives` | No | [Alternative tiles](#alternative-tiles-and-turned-cells) by number, from `"1"` to `"4095"` |

A tile's pixels start at `margins + column × (region_size + separation)` on each axis, and
span `region_size × size_in_atlas + separation × (size_in_atlas - 1)`. Peering names only
directions the shape has and the terrain set's mode connects by, and only terrains of the tile's
own set. Mistakes fail with the JSON Pointer of the bad value and, for a misspelled terrain, the
closest one. Tile sets reload when they change, like every asset.

### Tile shapes

Cells are squares unless `tile_shape` says otherwise, and the other shapes set where each cell sits,
which cells are its neighbors and which sides and corners its peering names.
[examples/isometric-and-hex-tiles](../../examples/isometric-and-hex-tiles/) paints an island on
diamonds and sets tiles on a board of hexagons.

| Shape | Sides | Corners | Cells overlap |
| --- | --- | --- | --- |
| `square` | `n`, `e`, `s`, `w` | `ne`, `se`, `sw`, `nw` | not at all |
| `isometric` | `ne`, `se`, `sw`, `nw` | `n`, `e`, `s`, `w` | by half a cell down each row (across each column with a vertical axis) |
| `hexagon`, offset rows | `ne`, `e`, `se`, `sw`, `w`, `nw` | `n`, `ene`, `ese`, `s`, `wsw`, `wnw` | by a quarter |
| `hexagon`, offset columns | `n`, `ne`, `se`, `s`, `sw`, `nw` | `nne`, `e`, `sse`, `ssw`, `w`, `nnw` | by a quarter |
| `half_offset_square` | as a hexagon | as a hexagon | not at all |

- `tile_layout` numbers the cells of the shapes other than squares. In `stacked` every other row
  (or column, with a vertical `tile_offset_axis`) sits half a cell over, starting with row 1;
  `stacked_offset` starts with row 0. `stairs_right` and `stairs_down` step each row, or each
  column, half a cell over from the last. `diamond_right` and `diamond_down` turn the grid so
  that columns and rows both run diagonally; in `diamond_down`, the usual isometric layout,
  columns run down to the right and rows down to the left.
- A cell has a neighbor across each of its sides; a square or a diamond also has one across each
  corner, and a hexagon has none there. Painting terrain fits a side to the cell across it, and
  a corner to the cells around it, so a hexagon's corner follows the two sides beside it.
- [`tilemap.convert`](commands.md#tilemapconvert) turns cells into the points at their centers
  and points into the cells they are in. The C++ calls are `canvas::map_to_local`,
  `canvas::local_to_map` and `canvas::neighbor_cell`.

### Tile map layers

A `TileLayer2D` holds its cells as text, so an agent reads a map in one call and a diff shows
the rows that changed:

```json
"ground": {
  "components": {
    "TileLayer2D": {
      "legend": {"G": "grass_n", "g": "grass", "r": "rock", "w": "water"},
      "origin": [0, -1],
      "rows": ["wwww", "wGGw", "wggr", "", "..ww"],
      "tile_set": "tiles/ground.tileset.json"
    }
  }
}
```

- Each legend key is one to three characters from letters, digits and punctuation other than
  `.`, `"` and backslash, all keys the same length. Each row is a string of keys for the cells
  from `origin` rightward, and `.` (or `..`, `...`) is an empty cell. Cells are from -32768 to
  32767 on each axis.
- Commands write the layer in canonical form: `origin` is the top left of the cells in use, rows
  end at their last tile, keys keep standing for the tiles they stood for, and new keys go to
  the most used tiles first, each the first letter of the tile's name where that is free. Keys
  are one character while a layer uses up to 91 tiles, then two, then three.
- [`tilemap.paint`](commands.md#tilemappaint) paints terrain: each painted cell, and each
  terrain cell around them, gets the tile of its terrain whose peering fits its neighbors best,
  first where its own terrain stops and then which terrain lies beyond. Empty cells and terrains
  of other sets count as none, so painting in empty space draws edges. Among equal fits the
  cell's position picks, weighted by `probability`, so the same paint always gives the same
  tiles. [`tilemap.generate`](commands.md#tilemapgenerate) paints terrains by [noise](#noise)
  thresholds. [`tilemap.set`](commands.md#tilemapset) places tiles without changing their
  neighbors, and [`tilemap.get`](commands.md#tilemapget) reads the rows.
- A layer draws at its entity's `Transform2D` if it has one, each tile's region centered on its
  cell, less its `texture_origin` (a square cell `(c, r)` spans `c × tile_size` to `(c + 1) × tile_size`; other shapes are
  placed as [tile shapes](#tile-shapes) says). Cells draw down the screen by their centers, then
  left to right, so a tile taller than its cell covers the
  cells behind it. Tiles from one texture draw together, so a layer whose tiles share an atlas
  is one GPU draw. Lights shade a source's tiles with its normal and specular maps,
  flipped and turned with each cell.
- `slash-cli scene validate` and exports check every layer's legend and rows against its tile
  set; a layer that takes part of itself from a prefab is checked in the prefab. A layer that
  can't draw, or a tile outside its texture, logs one warning and draws the rest.

### Tile collision

A tile's `collision` lists polygons in pixels around the tile's center (`[-8, -8]` is a 16-pixel
tile's top left). A [`TileLayer2D`](#tile-map-layers) whose tiles have them is one static body
in [2D physics](#2d-physics), each cell's polygons placed at its center.
[examples/tile-collision](../../examples/tile-collision/) rolls, bounces and drops balls on a
level of tiles.

```json
"0,0": {"name": "ledge",
        "collision": [{"points": [[-8, -8], [8, -8], [8, -4], [-8, -4]], "one_way": true}]}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `collision/<n>/points` | Yes | The polygon's corners as `[x, y]`, at least three; a concave polygon is split into convex pieces |
| `collision/<n>/layer` | No | The physics layer it is on, by index; default `0` |
| `collision/<n>/one_way` | No | Stop only what comes from the tile's -y side (after the cell's turns), as a shape with `one_way_collision` |
| `collision/<n>/one_way_margin` | No | How deep in it, in pixels, something may be and still pass; default `1` |

- Polygons collide by their physics layer's `collision_layer` and `collision_mask`, as any
  body's shapes, with its friction and bounce. A tile set needs a physics layer before its tiles
  have polygons: a polygon on a physics layer the tile set doesn't have, with no area, or
  crossing itself fails validation.
- The layer's body follows its entity's `Transform2D`, and its parents'. Editing cells,
  `tile_set` or the tile set file rebuilds it, and `collision_enabled: false` removes it.
- [`physics.raycast`](commands.md#physicsraycast) reports the `cell` a ray hit beside the layer's
  `id`; `physics.overlap` and `physics.contacts` report the layer's ID. The debug overlay's
  collision shapes draw tile polygons.

### Alternative tiles and turned cells

A tile's `alternatives` are other versions of it, numbered from 1. Each has its own flips,
color, collision and texture origin, and a legend or `tilemap.set` names one after the tile:
`"rock:1"` or `"ground:3,2:1"`.

| Key | Required | Meaning |
| --- | --- | --- |
| `alternatives/<n>/flip_h`, `flip_v` | No | Draw it mirrored left to right, top to bottom |
| `alternatives/<n>/transpose` | No | Draw it with its axes swapped, before the flips |
| `alternatives/<n>/modulate` | No | Color it is multiplied by, as [r, g, b, a] from 0 to 1 |
| `alternatives/<n>/collision` | No | Its own collision polygons, as a tile's; an alternative without them has none |
| `alternatives/<n>/texture_origin` | No | Its own texture origin, as a tile's; `[0, 0]` if left out, whatever the tile's is |
| `alternatives/<n>/occlusion` | No | Its own occluders, as a tile's; an alternative without them has none |
| `alternatives/<n>/navigation` | No | Its own navigation outlines, as a tile's; an alternative without them has none |
| `alternatives/<n>/custom_data` | No | Its own custom data, as a tile's; a layer it leaves out has the type's default, whatever the tile's is |

A cell can also turn whatever tile it holds: after the tile, and its alternative if any, `:h` flips
it left to right, `:v` top to bottom and `:t` swaps its axes, written in that order (`"slope:h"`,
`"rock:1:hv"`, `"ground:3,2:vt"`). A quarter turn clockwise is `:ht`, counterclockwise `:vt`. The
tile draws turned, its collision polygons, occluders and navigation polygons turn with it, and an
alternative's own flips combine with the cell's. Commands give each turned or alternative tile a
legend key of its own.

### Animated and large tiles

A tile can span several of its texture's cells and play frames:

```json
"0,0": {"name": "water", "animation_frames": [0.4, 0.4, 0.4]},
"0,1": {"name": "torch", "animation_frames": [0.25, 0.25, 0.25, 0.25],
        "animation_columns": 2, "animation_mode": "random_start_times"},
"3,0": {"name": "bridge", "size_in_atlas": [2, 1], "texture_origin": [-8, 0]}
```

- `size_in_atlas` makes a tile that many texture cells wide and high. It is still one cell of a
  layer, keyed by its top left texture cell, and draws centered on its layer cell, so a 2x1 tile
  covers half of each neighbor; a `texture_origin` of `[-8, 0]` (for 16-pixel cells) moves it to
  cover its cell and the next instead. Its collision polygons are its own, as any tile's.
- Frame `f` is the tile's texture cell plus `(f mod columns, f / columns)` steps of
  `size_in_atlas + animation_separation`, or `(f, 0)` steps with `animation_columns` `0`. The
  water above plays texture cells `0,0`, `1,0` and `2,0`; the torch `0,1`, `1,1`, `0,2` and
  `1,2`.
- A tile, its size and its frames cover texture cells no other tile does: a tile on another's
  frame fails at its key, and at most 65,536 cells a tile. Every frame must fit in the texture,
  or the layer reports it when it draws.
- Tiles play on game time: the loop lasts the frames' durations added up, over
  `animation_speed`. With `random_start_times`, each cell starts from its own point of the loop,
  picked from the layer's entity ID and the cell, the same on every run. Alternatives play
  their tile's frames. [`frame.capture`](commands.md#framecapture) draws any moment with `time`.

### Tile occluders and custom data

Tiles carry occluders that cast shadows and values that gameplay code reads.
[examples/tile-data-and-occluders](../../examples/tile-data-and-occluders/) lights a dungeon
whose walls cast shadows and whose lava does damage.

```json
"occlusion_layers": [{}],
"custom_data_layers": [{"name": "damage", "type": "int"}, {"name": "kind", "type": "string"}],
"sources": {"dungeon": {"texture": "dungeon.png", "tiles": {
  "1,0": {"name": "wall", "custom_data": {"kind": "wall"},
          "occlusion": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}]},
  "2,0": {"name": "lava", "custom_data": {"damage": 10, "kind": "lava"}}}}}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `occlusion/<n>/points` | Yes | The occluder's corners as `[x, y]` in pixels around the tile's center, at least two |
| `occlusion/<n>/layer` | No | The occlusion layer it is on, by index; default `0` |
| `occlusion/<n>/closed` | No | Join the last point to the first; default `true`, which needs three points or more |
| `occlusion/<n>/cull_mode` | No | `disabled` (default), `clockwise` or `counter_clockwise`, as a `Occluder2D`'s |
| `custom_data/<layer>` | No | The tile's value in that layer, of the layer's type: `vector2` and `vector2i` are `[x, y]`, `color` is `[r, g, b, a]` |

- Each cell's occluders sit at its center, moved by the layer's `Transform2D`, and cast shadows
  as a `Occluder2D` with the occlusion layer's `light_mask` as its `light_layers`.
  A layer casts none while it is hidden or its `occlusion_enabled` is `false`.
- A cell's turns turn its occluders. When they mirror it (an odd number of `h`, `v` and `t`),
  `clockwise` and `counter_clockwise` swap, so the same edges face the light. Turned
  copies keep their cull mode.
- A tile's value in a layer it doesn't set is the type's default: `false`, `0`, `0.0`, `""`,
  `[0, 0]` or `[0, 0, 0, 1]`. An alternative's values are
  its own. [`tilemap.get`](commands.md#tilemapget) with `cells` returns each cell's tile and all
  its values; C++ asks `TileSet::custom_data(tile, "damage")`.
- An occluder on an occlusion layer the tile set doesn't have, a value of the wrong type and a
  value for a layer it doesn't have fail validation; a misspelled layer name gets the closest
  one.

### Tile navigation

Tiles carry navigation outlines: each cell of a `TileLayer2D` is a region of the 2D
[navigation](#navigation) map, so agents find paths over a tile map with no navigation file of
its own. [examples/navigation-tiles](../../examples/navigation-tiles/) sends a mouse through a
maze of tiles and a duck across its pond.

```json
"navigation_layers": [{}, {"layers": 2}],
"sources": {"maze": {"texture": "maze.png", "tiles": {
  "0,0": {"name": "floor",
          "navigation": [{"points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}]},
  "1,0": {"name": "water",
          "navigation": [{"layer": 1, "points": [[-8, -8], [8, -8], [8, 8], [-8, 8]]}]}}}}
```

| Key | Required | Meaning |
| --- | --- | --- |
| `navigation/<n>/points` | Yes | The outline's corners as `[x, y]` in pixels around the tile's center: three or more, with area, not crossing itself |
| `navigation/<n>/layer` | No | The navigation layer it is on, by index; default `0` |

- A tile's outlines on each navigation layer bake into polygons the first time a cell needs
  them: merged, with no agent radius.
- Each cell whose tile has polygons on a navigation layer is a region there, at the cell's
  center moved by the layer's `Transform2D`, with the navigation layer's `layers` as its
  `navigation_layers`. Regions join where their edges meet,
  so outlines that reach a tile's edges join the cells beside it.
- A cell's turns turn its polygons, and those a turn mirrors are reversed so they wind as
  before.
- Navigation layers only filter paths: polygons that share an edge join whatever their layers,
  and an edge three polygons share joins none. A tile with outlines on two layers that reach the
  same side of its cell can cut paths off there, so keep each cell to one layer's polygons where
  it meets its neighbors.
- Paths and [`navigation.closest`](commands.md#navigationclosest) name the layer's entity as a
  cell's owner, and [`navigation.map`](commands.md#navigationmap) counts each cell's region.
  The map is rebuilt when a layer's cells, tile set or transform change, not each tick.
- A layer whose `navigation_enabled` is `false` has no regions. A tile set that doesn't load
  leaves its layers out, and `navigation.map` reports why under `errors`.
- [Baking](#baking) a region takes the layers under it: their tiles' outlines are where agents
  may walk and their collision polygons are cut out.
- An outline on a navigation layer the tile set doesn't have, or with no area, fails
  validation.

## 2D skeletons

A `Skeleton2D` bends `Polygon2D`s with bones, for cut-out characters and creatures drawn from
one texture: each point of a skinned polygon moves the way the bones weighting it moved from their
rest to their pose, blended by weight. `examples/skinned-polygon-2d` curls a tentacle.

| Component | Fields (defaults) |
| --- | --- |
| `Skeleton2D` | `show_rest_only` `false` (draws its polygons as they were weighted, leaving out how the bones moved) |
| `Bone2D` | `rest_position` `[0, 0]`, `rest_rotation` `0`, `rest_scale` `[1, 1]` (its `Transform2D` when polygons were weighted to it, in its parent's space), `length` `0` (pixels along its x axis that weighting reaches; 0 reaches to its first child bone, 16 with none) |

- A skeleton's bones are the `Bone2D` entities anywhere in its `Transform2D` tree, parents first;
  their `Transform2D` is their pose, so animations, IK and game code move bones as any entity.
  Entities between bones carry them as parents do. A `top_level` entity or another `Skeleton2D`
  starts a tree of its own.
- A `Polygon2D` is skinned by its `skeleton` (the `Skeleton2D`'s ID) and `bone_weights`, a list of
  `{"bone": <Bone2D ID>, "weights": [a weight a point]}`; missing weights are 0, and a point no
  bone weighs stays put. Keep the polygon beside the bones (under the skeleton, or elsewhere), not
  under a bone, or it moves twice.
- [`skeleton.bind`](commands.md#skeletonbind) binds polygons in one call: it sets each bone's
  rest to its pose and weights each point to the two bones nearest it, by the inverse fourth power
  of its distance to each bone's segment. [`skeleton.get`](commands.md#skeletonget) lists the bones
  with their rest, pose and tip.
- Points are bent after flesh moves them ([`Flesh2D`](#characters)) and before the polygon is
  placed; triangles are cut from the rest shape, so a bent polygon keeps its triangles. A weight
  naming an entity that isn't one of the skeleton's bones is left out, and
  [`frame.summary`](commands.md#framesummary)'s problems name it.

## 2D camera

A `Camera2D` chooses the part of the world the window shows. Without one the window shows world
pixels from (0, 0) at its top left corner. With one, the view is seen from the camera's entity:
put the camera in the player's `Transform2D` `children` and the view follows the player.
[examples/camera-2d](../../examples/camera-2d/) follows a player through a level wider than the
window.

```json
"cam": {
  "components": {
    "Camera2D": {"drag_horizontal_enabled": true, "limit_left": 0, "limit_right": 1600,
                 "position_smoothing_enabled": true},
    "Transform2D": {"position": [0.0, -32.0]}
  }
}
```

- The current camera is the first enabled `Camera2D` with a `Transform2D`, in drawing order
  (`z_index`, then parents before children, then the order entities were made). The others do
  nothing until it is disabled or removed.
- `anchor_mode` `drag_center` puts the camera's position in the middle of the window, and
  `fixed_top_left` at its top left corner. `zoom` scales the view around that point, `offset`
  moves it, and with `ignore_rotation` off the view turns with the entity.
- The limits keep the view inside a rectangle of the world. A level narrower than the view is
  centered in it.
- With `drag_horizontal_enabled` or `drag_vertical_enabled`, the camera holds still while its
  entity moves inside the drag margins (a share of half the window on each side of the middle)
  and follows once it leaves them. A drag offset puts the camera at that point of the margins
  at once.
- Position smoothing glides the view after its entity, closing `position_smoothing_speed` times
  each tick's seconds of the gap (at most the whole gap, so large steps snap without overshooting);
  it stops at the limits unless `limit_smoothed` glides it there too. Rotation smoothing does the
  same for the angle.
- The `camera_2d` system (priority 1050, after physics) moves the drag margins and smoothing on
  each tick, for the current camera only. An edit to a camera or its entity shows in the next
  frame without waiting for a tick, and games draw between ticks with the view in between.
- Sprites, tile layers, particles, lights and shadows and the debug overlay's collision shapes
  are drawn through the camera; controls stay where they are on the screen, as if on the
  default `ScreenLayer`, and what a [`ScreenLayer`](#canvas-layers-and-parallax) holds is placed
  by the layer. 2D sounds with no `Listener2D` are heard from the middle of the view.
- [`frame.summary`](commands.md#framesummary) reports rects on the screen, and its `camera` field
  names the current camera and the world rect it shows.
  [`canvas.convert`](commands.md#canvasconvert) turns window pixels into the world through the
  camera, and back.

## Canvas layers and parallax

A `ScreenLayer` draws the entities its `children` list in a canvas of its own: a HUD that stays
put while the camera moves, or a background behind the world. A `Parallax2D` scrolls its entity
with the camera, slower or faster than the world, and can draw what it holds again and again to
fill the window. [examples/canvas-layers](../../examples/canvas-layers/) has a parallax
background and a HUD.

```json
"hud": {"components": {"ScreenLayer": {"children": ["heart", "score"]}}},
"far": {
  "components": {
    "Parallax2D": {"repeat_size": [320.0, 0.0], "scroll_scale": [0.25, 1.0]},
    "Transform2D": {"children": ["hills"]}
  }
}
```

| `ScreenLayer` field | Default | Meaning |
| --- | --- | --- |
| `layer` | `1` | Its place in the drawing order: higher draws over lower; the world is 0 |
| `visible` | `true` | Hides everything in it when false |
| `offset` | `[0, 0]` | Moves it, in pixels |
| `rotation` | `0` | Turns it around its top left, in radians |
| `scale` | `[1, 1]` | Scales it from its top left |
| `follow_viewport_enabled` | `false` | Seen through the camera too, after its own offset, rotation and scale |
| `follow_viewport_scale` | `1` | Following the camera, scales it around the middle of the window |
| `children` | `[]` | The entities that draw in it, with their own children |

- Canvases draw in order of `layer`, lowest first. The world's canvas is layer 0 and draws
  before a `ScreenLayer` of layer 0, and layers of one layer draw in the order their entities
  were made. Within a canvas, things draw as in the world: by `z_index`, then parents before
  children.
- `children` lists the 2D entities and controls that draw in the layer, and their own
  `Transform2D` and `Widget` children draw there too. A `ScreenLayer` has no `Transform2D` of
  its own. An entity in a layer can't also be another entity's child, nor be in two layers
  (the first made wins), and layers don't hold each other; `scene validate` reports each at
  the JSON Pointer of the list item. `entity.destroy` on a layer takes its children with it.
- What a layer holds is placed by its `offset`, `rotation` and `scale`, not by the camera. With
  `follow_viewport_enabled` the camera moves it after them, as it does the world, and
  `follow_viewport_scale` then scales it around the middle of the window, so a layer at 0.5
  looks farther away than the world.
- Lights shade the canvases their `range_layer_min` to `range_layer_max` holds, the world's
  (layer 0) by default, and a `AmbientTint2D` tints the canvas it is in. A layer that no light
  reaches and that holds no `AmbientTint2D` draws unlit. Lights and occluders in a layer are
  placed in its canvas, and shadows fall across every canvas a light reaches.
- Controls in a layer lay out in the window as other controls do, then the layer places them;
  they take clicks and touches where they show. Controls in no layer stay on the screen, above
  the world's sprites. Popup menus, tooltips and drag previews draw over every canvas.
- [`frame.summary`](commands.md#framesummary) and [`ui.layout`](commands.md#uilayout) name the
  layer each thing is in as `layer`, and [`canvas.convert`](commands.md#canvasconvert) with an
  `id` turns points into and out of the canvas that entity draws in.

| `Parallax2D` field | Default | Meaning |
| --- | --- | --- |
| `scroll_scale` | `[1, 1]` | How far it moves on the screen for each pixel the camera moves: 0 stays put, 1 moves with the world, 0.25 looks far away |
| `scroll_offset` | `[0, 0]` | Where it sits when the view's top left is at `[0, 0]` |
| `repeat_size` | `[0, 0]` | Draws what it holds again every so many pixels, along each axis that isn't 0 |
| `repeat_times` | `1` | Copies drawn past the first on each repeating axis, half of them (rounded down) before it, for a camera zoomed out |
| `autoscroll` | `[0, 0]` | Pixels a second `scroll_offset` moves by, wrapped within the repeat |
| `limit_begin`, `limit_end` | `[-10000000, -10000000]`, `[10000000, 10000000]` | The views it scrolls for: past them it stops |
| `follow_viewport` | `true` | Off for one in a `ScreenLayer` that doesn't follow the camera |
| `ignore_camera_scroll` | `false` | Leaves `screen_offset` alone, for code or an animation to set |
| `screen_offset` | `[0, 0]` | The top left of the current camera's view in the world, set each tick |

- The `parallax_2d` system (priority 1060, right after `camera_2d`) sets each `Parallax2D`'s
  `Transform2D` `position` each tick: it takes `screen_offset` from the current camera (none
  leaves it as it is), keeps it inside the limits less a window, scales it by `scroll_scale` and
  adds `scroll_offset`. Set `scroll_offset`, not `position`, to place one.
- With a `repeat_size` it wraps its position within one repeat and draws everything it holds
  again beside it, so a picture as wide as the window always fills it. Something drawn between
  ticks jumps where its repeat wrapped instead of sliding back across the window.
- `autoscroll` drifts only a `Parallax2D` with a `repeat_size`.

## 2D lights

Draws in a [canvas](#canvas-layers-and-parallax) are unshaded
until an enabled light's layer range holds it or it has a `AmbientTint2D`. Then each lit pixel
of a sprite or tile layer starts from the color its material made, times its canvas's
`AmbientTint2D` color (the ambient light, white if there is none), and each light whose
`lit_layers` shares a bit with the draw's `light_mask`, whose z range holds its
`z_index` and whose layer range holds its canvas's layer, adds its color times that pixel
color, subtracts it or mixes toward it. [examples/lights-2d](../../examples/lights-2d/) has a torch, the moon, a shadow and a normal
map.

```json
"torch": {
  "components": {
    "PointLight2D": {"color": [1.0, 0.75, 0.45, 1.0], "energy": 1.4, "shadow_enabled": true},
    "Transform2D": {"position": [96.0, 90.0]}
  }
}
```

- A `PointLight2D`'s texture is centered on it (plus `offset`), `texture_scale` times its size
  and turned and scaled by its `Transform2D`; it reaches only where the texture does. The light
  adds `color` × `energy` × the texture's color and alpha.
- A `SunLight2D` reaches everywhere. At rotation 0 its light travels down the screen;
  positive rotations turn it clockwise.
- With a `normal_texture` (a sprite's, or a tile set source's), a pixel takes a light by the
  angle between its normal and the light: for a point light, toward its position raised
  `height` pixels; for a directional light, its direction tipped `height` of the way toward the
  viewer. A `specular_texture` adds Blinn-Phong highlights. Without a normal map, a pixel faces
  the viewer and takes each light whole.
- `Occluder2D` polygons, and tiles' [occluders](#tile-occluders-and-custom-data), cast
  shadows from lights with `shadow_enabled`, when its `light_layers` shares a bit with
  the light's `shadow_layers`. Shadows begin at
  the first edge a ray from the light crosses, so an occluder with `cull_mode` `disabled`
  shadows its own sprite. For a polygon wound clockwise on screen, `counter_clockwise` leaves
  out the edges facing the light, so the shadow starts at its far side and its sprite is lit.
  A directional light's shadows reach `max_distance` pixels past their occluders.
- A frame takes up to 64 lights, in the order their entities were made; more, a light whose
  texture doesn't load, or a second `AmbientTint2D` in a canvas is left out with one warning in
  the log.
- A material's `light_mode` opts a sprite out of lighting (`unshaded`, for glowing signs and UI)
  or shows it only where lights reach (`light_only`).
- [`light.sample`](commands.md#lightsample) computes the color a white pixel gets at points, or
  at an entity in its canvas, and which lights reach them, the way the GPU does, so an agent
  checks lighting without a screenshot.
  [examples/lit-tiles-and-layers](../../examples/lit-tiles-and-layers/) lights a tile set's
  normal map and a HUD layer.

## 2D physics

2D physics runs on [Box2D](https://box2d.org) v3. An entity is a body or an area by
having one of `StaticBody2D`, `MovingBody2D`, `RigidBody2D`, `CharacterMover2D` or `Zone2D`,
placed by its `Transform2D`, and takes its shapes from its `Collider2D` and `PolygonCollider2D`,
then from its [children's](#parent-transforms) that have no body or area of their own. Lengths
are pixels and y points down. The `physics2d` system steps the world each tick at priority 950,
after gameplay systems and keyframe animation; gravity and damping come from `physics_2d` in
[`project.json`](project-format.md). [examples/physics-2d](../../examples/physics-2d/) has every
kind of body, an area and a joint.

```json
"hero": {
  "components": {
    "CharacterMover2D": {"collision_layer": 2},
    "Collider2D": {"height": 32.0, "radius": 8.0, "shape": "capsule"},
    "Transform2D": {"position": [40.0, 200.0]}
  }
}
```

- A `StaticBody2D` doesn't move on its own; changing its `Transform2D` moves it there at once.
  An `MovingBody2D` goes where its `Transform2D` says, set by gameplay code or an
  `Animator`; with `sync_to_physics` it moves there during the step, so it pushes bodies
  in its way and carries those standing on it.
- A `RigidBody2D` is moved by gravity, collisions, forces and joints, and the step writes back
  its `Transform2D`, `linear_velocity`, `angular_velocity` and `sleeping`. Setting those moves
  or wakes it. `physics2d::apply_impulse` and `apply_torque_impulse` push it at the next step.
- A `CharacterMover2D` moves, each tick: gameplay code sets its `velocity`, then the step moves
  it, slides it along what it hits up to `max_slides` times, snaps it to the floor within
  `floor_snap_length` and writes `on_floor`, `on_wall`, `on_ceiling`, the normals and the
  velocity it ended with. Standing on a moving body carries it along. It moves as its
  `Collider2D`, or its `PolygonCollider2D`'s convex hull; a polygon's corners are rounded by a
  pixel.
- An `Zone2D` collides with nothing and detects the bodies and areas in its `collision_mask`
  (an area only if it is `detectable`), emitting `body_entered`, `body_exited`,
  `area_entered` and `area_exited` events with the other entity's ID in `body` or `area`. A
  `RigidBody2D` with `report_contacts` emits `body_entered` and `body_exited` the same way.
  Events report each pair once and stay quiet when [`undo`](commands.md#undo) or
  [`world.restore`](commands.md#worldrestore) brings bodies back.
- Two bodies collide when either one's `collision_mask` has a bit of the other's
  `collision_layer`. Joints with `disable_collision` stop their two bodies colliding with each
  other.
- A shape with `one_way_collision` stops only what comes from its -y side, after the shape's
  and the entity's rotation, and lets through what is deeper in it than
  `one_way_collision_margin` pixels: platforms one jumps up through.
- A `Collider2D`'s size is scaled by the entity's `Transform2D` scale; a circle or capsule
  radius takes the larger of the two. A `polygon` shape is its points' convex hull. A
  `PolygonCollider2D` takes any simple polygon, split into convex pieces, or only its outline
  with `build_mode` `segments`. A shape with no area, or a polygon that crosses itself, is left
  out with one warning in the log.
- A joint joins `body_a` and `body_b` at its own entity's `Transform2D`; a `null` `body_a` joins
  `body_b` to the world. It is made where the entity is once both bodies exist, and stays there
  when a parent carries the entity away; changing the entity's own `Transform2D` makes it again
  there.
- Results are the same on every platform for the same scene and ticks, so tests and replays
  can check exact positions.
- [`physics.raycast`](commands.md#physicsraycast), [`physics.overlap`](commands.md#physicsoverlap)
  and [`physics.contacts`](commands.md#physicscontacts) answer what is where and what touches
  what; C++ code calls `physics2d::raycast`, `overlap_point`, `overlap_shape` and `contacts`.

### Character options

`CharacterMover2D`'s options:

- `floor_constant_speed` keeps its speed along a slope the same as on flat ground; without it
  the slope slows it going up and speeds it going down.
- `floor_block_on_wall` stops it climbing a slope steeper than `floor_max_angle` by walking into
  it. It is on by default.
- `wall_min_slide_angle`, in `floating` mode, stops it against a wall it hits nearly head-on
  instead of sliding along it.
- `safe_margin` is how close something must be to count as touching: floors, walls and
  one-way shapes within it are found, and it keeps that much room from them.
- `platform_floor_layers` and `platform_wall_layers` say which moving bodies carry it, by
  their `collision_layer`: floors in any layer by default, walls in none.

### Gravity and damping zones

An `Zone2D` with a space override changes the gravity and damping of the bodies in its
`collision_mask` while they overlap it, whether or not it is `monitoring`. Areas apply from the
highest `priority` down, then the project's gravity and damping fill in what no area stopped:

| Override | Its value | Then |
| --- | --- | --- |
| `combine` | Added to what higher areas gave | Lower areas and the project's add theirs |
| `combine_replace` | Added to what higher areas gave | Lower areas and the project's are ignored |
| `replace` | Replaces what higher areas gave | Lower areas and the project's are ignored |
| `replace_combine` | Replaces what higher areas gave | Lower areas and the project's add theirs |

```json
"planet_pull": {
  "components": {
    "Zone2D": {"gravity": 600.0, "gravity_point": true, "gravity_point_center": [0.0, 0.0],
               "gravity_point_unit_distance": 30.0, "gravity_space_override": "replace",
               "priority": 1},
    "Collider2D": {"radius": 80.0, "shape": "circle"},
    "Transform2D": {"position": [370.0, 100.0]}
  }
}
```

- Gravity pulls along `gravity_direction`, or with `gravity_point` toward
  `gravity_point_center` in the area's space, measured from each body's origin. With
  `gravity_point_unit_distance` the pull is `gravity` at that distance and weakens with
  distance squared, as a planet's.
- A `RigidBody2D` multiplies the gravity by its `gravity_scale`, and adds its own
  `linear_damp` and `angular_damp` or replaces the zones' with them, as its damp modes say.
- Overrides take effect from the step after a body enters, so on its first step every body falls
  with the project's gravity. A resting body wakes when its zone changes.
- Characters aren't pulled, since gameplay code sets their velocity:, the code adds the gravity
  `physics2d::gravity` returns.
- [`physics.gravity`](commands.md#physicsgravity) returns each body's gravity, damping and the
  areas that set them.

A `StaticBody2D` with `constant_linear_velocity` or `constant_angular_velocity` stays where it
is, but what touches it moves as if it moved: rigid bodies are carried by friction and
characters standing on it by `platform_velocity`. A conveyor belt is a static box with a
constant linear velocity. An `MovingBody2D` adds its constant velocities to how it moves.
[examples/gravity-and-conveyors](../../examples/gravity-and-conveyors/) has a belt, a planet and
a zone with no gravity.

## 3D physics

3D physics runs on [Jolt
Physics](https://github.com/jrouwe/JoltPhysics). An entity is a body or an area by having one of
`StaticBody3D`, `MovingBody3D`, `RigidBody3D`, `CharacterMover3D` or `Zone3D`, placed by its
`Transform3D`, and takes its shapes from its `Collider3D`, then from its
[children's](#parent-transforms) that have no body or area of their own. Lengths are meters and y
points up. The `physics3d` system steps the world each tick at priority 950, beside 2D physics;
gravity and damping come from `physics_3d` in [`project.json`](project-format.md).
[examples/physics-3d](../../examples/physics-3d/) has every kind of body and an area.

```json
"hero": {
  "components": {
    "CharacterMover3D": {"collision_layer": 2},
    "Collider3D": {"height": 1.8, "radius": 0.4, "shape": "capsule"},
    "Transform3D": {"position": [0.0, 1.0, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `Collider3D` | `shape` `"box"` (or `sphere`, `capsule`, `cylinder`, `convex_polygon`, `concave_polygon`, `world_boundary`), `size` `[1, 1, 1]`, `radius` `0.5`, `height` `2` (a capsule's end to end), `points` `[]` (a convex polygon's hull), `faces` `[]` (a concave polygon's triangles, three points each), `backface_collision` `false`, `plane` `[0, 1, 0, 0]` (a world boundary's normal and distance; below it is solid), `margin` `0.04`, `position` `[0, 0, 0]`, `rotation` `[0, 0, 0]`, `disabled` `false` |
| `StaticBody3D` | `collision_layer` `1`, `collision_mask` `1`, `friction` `1`, `bounce` `0`, `physics_material` `""` (a [physics material](#physics-materials-and-fields) whose values win), `constant_linear_velocity` `[0, 0, 0]`, `constant_angular_velocity` `[0, 0, 0]` |
| `MovingBody3D` | as `StaticBody3D`, and `sync_to_physics` `true` |
| `RigidBody3D` | `collision_layer`, `collision_mask`, `friction`, `bounce`, `physics_material` as `StaticBody3D`; `mass` `1` (a material's `density` replaces it), `inertia` `[0, 0, 0]` (0 computes that axis's), `center_of_mass_mode` `"auto"` (`"custom"` puts it at `center_of_mass`, `[0, 0, 0]`, in meters in the body's space), `gravity_scale` `1`, `linear_velocity` and `angular_velocity` `[0, 0, 0]`, `linear_damp_mode` and `angular_damp_mode` `"combine"`, `linear_damp` and `angular_damp` `0`, `constant_force` and `constant_torque` `[0, 0, 0]`, `lock_rotation` `false`, `axis_lock_linear_x/y/z` and `axis_lock_angular_x/y/z` `false`, `freeze` `false`, `frozen_mode` `"static"`, `continuous_cd` `false`, `can_sleep` `true`, `sleeping` `false`, `report_contacts` `false` |
| `CharacterMover3D` | `collision_layer`, `collision_mask`; `movement` `"grounded"` (or `floating`), `up_direction` `[0, 1, 0]`, `velocity` `[0, 0, 0]`, `max_slides` `6`, `slide_on_ceiling` `true`, `wall_min_slide_angle` `0.261799`, `floor_stop_on_slope` `true`, `floor_constant_speed` `false`, `floor_block_on_wall` `true`, `floor_max_angle` `0.785398`, `floor_snap_length` `0.1`, `platform_on_leave` `"add_velocity"`, `platform_floor_layers` all, `platform_wall_layers` `0`, `safe_margin` `0.001`; written by each move: `on_floor`, `on_wall`, `on_ceiling`, `floor_normal`, `wall_normal`, `platform_velocity` |
| `Zone3D` | `collision_layer`, `collision_mask`, `monitoring` `true`, `detectable` `true`, `priority` `0`, `gravity_mode` `"disabled"`, `gravity_point` `false`, `gravity_point_unit_distance` `0`, `gravity_point_center` `[0, -1, 0]`, `gravity_direction` `[0, -1, 0]`, `gravity` `9.8`, `linear_damp_mode` and `angular_damp_mode` `"disabled"`, `linear_damp` and `angular_damp` `0.1`; for [3D sound](#3d-sound): `bus_override` `false`, `audio_bus_name` `"Master"`, `reverb_bus_enabled` `false`, `reverb_bus_name` `"Master"`, `reverb_bus_amount` `0`, `reverb_bus_uniformity` `0`; for soft bodies: `wind_force_magnitude` `0`, `wind_attenuation_factor` `0`, `wind_source_path` `null` (an entity whose -z the wind blows along, from its position) |

- Bodies act as their 2D namesakes do ([2D physics](#2d-physics)): a static body stays put and
  jumps where its `Transform3D` is set, an animatable body moves there during the step and
  pushes what is in its way, the step writes a rigid body's `Transform3D`, velocities and
  `sleeping` back, and setting them moves or wakes it.
- A `CharacterMover3D` moves with Jolt's motion tests: gameplay code
  sets its `velocity`, then the step moves it, slides it along what it hits, snaps it to the
  floor and writes what it found. Its options are the 2D [character
  options](#character-options). It stops at rigid bodies rather than
  pushing them; gameplay code pushes them with `physics3d::apply_impulse`.
- Shapes are built: a box's, cylinder's and convex polygon's `margin` rounds no more than 8% of its
  shortest half extent, a capsule shorter than twice its radius is an error, a concave polygon is
  solid from the side its triangles wind clockwise from, and from behind too with
  `backface_collision`, and a world boundary reaches 1000 meters each way. A shape that can't be
  made, such as a hull of two points, is left out with a warning. The entity's `Transform3D` scale
  scales its shapes; a sphere takes one scale.
- An `Zone3D` collides with nothing and detects the bodies and areas in its `collision_mask`,
  emitting the 2D events. It leaves out static bodies unless `physics_3d`'s
  `areas_detect_static_bodies` is on. Space overrides change the gravity and damping of rigid
  bodies in it by `priority`, as the 2D [zones](#gravity-and-damping-zones) do, with gravity in
  meters per second squared.
- Static and animatable bodies' constant velocities carry what touches them, as in 2D.
- Jolt is built cross-platform deterministic and steps on one thread, and bodies are added and
  changed in entity order, so results are the same on every platform for the same scene and
  ticks.
- [`physics.raycast`](commands.md#physicsraycast), [`physics.overlap`](commands.md#physicsoverlap),
  [`physics.contacts`](commands.md#physicscontacts) and [`physics.gravity`](commands.md#physicsgravity)
  ask 3D physics when given three-number points, a 3D shape or a 3D body; C++ code calls
  `physics3d::raycast`, `overlap_point`, `overlap_shape`, `contacts` and `gravity`.

### 3D joints

A joint is an entity with a joint component and a `Transform3D` on its Jolt module. `body_a` and
`body_b` name the bodies it holds (any body but an area); a missing one is the world, and with
only one named the joint holds it to the world. The joint is made where its `Transform3D` puts
it, after its parents', in its own axes, once both bodies exist.
[examples/joints-and-vehicles](../../examples/joints-and-vehicles/) has one of each but the 6DOF
joint.

```json
"door_hinge": {
  "components": {
    "HingeJoint3D": {"angular_limit_enabled": true, "angular_limit_lower": 0.0,
                     "angular_limit_upper": 1.5707964, "node_a": "door"},
    "Transform3D": {"position": [-0.5, 1.05, 4.0], "rotation": [-1.5707964, 0.0, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `PinJoint3D` | `body_a`, `body_b`, `exclude_nodes_from_collision` `true`; the bodies turn every way about the joint's point |
| `HingeJoint3D` | as `PinJoint3D`, turning about the joint's z axis; `angular_limit_enabled` `false`, `angular_limit_upper` `1.5708`, `angular_limit_lower` `-1.5708` (radians), `motor_enabled` `false`, `motor_target_velocity` `1` (radians per second), `motor_max_impulse` `1` (per tick) |
| `SlideJoint3D` | as `PinJoint3D`, sliding along the joint's x axis without turning; `linear_limit_upper` `1`, `linear_limit_lower` `-1` (meters; limits that cross leave it free) |
| `ConeJoint3D` | as `PinJoint3D`, swinging in a cone around the joint's x axis and twisting about it; `swing_span` `0.785398`, `twist_span` `3.14159` (radians; out of range leaves that way free) |
| `SixAxisJoint3D` | as `PinJoint3D`; `linear_x`, `linear_y`, `linear_z` and `angular_x`, `angular_y`, `angular_z`, each with `limit_enabled` `true`, `limit_upper` and `limit_lower` `0`, `motor_enabled` `false`, `motor_target_velocity` `0`, `motor_force_limit` (`0` linear, `300` angular), `spring_enabled` `false`, `spring_stiffness`, `spring_damping`, `spring_equilibrium_point`; every axis is locked by default |

- Limits and motors keep their signs and are centered as Jolt centers them. A
  slider's position is how far `body_b` has moved along the joint's x axis from `body_a`, so a
  drawer that is its cabinet's `body_b` opens toward its upper limit.
- While `exclude_nodes_from_collision` is on, the two bodies don't collide with each other.
- Changing a joint's own `Transform3D` or bodies makes it again where it now is; a parent
  carrying it away leaves it where it was made. Changing a limit, motor or spring rebuilds it in
  place. Either way, and when the joint goes, its bodies wake.
- Parameters Jolt ignores (bias, softness, relaxation and the like) are left out.

### Vehicles

A `WheeledBody3D` on an entity with a `RigidBody3D` makes it a car: it rolls on the `Wheel3D`
entities among its `Transform3D` [children](#parent-transforms). Its default feel is a
rigid body of 40 kilograms; give the `RigidBody3D` that `mass` for that feel.

| Component | Fields (defaults) |
| --- | --- |
| `WheeledBody3D` | `engine_force` `0` (newtons, to the wheels `use_as_traction`), `brake` `0` (to every wheel), `steering` `0` (radians, to the wheels `use_as_steering`; positive turns left) |
| `Wheel3D` | `engine_force`, `brake`, `steering` `0`, `use_as_traction` and `use_as_steering` `false`, `wheel_roll_influence` `0.1`, `wheel_radius` `0.5`, `wheel_rest_length` `0.15`, `wheel_friction_slip` `10.5`, `suspension_travel` `0.2`, `suspension_stiffness` `5.88`, `suspension_max_force` `6000`, `damping_compression` `0.83`, `damping_relaxation` `0.88`; written by each step: `in_contact`, `contact_point`, `contact_normal`, `contact_body`, `suspension_length`, `rotation`, `rpm`, `skid_info` |

- Each step runs the vehicle simulation: a wheel casts a ray down
  its y axis from where it is mounted, its spring and dampers push the body up, and friction
  along and across its axle (its x axis, turned by `steering`) drives, brakes and steers it.
  Positive `engine_force` drives toward +z.
- The car's `engine_force`, `brake` and `steering` go to its wheels when they change, so a
  wheel's own can be set between changes. A change of input wakes a car that has fallen asleep.
- The step moves each wheel's `Transform3D` with its suspension, steering and roll. Setting a
  wheel's `Transform3D` by hand mounts it there.
- The suspension defaults are soft for a car of four wheels resting on them; stiffer springs
  (`suspension_stiffness` around 30) hold it up.

### Ragdolls

Ragdolls use `BoneSimulation3D` and `SimulatedBone3D`. A
`BoneSimulation3D` is a [skeleton modifier](#ik-modifiers): it goes on the entity that
draws a model or on one of its `Transform3D` children, and runs in its place among the other
modifiers. Each entity in the simulator's entity's `Transform3D` `children` with a
`SimulatedBone3D` is a body for the bone `bone_name` names, shaped by its `Collider3D` as
any body is. [examples/ragdoll](../../examples/ragdoll/) lets a waving arm go limp.

```json
"ragdoll": {"components": {
  "Transform3D": {"children": ["upper_arm", "forearm"]},
  "BoneSimulation3D": {"simulated_bones": ["Elbow"]}
}},
"forearm": {"components": {
  "Transform3D": {},
  "SimulatedBone3D": {"bone_name": "Elbow", "body_offset_position": [0, 0.25, 0],
                     "joint_type": "cone", "joint_rotation": [0, 0, 1.5707964],
                     "swing_span": 2.4},
  "Collider3D": {"shape": "capsule", "radius": 0.05, "height": 0.3}
}}
```

- A body sits at its bone times its body offset (`body_offset_position` and
  `body_offset_rotation`, in the bone's space), so an offset half way along a bone puts the body
  over it.
- While the simulator is `active` and not `simulating`, the `skeleton_modifiers` system moves
  each body to its bone every tick and physics moves it there as a kinematic body, so it pushes
  what is in its way and other bodies land on it.
- `simulating` hands the bodies to physics as rigid bodies, `top_level` so their parents no
  longer carry them, keeping the velocity they had; each simulating bone then goes where its
  body is, after the modifiers before it and blended by `influence`, and the bones under it
  follow. `simulated_bones` simulates only the bones it names and those under them (all of them
  when it names none the model has), and the others keep following the pose. Stopping puts the
  bodies back on the pose.
- An inactive simulator neither moves bodies nor moves bones; its bodies don't collide unless
  they simulate.
- `joint_type` holds a body to the body of the nearest bone above its own that has one, at its
  bone's origin, in the axes `joint_rotation` turns from the body's: `"pin"`, `"cone"` (a
  `ConeJoint3D` with `swing_span` and `twist_span`), `"hinge"` (about z, with its angular
  limit), `"slider"` (along x, with its linear limit) or `"6dof"` (`x`, `y` and `z`, each with
  linear and angular limits and springs); for a bone along y, a `joint_rotation` of
  `[0, 0, 1.5707964]` turns a cone's or slider's x axis along it. A body never collides with
  the body its joint holds it to (see `exclude_nodes_from_collision`), but does
  with the others. `"none"` holds nothing.
- `drive` is a muscle, as Unreal's physical animation: while the body simulates, it is turned
  toward its bone's place in the animated pose, in its parent body's space (`space` `"local"`)
  or the world's (`"world"`), by `orientation_strength` (per second squared) and
  `angular_velocity_strength` (per second), as an implicit spring that stays stable at any
  strength. A local drive pushes the parent body back as hard. `position_strength` and
  `velocity_strength` also pull the body to the pose's place in the world, so a body holds its
  own weight; `max_angular_acceleration` and `max_linear_acceleration` cap them.
- `collision_exceptions` names bodies the simulator's bodies never collide with, such as the
  character's own capsule.
- A bone with no body, or a second body for one bone, is a body that never moves or collides;
  a `SimulatedBone3D` outside any simulator's children is a static body.

| Component | Fields (defaults) |
| --- | --- |
| `BoneSimulation3D` | `active` `true`, `influence` `1`, `simulating` `false`, `simulated_bones` `[]`, `collision_exceptions` `[]` (entity IDs) |
| `SimulatedBone3D` | `bone_name` `""`, `body_offset_position` and `body_offset_rotation` `[0, 0, 0]`, `joint_type` `"none"`, `joint_rotation` `[0, 0, 0]`, `swing_span` `0.785398`, `twist_span` `3.14159`, `angular_limit_enabled` `false`, `angular_limit_upper` `1.5708`, `angular_limit_lower` `-1.5708`, `linear_limit_upper` `1`, `linear_limit_lower` `-1`, `x`, `y` and `z` (each with `linear_limit_enabled` and `angular_limit_enabled` `true`, their `_upper` and `_lower` `0`, `linear_spring_enabled` and `angular_spring_enabled` `false` with `_stiffness`, `_damping` and `_equilibrium_point` `0`), `collision_layer` `1`, `collision_mask` `1`, `mass` `1`, `friction` `1`, `bounce` `0`, `physics_material` `""`, `gravity_scale` `1`, `linear_damp_mode` and `angular_damp_mode` `"combine"`, `linear_damp` and `angular_damp` `0`, `can_sleep` `true`, `drive` (`space` `"off"`, `orientation_strength`, `angular_velocity_strength`, `position_strength`, `velocity_strength`, `max_angular_acceleration` and `max_linear_acceleration` `0`); written by each step while it simulates: `linear_velocity`, `angular_velocity` |

`scene validate` reports `simulated_bones` and `bone_name`s the model hasn't (with "did you
mean"), a bone with two bodies and a `SimulatedBone3D` no simulator holds.

### Ragdoll profiles

Characters' and creatures' own ragdolls are SlashEngine's, after Unreal's physics assets and
Physical Animation component, made of the ragdolls above. A `.ragdoll.json` profile (`slash-cli
schema ragdoll`) names each bone's body, joint and muscle, and how the whole keeps its balance,
takes hits and gets back up; a `Ragdoll3D` on the entity that draws a model, or a `Ragdoll2D` on the
root of a cut-out character's `Transform2D` tree, plays it. `ragdoll.generate` writes one fitted to
a model or tree, `ragdoll.hit` hits a bone and `ragdoll.tune` changes one instance.
[examples/ragdoll-profiles](../../examples/ragdoll-profiles/) knocks a cut-out kid down and
generates an arm's profile.

```json
{"format": 1,
 "defaults": {"drive": "local", "stiffness": 400, "damping": 40, "pin": 200, "pin_damping": 28},
 "bones": {
   "mixamorig_Hips": {"shape": "sphere", "radius": 0.12, "mass": 12, "joint": "none"},
   "mixamorig_LeftForeArm": {"radius": 0.04, "height": 0.3, "offset": [0, 0.13, 0],
                             "mass": 1.6, "joint": "hinge", "joint_rotation": [0, 1.57, 0],
                             "lower": 0, "upper": 2.5}},
 "balance": {"bone": "mixamorig_Hips", "stiffness": 400, "damping": 40,
             "position_stiffness": 200, "position_damping": 28, "max_tilt": 0.6},
 "hit": {"weaken": 0.5, "spread": 0.5, "recovery": 1, "knockdown": 40},
 "get_up": {"face_up": "GetUpBack", "face_down": "GetUpFront", "blend": 0.4,
            "forward": [0, 0, 1]}}
```

- `bones` are a model's bone names (3D, in meters) or the entities under a `Ragdoll2D` (2D, in
  pixels), by ID without the ragdoll's own `"<id>/"` when it is part of an instance. Each bone is
  `defaults` with its own members over them.
- A bone's body is a `shape` (`"capsule"` `radius` and `height` end to end along its y,
  `"sphere"` or `"circle"` `radius`, `"box"` or `"rectangle"` `size`) at `offset` and
  `rotation` in the bone's space (2D: z alone), weighing `mass` kilograms, with
  `linear_damp`, `angular_damp` and a `physics_material`.
- Its `joint` holds it to the body of the nearest bone above with one: `"none"`, `"pin"`,
  `"cone"` (`swing_span`, `twist_span`; 3D only) or `"hinge"` (`lower`, `upper`, in radians
  from the pose it is made in), in the axes `joint_rotation` turns.
- Its muscle turns it toward the animated pose: `drive` `"local"` (in the parent bone's body),
  `"world"` or `"off"`, `stiffness` (per second squared), `damping` (per second), `strength` (a
  multiplier on both, 0 for none) and `max_acceleration`; `pin` and `pin_damping` also pull it
  to the pose's place, as PuppetMaster's pins, so it holds its own weight.
- `balance.bone`'s body is driven toward the pose in the world (orientation and place) instead,
  and an active ragdoll falls (goes limp) once it leans more than `max_tilt` radians from it (0
  never falls).
- A hit takes `weaken` of its bone's strength per kilogram-meter per second (2D: kilogram-pixel),
  `spread` of that from each bone to the ones under it, and muscles get it back over `recovery`
  seconds. A hit of `knockdown` or more makes the ragdoll limp (0 never).
- Once every body has moved slower than `get_up.settle_speed` for `settle_time` seconds, a limp
  ragdoll gets up: its entity moves to where it lies (3D: under its balance bone, facing as it
  lies; 2D: across, keeping its height), its `Animator` plays `face_up` or `face_down` as
  `forward`, in the balance bone's space, points up or down, and the bodies blend into the
  animation over `blend` seconds. `enabled` `false` leaves it lying.
- `collision_layer` and `collision_mask` are every body's; `self_collision` (default `false`)
  lets a ragdoll's own bodies collide with each other. 2D bodies leave their own layer out of
  their masks for that.

`Ragdoll3D` keeps a `BoneSimulation3D` on its entity and a `SimulatedBone3D` child
(`"<id>_<bone>"`) per profile bone the model has, made at the bone's rest pose, with its joint
and its `drive` set from the profile and state. `Ragdoll2D` makes each bone entity a
`RigidBody2D` with a `Collider2D`, frozen as a kinematic body while the animation moves
it, and joins it to the bone above with a `PinJoint2D` entity (`"<bone>_joint"`) made where the
bone is when the ragdoll first runs, so its limits count from that pose. Its muscles set the
bodies' velocities before the step as the same implicit springs.

| `state` | Bodies |
| --- | --- |
| `"animated"` | Follow the animation (Ragdoll3D: the simulator doesn't simulate; Ragdoll2D: frozen) |
| `"active"` | Simulate, their muscles driving them toward the animation; a hit reaction's state |
| `"limp"` | Simulate with no muscles |
| `"getting_up"` | Blend back into the animation |

| Component | Fields (defaults) |
| --- | --- |
| `Ragdoll3D`, `Ragdoll2D` | `profile` `""`, `overrides` (a JSON merge patch over the profile), `state` `"animated"`, `rest_state` `"animated"` (what hit reactions and getting up end in), `strength` `1`; kept as it plays: `weakness` (by bone, 0 to 1), `reaction`, `still`, `rising` (seconds) |

Events: `ragdoll_hit` (`bone`, `impulse`), `ragdoll_fell` (`reason` `"hit"` or `"balance"`),
`ragdoll_getting_up` (`face` `"up"` or `"down"`) and `ragdoll_got_up`. `scene validate` and
exports check profiles, bones the model or tree lacks (with "did you mean"), and 2D profiles'
cone joints, 3D shapes and bones that are the `Ragdoll2D`'s own entity.

### Soft bodies

Soft bodies use Jolt's soft body: cloth, flags and anything squashy. A `SoftBody3D` simulates the
primitive mesh its entity's `Model3D` draws (a `PlaneGeometry`, `SphereGeometry`, `BoxGeometry` or
any other; model files aren't simulated yet). The mesh's vertices are welded where they meet into
points, its faces hold the points apart with springs, and Jolt's soft body moves them under gravity,
colliding with the bodies around it. The mesh then draws where its points are, with each vertex's
normal the average of the faces around it. The entity's own `Transform3D` stays put: it places the
points when the body is made, and setting it later moves every point with it and stops them.
[examples/soft-bodies](../../examples/soft-bodies/) drapes a tablecloth, flies a flag and drops a
ball full of air.

```json
"flag": {
  "components": {
    "Model3D": {},
    "PlaneGeometry": {"orientation": "z", "size": [1.2, 0.8], "subdivide_depth": 3, "subdivide_width": 5},
    "SoftBody3D": {
      "parent_collision_ignore": "pole",
      "pinned_points": [{"attachment": "pole", "offset": [0.0, 0.4, 0.0], "point": 34}]
    },
    "Transform3D": {"position": [3.0, 2.0, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `SoftBody3D` | `collision_layer` `1`, `collision_mask` `1`, `parent_collision_ignore` `null` (an entity it passes through), `simulation_precision` `5` (iterations a step), `total_mass` `1` (kilograms, shared by its points), `linear_stiffness` `0.5` (0 to 1), `shrinking_factor` `0`, `pressure_coefficient` `0`, `damping_coefficient` `0.01`, `drag_coefficient` `0`, `ray_pickable` `true`, `pinned_points` `[]`: each a `point` (a mesh vertex index), `attachment` `null` (an entity it follows) and `offset` `[0, 0, 0]` (in the attachment's space) |

- A pinned point holds still where it is. With an `attachment`, it goes where the attachment's
  global transform puts its `offset` each step, carrying the body along. Pinning a vertex pins
  every vertex welded into its point.
- `linear_stiffness`: its cube, times 100,000, is the springs' stiffness. Changing
  it, `shrinking_factor` (which shortens every spring by that share) or the mesh makes the body
  again from the mesh; other fields change in place and wake it.
- `pressure_coefficient` fills a closed mesh with air that pushes its faces out, so a sphere
  stays round. `drag_coefficient` is how hard [`WindSource3D`s'](#wind) wind pushes its faces:
  each face takes `0.5 * 1.225 * drag_coefficient * area * (n . v) * |n . v|` along its normal
  `n`, `v` the wind less the face's velocity, before each step. `ray_pickable` is kept but does
  nothing.
- An `Zone3D` with `wind_force_magnitude` blows the faces of soft bodies inside it whose layer
  its mask holds: along the face's normal, by the magnitude, the face's area and how squarely it
  faces `wind_source_path`'s -z, weakened by the distance from the source to the power of
  `-wind_attenuation_factor`.
- Layers and masks work as other bodies': a body whose mask lacks a soft body's layer pushes it
  without being pushed back, and the other way round. Soft bodies feel the project's gravity,
  not areas', and queries, motion tests and areas pass them by.
- `physics.soft_body` returns its points' bounds and places, and C++ code calls
  `physics3d::soft_body_points`. `scene validate` reports a `SoftBody3D` without a
  `Model3D`, one drawing a model file, pinned points past the mesh's vertices and
  attachments with no `Transform3D`.

### Character cloth

`Cloth3D` and `Cloth2D` follow Unreal's Chaos Cloth: cloth that
a character's skin, or a cut-out's transform, carries along, each point free to move only up to
its share of a max distance from where the skin puts it. A cape's top stays on the shoulders
while its hem swings; a skirt flares but never crosses the legs.

```json
"hero": {
    "components": {
        "Transform3D": {},
        "Model3D": {"mesh": "hero.glb"},
        "Cloth3D": {"section": "cape", "max_distance": 0.4, "backstop_radius": 0.5,
                    "backstop_distance": 0.05}
    }
}
```

| Component | Fields (default) |
| --- | --- |
| `Cloth3D` | `section` `""` (the material whose surfaces are cloth; `""` for every surface), `max_distance` `0.1` (meters at a share of 1), `max_distance_map` `"gradient"` (`"uniform"`, `"gradient"` or `"vertex_color"`), `gradient` `[0, -1, 0]` (in the model's space at rest), `vertex_color_channel` `"r"`, `backstop_distance` `0`, `backstop_radius` `0` (meters; 0 for none), `stiffness` `0.9`, `bend_stiffness` `0.2`, `long_range_attachment` `true`, `total_mass` `1`, `gravity_scale` `1`, `damping_coefficient` `0.01`, `drag_coefficient` `0`, `simulation_precision` `5`, `collision_layer` `1`, `collision_mask` `1` |
| `Cloth2D` | `texture` `""` (stretched over the sheet), `color` `[1, 1, 1, 1]`, `size` `[48, 96]` (pixels), `offset` `[0, 0]` (its top edge's middle), `columns` `4`, `rows` `8` (2 to 64 each), `max_distance` `48` (pixels), `max_distance_map` `"gradient"` (`"uniform"` or `"gradient"`), `gradient` `[0, 1]`, `stiffness` `0.9`, `bend_stiffness` `0.2`, `long_range_attachment` `true`, `total_mass` `1`, `gravity_scale` `1`, `damping_coefficient` `0.5`, `drag_coefficient` `0`, `simulation_precision` `5`, `collision_mask` `1`, `point_radius` `2`, `z_index` `0`, `sort_order_relative` `true`, `visible` `true`, `light_mask` `1`, `texture_filter` `"inherit"` |

- A `Cloth3D` makes the surfaces of its entity's model drawn with `section`'s material one Jolt
  soft body, its vertices welded by position into points. Each point is skinned as the model
  is (its skeleton as `Animator`s, `AnimationGraph`s, `Skeleton3D` and IK pose it, or
  its nodes) and may move up to its share of `max_distance` from there. The map gives the share:
  `"uniform"` all of it, `"gradient"` from 0 where the section is farthest back along
  `gradient` at rest to 1 where it is farthest along it, `"vertex_color"` a channel of the
  vertices' colors as an artist painted it. Points with no share are skinned exactly.
- The backstop is a sphere of `backstop_radius` whose surface is `backstop_distance` behind
  each point's skinned place, against its normal; points are pushed out of it, so cloth stays
  outside the body it covers. Long range attachments tether each free point to the skinned
  points nearest across the cloth.
- It collides with the bodies its mask meets, a character's `SimulatedBone3D`s and ragdolls
  included, and feels gravity times `gravity_scale`, `PhysicsField3D`s and `WindSource3D`s'
  wind by `drag_coefficient`. The model draws the section where physics put it, in place of
  its skin; mass, gravity, damping, drag and layers change without making it again.
- A `Cloth2D` is a sheet of `columns` by `rows` points hanging down its entity's y from
  `offset`, `size` across and down, carried by its entity's global transform, so a
  `Transform2D` tree's animation or a `Ragdoll2D` swings it. 2D physics steps it after the
  bodies with small steps of position-based dynamics: edges, bends and tethers keep its shape,
  each free point stays within its share of `max_distance` of where the transform puts it, and
  points keep `point_radius` from the 2D bodies its mask meets. It feels gravity,
  `PhysicsField2D`s and `WindSource2D`s' wind; the canvas draws it with its `texture` stretched
  over it, between the last two steps.
- `physics.soft_body` returns a `Cloth3D`'s points as a soft body's. `scene validate` reports a
  `Cloth3D` without a model or with a `section` the model lacks (with the closest name).
  [examples/character-cloth](../../examples/character-cloth/) swings a hero's cape in 3D and a
  cut-out's in 2D.

### Destruction

`Destructible3D` follows Unreal's geometry collections:
a static or rigid body whose mesh breaks into pieces. Its entity's `Model3D` draws a
closed mesh (a primitive mesh component or a model file), which is cut into Voronoi cells around
`pieces` points seeded by `seed` in its bounds, with Manifold's booleans as CSG shapes are; the
same seed cuts the same mesh the same way on every machine, and the cut is made once and kept
while the mesh and settings stay. [examples/destruction-3d](../../examples/destruction-3d/)
breaks a wall with a ball and a crate with `physics.break`.

```json
"wall": {
  "components": {
    "BoxGeometry": {"size": [2.0, 2.0, 0.3]},
    "Collider3D": {"shape": "box", "size": [2.0, 2.0, 0.3]},
    "Destructible3D": {"damage_threshold": 10.0, "debris_lifetime": 3.0, "mass": 20.0, "pieces": 6, "seed": 1},
    "Model3D": {},
    "StaticBody3D": {},
    "Transform3D": {"position": [-1.0, 1.0, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `Destructible3D` | `pieces` `8` (cells, 2 to 256), `seed` `0`, `damage_threshold` `0` (an impulse in newton-seconds; 0 takes the body's [physics material's](#physics-materials-and-fields) `strength`, and with none breaks only through `physics.break`), `mass` `1` (kilograms, shared by the pieces), `debris_lifetime` `0` (seconds each piece lasts; 0 keeps them) |
| `FracturePiece3D` | `pieces` `8`, `seed` `0`, `index` `0` (which piece of that cut it draws), `lifetime` `0` (seconds left; 0 keeps it) |

- A contact breaks the body when its impulse, the two bodies' reduced mass times how fast they
  close along the contact's normal, passes `damage_threshold`. The contact is let through, so
  what hit the body goes on into the pieces. Bodies break after the physics step, in the order
  their entities were made, and each is a `broken` event with its `pieces`.
- Breaking destroys the entity and makes one per piece, `<id>_1` to `<id>_<n>`, placed where it
  was: a `RigidBody3D` with the body's layers, its share of `mass` by volume and the velocity of
  its place on the body (the body's, or 0 for a static one), a `Collider3D` of the piece's
  convex hull, and copies of the `Model3D`, primitive mesh and `Surface3D`. The
  faces a cut makes draw with the entity's material too.
- A `FracturePiece3D` draws only its piece of the mesh, from the cut its `pieces` and `seed`
  name. With `debris_lifetime`, each piece's `lifetime` counts down and the piece is removed
  when it ends.
- `physics.break` breaks a body by hand, pushing its pieces out from a point; C++ code calls
  `physics3d::break_body`. `scene validate` reports a `Destructible3D` with no `StaticBody3D` or
  `RigidBody3D`, and one whose mesh can't be cut: a flat `PlaneGeometry` or `QuadGeometry`, or a model
  that doesn't close.

#### Damage profiles

A `.damage.json` file (`slash-cli schema damage`) says how a thing takes damage and breaks, after
Chaos Destruction: its material, health, what resists which kind of damage, the damage states
that change its looks, how it breaks and whether its pieces stand linked until the load through
them is too much. A `Destructible3D` or `Destructible2D` names one in `profile` and can change it
with `overrides` (a JSON Merge Patch); a file can `extends` another the same way.
[examples/destruction-profiles](../../examples/destruction-profiles/) breaks a garden wall, a
window and two 2D crates.

```json
{
  "format": 1,
  "material": "brick",
  "health": 120,
  "resist": {"fire": 0},
  "states": [{"below": 0.6, "tint": [0.8, 0.75, 0.7, 1.0]}, {"below": 0.3, "mesh": "props/wall_cracked.glb"}],
  "fracture": {"pattern": "clusters", "pieces": 10, "levels": 2, "level_pieces": 3, "fine": 0.6},
  "connected": true,
  "anchors": "bottom",
  "debris": {"lifetime": 0, "push": 1}
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `material` | `"stone"` | `wood`, `glass`, `metal`, `stone`, `concrete`, `brick`, `ceramic`, `ice`, `plastic`, `flesh`, `cloth` or `soil` (ground that never breaks but is dug into): the defaults every field it leaves out takes (`damage.check` shows them) |
| `health` | the material's | What damage takes away before it breaks |
| `resist` | the material's | What each kind of damage (`blunt`, `pierce`, `cut`, `explosive`, `fire`, `impact`) is multiplied by; a kind not named is 1 |
| `impact` | the material's | `threshold`: kilogram-meters a second (2D: kilogram-pixels) of a collision past which it does damage, `damage` health for each one past it |
| `states` | `[]` | Highest `below` (a share of its health) first: under it the body is `tint`ed (its `Surface3D`'s albedo, 2D its `Polygon2D` or `Sprite2D`'s color), drawn with `material` or drawn as `mesh` (2D: a texture) |
| `fracture` | the material's | `pattern` (`voronoi`, `impact`, `radial`, `splinters`, `slices`, `clusters`, or `none`, never breaking), `pieces`, `seed`, `levels` (how many times pieces break again; 1: never), `level_pieces`, `fine` (meters, 2D pixels, around the hit where pieces are fine and come loose; 0: a quarter of its size) and `min_size` (under which a piece breaks no more) |
| `density` | the material's | Kilograms a cubic meter (2D: a square meter of 64 pixels a side) when it is no rigid body |
| `connected` | the material's | Whether its pieces stand linked, held by `anchors` (`bottom`, `ends` of its longest level axis as a bridge's, `all` or `none`) |
| `strength`, `compression` | the material's | Newtons a square meter of a link holds (2D: a newton a pixel of edge, per 64), and how many times more it holds what stands on it |
| `debris` | `lifetime` `0`, `push` the material's | Seconds loose pieces last (0 keeps them) and meters (pixels) a second they fly from the hit |
| `deform` | the material's | How damage that doesn't break it changes its shape: `dent` (meters deep a point of blunt, impact or explosive damage pushes in), `dent_radius`, `max_dent`; `hole` (meters across a point of pierce damage shoots through), `max_hole`; `carve` (meters of radius a point of explosive damage blasts out), `max_carve`; `crater_depth` (how deep a crater is for its radius, on an `Terrain3D`). 0 does none. 2D outlines take them at 64 pixels a meter |
| `effects` | the material's | What hits and breaks leave, as Chaos's break events drive Niagara: `hit` and `break`, each with `debris` and `dust` (`amount` of particles, `lifetime` seconds, `speed` meters a second, `spread` degrees, `size` meters, `gravity` scale, `color`), `decal` (`texture`, `size` meters, `lifetime` seconds, 0 keeps it, `modulate`) `sound` (`stream`, `volume_db`, `pitch_scale`, `bus`, `lifetime`) and `vfx` (a [`.vfx.json` effect](#visual-effects) of the body's dimension, played there turned along the way out with its `strength` parameter set to how hard it was hit, 0 to 1, and freed once played); `hit_scale` is the damage at which a hit throws all its particles (fewer for less). `null` takes out one the material has |

- Damage of a kind, times its resistance, comes off `health`, and the body's `state` follows the
  states it is below; at no health it breaks where it was hit. `damaged`, `broken` and
  `collapsed` events say so.
- Each pattern places the cells' sites the same on every machine (`world::fracture_sites`):
  `impact` gathers two thirds of them within `fine` of the hit, `radial` makes rings and spokes
  around it in the plane of the body's two longest axes, `splinters` long cells along the
  longest axis, `slices` even ones across it and `clusters` pieces of several cells each.
- Pieces are `Destructible3D`s (`Destructible2D`s) of the next `level`, with health by their
  size halved each level, and break again under their own cut (a `FracturePiece3D`'s `cuts`)
  until `levels`.
- A connected profile's pieces stand frozen, linked to those they share faces with (2D: edges)
  by the area, and anchored as `anchors` says; those within `fine` of the hit, and the one hit
  at least, come loose.
  After each break the load through the links is worked out as Chaos's connection graph sends
  strain to the anchors (`world::settle_stress`: each piece's weight down a tree grown from the
  anchors, nearest first), the link worst over `strength` times its area (times `compression`
  for a piece on the one below it) gives way, again until none does, and what no link joins to
  an anchor falls.
- A profile's `impact` takes the place of `damage_threshold`: a collision past it does damage,
  and one that breaks the body is let through to its pieces (in 2D the body that hit bounces).
- Damage that leaves health changes the shape as `deform` says, after Chaos's field-driven
  damage: a 3D mesh keeps its `dents` (a patch pushed in along the hit, deepened by later blows
  nearby) and `carves` (a hole shot through along the hit, or a ball blasted out of it) in its
  own space, and draws and cuts with them (`scene3d::damaged_piece_of`). A carved or holed
  static body collides as its triangles, a rigid one as their hull. When it breaks, its damage
  goes into the cut, so each piece keeps its share of the holes, and a piece's own later damage
  is applied after its cuts. An `Terrain3D` with a `Destructible3D` (a `soil` profile) is dug into
  where a blast reaches its ground, as a bowl with a rim, kept in its `craters`. A 2D outline is
  carved, holed (opened to its edge by a slot, so it stays one polygon) and dented with
  Clipper2; parts cut off fall as debris, and the body draws as a `Polygon2D` of what is left. A
  `TileLayer2D` with a `Destructible2D` loses the cells a blast reaches.
- Cuts, shots and blasts tear cloth: `damage.apply` tears a `Cloth2D`'s edges or a
  `SoftBody3D`'s triangles within its `radius`, and cloth with a `tear_stretch` tears by itself
  where an edge is pulled past that many times its length. `torn` events say which. A `Cloth3D`
  tears the same way: its section is made again without the torn triangles, its points kept,
  and a part torn free of every point the skin holds still falls free.
- A hit at a point leaves its profile's hit effects, and a break, death or wreck its break
  effects, as entities of their own named for the body (`<id>_debris`, `<id>_dust`,
  `<id>_decal`, `<id>_sound`, numbered past those taken): a one-shot `Emitter3D` of small
  boxes (dust: fading spheres), a `Decal` facing back along the hit and an
  `SoundPlayer3D`, or in 2D a `Emitter2D` (in pixels), a `Sprite2D` and an
  `SoundPlayer2D`. Each has a `DamageEffect` that removes it when its `lifetime` runs out. A
  profile's `vfx` plays as `<id>_vfx`, a `VisualEffect3D` or `VisualEffect2D` that frees itself.
- Someone or something living (a `Ragdoll3D`, `Creature3D`, `Flesh3D`, `NpcAgent` or a model
  drawing a `.character.json` or `.creature.json` recipe; in 2D a `Ragdoll2D`, `Creature2D`,
  `Character2D` or `NpcAgent`) with a `Destructible3D` or `Destructible2D` never breaks or
  deforms: a hit strikes its ragdoll's nearest bone, and at no health its ragdoll goes limp for
  good, a creature stops (`mode` `dead`) and a `killed` event says so. A `Vehicle3D` or
  `Vehicle2D` at no health is wrecked: it stops driving and a `wrecked` event says so. An NPC's
  brain that has `health` and `dead` facts gets its health as a share of full in percent and
  whether it is dead; a creature hurt by someone (`damage.apply`'s `by`, in the `damaged`
  event) runs from them, or turns on them if it is aggressive.
- `physics_3d.break_budget` and `physics_2d.break_budget` in [`project.json`](project-format.md)
  cap the pieces breaks from impacts cut each tick: the first break of a tick always cuts, and
  those past the budget break in the ticks after, in the order they came. A 3D body's cells are
  cut on the job pool, the same pieces on any number of threads.

| Component | Fields (defaults) |
| --- | --- |
| `Destructible3D` (with a profile) | `profile` `""`, `overrides` `null`, `health` `-1` (what is left; below 0 the profile's full health), `state` `0`, `level` `0`, `dents` `[]` (`at`, `direction`, `radius`, `depth` in its mesh's space), `carves` `[]` (`from`, `to`, `radius`: a capsule taken out) |
| `FracturePiece3D` | `cuts` `[]` (the cuts that made it, each naming the piece the next cut and the `dents` and `carves` of what it cut), `group` `""` (the body it broke from), `links` `[]` (`piece` and `area` of each linked piece), `anchored` `false` |
| `Terrain3D` | `craters` `[]`: `center` (cells), `radius` (cells) and `depth` (meters before `map_scale`) of each dug |
| `Cloth2D` | `tear_stretch` `0` (how many times its length an edge stretches before it tears; 0 never), `torn` `[]` (the edges torn: from each point, row by row, the one right of it, then the one below it) |
| `SoftBody3D` | `tear_stretch` `0`, `torn` `[]` (its mesh's triangles torn out, by number) |
| `Cloth3D` | `tear_stretch` `0`, `torn` `[]` (its section's triangles torn out, by number in its surfaces' index order) |
| `DamageEffect` | `lifetime` `0` (seconds left; 0 keeps it), `body` `""` (the body whose hit or break left it) |
| `Destructible2D` | as `Destructible3D`'s, of a `StaticBody2D` or `RigidBody2D` whose outline is its `PolygonCollider2D`, else its `Collider2D`, else its `Sprite2D`'s rectangle |
| `FracturePiece2D` | `lifetime` `0`, `group` `""`, `links` `[]`, `anchored` `false` |

A broken `Destructible2D` becomes `<id>_1` to `<id>_<n>`: each a `RigidBody2D` with a
`PolygonCollider2D` of its cell (cut from the outline with Clipper2) and a `Polygon2D` drawing
its part of the body's look (its texture coordinates carried over). Without a profile, a
`Destructible2D` breaks into `pieces` Voronoi cells as a `Destructible3D` does.

### World streaming

This follows Unreal's World Partition: a world too large to keep
whole is kept as scene files, each loaded while something that streams the world in is near it.
A `StreamedScene3D` names a `.scene.json` file that names its `root` (`scene.save` takes `root`)
and the box it covers; a `StreamingSource3D` on the player or the camera streams in the cells
around its global position. [examples/world-streaming](../../examples/world-streaming/) walks a
player down a road of three cells.

```json
"middle": {
  "components": {
    "StreamedScene3D": {"load_radius": 30.0, "scene": "cells/middle.scene.json", "size": [100.0, 20.0, 100.0], "unload_margin": 10.0},
    "Transform3D": {"position": [100.0, -0.5, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `StreamedScene3D` | `scene` `""` (a `.scene.json` path), `size` `[0, 0, 0]` (meters along the world's axes, centered on the entity), `load_radius` `100` (meters), `unload_margin` `10` (meters) |
| `StreamingSource3D` | `enabled` `true` |

- Each tick, after input, multiplayer, XR and services, the `world_streaming` system
  (priority -700) measures from each enabled source to each cell's box. A cell loads when one is
  within `load_radius`, and unloads when every source is farther than `load_radius` plus
  `unload_margin`, or there is no source.
- A loaded scene's root is the entity `<id>_scene`, one of the cell's `Transform3D` children, so
  it is placed in the cell's space; its other entities are `<id>_scene/<their id>`, as an
  instanced scene's. Unloading destroys them all. Each is a `streamed_in` event (with `scene`
  and `root`) or a `streamed_out` one.
- A scene that can't load is a `stream_failed` event with the `error`, once until the cell's
  `scene` changes. Loads read the file through the project's assets, all in the tick they are
  asked for, so runs repeat.
- What streamed in is part of the world: saving a scene, snapshots and `undo` keep it as it is.
  `streaming.state` lists the cells. `scene validate` reports a `StreamedScene3D` without a
  `Transform3D`, a `scene` that is no `.scene.json` file, can't be read or names no root, and
  an ID too long for its root's.

### Wind

This follows Unreal's
`WindDirectionalSource`: a `WindSource3D` blows through the whole world along its entity's -z,
or, with `point_wind`, out from its position to `radius`. Soft bodies (by their
`drag_coefficient`), 3D particles (by their `wind_influence`) and spatial shaders (`WIND`, for
grass and leaves that lean) feel the sum of every enabled source. In 2D worlds a `WindSource2D`
does the same along its entity's x axis (the way its rotation points), in pixels per second,
for `Emitter2D` (`wind_influence`) and canvas shaders (`WIND`).
[examples/wind](../../examples/wind/) blows a meadow's grass, a banner and falling leaves.

```json
"breeze": {
  "components": {
    "Transform3D": {"rotation": [0.0, -1.5707964, 0.0]},
    "WindSource3D": {"strength": 3.0, "turbulence": 0.1}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `WindSource2D` | As `WindSource3D`, in pixels: `strength` `320` (pixels per second), `radius` `640` (pixels) |
| `WindSource3D` | `enabled` `true`, `strength` `5` (meters per second), `min_gust_amount` `0.1` and `max_gust_amount` `0.4` (shares of `strength` gusts add), `gust_frequency` `0.25` (gusts a second), `turbulence` `0.1` (a share of `strength` that wanders across the wind), `point_wind` `false`, `radius` `10` (meters, with `point_wind`) |

- The wind at a place is `strength` times one plus a gust between `min_gust_amount` and
  `max_gust_amount`, along the source's -z (or away from it, fading to nothing at `radius`),
  plus turbulence across it. Gusts travel downwind at the wind's speed, so a gust reaches a
  point 5 meters downwind of another a second later in a 5 m/s wind.
- Gusts and turbulence come from a noise of whole numbers hashed with the source's ID, eased
  with no libm, so the wind is the same bits everywhere; sources add up in the order they are
  stored.
- The `wind` system (priority -650) counts the seconds the wind has blown, from 0 when a replay
  or recording starts, and the wind follows that clock.
- `wind.sample` returns the wind at points, now or at a given time: `[x, y, z]` points in 3D,
  `[x, y]` points in 2D.
- `GpuEmitter2D` and physics bodies don't feel the wind; a
  [`PhysicsField3D` or `PhysicsField2D`](#physics-materials-and-fields)'s directional force
  pushes bodies the same way.

### Foliage

This follows Unreal's Foliage tool and its grass that parts for
characters. A `.foliage.json` file is one kind of plant or rock (grass, flowers, shrubs, bushes,
trees, moss, rocks, pebbles): what it draws, how thickly a brush paints it, how it bends in the
wind and parts for characters, whether it blocks them, can be climbed or harvested and how far it
is drawn. A `Foliage3D` or `Foliage2D` component holds the instances painted of each type, a
group per type. [`foliage.paint`](commands.md#foliagepaint) paints them,
`slash-cli schema foliage` prints the file's schema, and `scene validate` and `scene format`
take the files; exports ship them. [examples/foliage](../../examples/foliage/) paints a meadow in
both.

```json
{"format": 1, "kind": "grass", "mesh": "blade.model.json", "density": 6, "spacing": 0.15,
 "scale": [0.8, 1.2], "cull_distance": [30, 40],
 "wind": {"bend": 0.08, "sway": 0.3}, "interaction": {"radius": 0.6, "bend": 0.9}}
```

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `space` | `"3d"` | `"3d"` or `"2d"` |
| `kind` | `"grass"` | `grass`, `flower`, `shrub`, `bush`, `tree`, `moss`, `rock` or `pebble` |
| `mesh` | 3D: required | The model file drawn at each instance (`.gltf`, `.glb`, `.obj`, `.fbx`, `.blend`, `.model.json`) |
| `texture` | 2D: required | The image drawn at each instance (any texture, `.texture.json` included) |
| `size`, `origin` | `[16, 16]`, `[0.5, 1]` | 2D: pixels across and up at scale 1, and the point of the image on the ground as shares of `size` |
| `density` | `1` | Instances a brush paints per square meter (3D) or square pixel (2D) at full strength |
| `spacing` | `0` | The least distance between two instances of the type |
| `scale` | `[1, 1]` | `[min, max]` each instance is scaled between |
| `random_yaw`, `random_flip` | `true` | 3D: each turns about its up axis at random; 2D: each is mirrored at random |
| `align_to_normal`, `tilt` | `false`, `0` | 3D: stand along the ground's normal; radians each leans at random |
| `slope`, `height` | `[0, 90]`, anywhere | 3D: degrees from flat the ground may be, and world heights it grows between |
| `sink` | `0` | How far into the ground it stands |
| `cull_distance` | `[0, 0]` | 3D: meters from the camera where it starts to fade (alpha hash) and is gone; `[0, 0]` never |
| `impostor_distance`, `impostor` | `0`, `""` | 3D: past this distance it draws as `impostor`, an image facing the camera sized by the model's bounds, or without one as the model's last LOD |
| `cast_shadow` | `"on"` | 3D: as `Model3D`'s |
| `wind` | | `bend` (radians per meter a second, or per 100 pixels a second in 2D, of `WindSource3D` or `WindSource2D` wind; `0`), `sway` (the share it rocks by; `0`), `frequency` (`0.5` a second), `max` (radians at most, wind and characters together; `0.8`), `phase_spread` (the share of a cycle each instance is out of step with others at random; `1`, `0` rocks a field together), `frequency_spread` (the share each instance's frequency differs either way at random; `0`), `wave_length` (meters, or pixels in 2D, downwind between the crests of gusts rolling over a field; `0`, none), `flutter` (the share of its lean it rocks across the wind, a quarter cycle behind, so its tip goes round; `0`), `idle` (radians it rocks at its frequency in still air, in a way of its own; `0`). [`foliage.sway`](commands.md#foliagesway) measures and tunes them |
| `interaction` | | `radius` (how near a body's middle has to come; `0`, never), `bend` (radians a body at its foot pushes it by; `0.8`), `stiffness` (`40` per second squared), `damping` (`8` per second) |
| `collision` | none | `shape` (3D `capsule`, `sphere`, `cylinder`, `box`; 2D `circle`, `rectangle`, `capsule`; `none`), `radius` (`0.25`), `height` (`2`), `size`, `offset` (default: standing on the ground), in the instance's space, scaled with it |
| `climbable` | `false` | Characters may climb it; `foliage.get` says so |
| `harvest` | none | `item` and `amount` (`1`): what [`foliage.harvest`](commands.md#foliageharvest) gives |
| `vfx` | `{}` | Effects its instances play: a `.vfx.json` recipe for `foliage_parted` and `foliage_harvested` ([effects from the tools](#effects-from-the-tools)) |

| Component | Fields (defaults) |
| --- | --- |
| `Foliage2D` | `groups` `[]` (each `{"type": ".foliage.json file", "instances": [x, y, rotation, scale, ...]}`, four numbers an instance in the entity's space, a negative scale mirrored), `modulate` `[1, 1, 1, 1]`, `collision_layer` `1`, `collision_mask` `1`, `z_index` `0`, `sort_order_relative` `true`, `visible` `true`, `light_mask` `1`, `texture_filter` `"inherit"` |
| `Foliage3D` | `groups` `[]` (each `{"type": ".foliage.json file", "instances": [x, y, z, rx, ry, rz, scale, ...]}`, seven numbers an instance in the entity's space, rotations in radians in YXZ), `layers` `1`, `collision_layer` `1`, `collision_mask` `1`, `lod_bias` `1` |

- Each instance leans as the wind at its foot says, rocked by `sway` with a phase and frequency
  of its own (by `phase_spread` and `frequency_spread`), later the further downwind it stands by
  `wave_length`, fluttered across the wind and rocked in still air by `idle`, plus the push of
  characters, held within `wind.max`. 3D instances turn about their foot; a 2D
  instance's corners lean over by their height above its origin.
- The `foliage` system (priority 970, after physics) has `CharacterMover3D`, `RigidBody3D` and
  `WheeledBody3D` entities push the `Foliage3D` instances within `interaction.radius` over
  (`CharacterMover2D` and `RigidBody2D` the `Foliage2D` ones; 2D pushes are sideways), and each
  springs back by its `stiffness` and `damping`, substepped at 240 Hz. The springs are reset with
  the world's state, so replays repeat.
- Instances of a type with a `collision` shape are one static body of the entity's (unless the
  entity is a body itself): 3D on Jolt with a sub-shape per instance, 2D on Box2D as polygons
  (circles and capsules as 12-sided ones). `physics.raycast` returns the `instance` it hit as
  `[group, index]`.
- 2D instances draw by their foot's height, lowest last, so nearer plants cover farther ones.
- Problems (a missing type file, a type of the other space) are reported at
  `/components/Foliage3D/groups/<n>/type` by `frame.summary` and drawing.

### Hair and fur

This follows Unreal's Groom and its Chaos-driven strand simulation. A
`.groom.json` file says how strands grow over a surface (how many, how long, how thick, standing
up or combed down, clumped and curled, their colors and the maps that vary them), how they draw
(thin strands, cards or fur shells) and how they move. A `Hair3D` grows its groom over
the model its entity's `Model3D` draws, a `Hair2D` along a line in its own space. A few
guide strands are simulated; the strands drawn follow the nearest guide.
[`hair.get`](commands.md#hairget) reads them, `slash-cli schema groom` prints the file's schema,
and `scene validate` and `scene format` take the files; exports ship them.
[examples/hair-and-fur](../../examples/hair-and-fur/) grows hair on a head, fur on a creature and
a mane in 2D.

```json
{"format": 1, "render": "strands", "guides": 24, "density": 4000, "segments": 6,
 "length": 0.22, "lift": 0.1, "comb": [0, -1, -0.4], "clumping": 0.5,
 "curl_radius": 0.004, "curl_turns": 2,
 "root_color": [0.18, 0.11, 0.06, 1], "tip_color": [0.42, 0.28, 0.15, 1],
 "simulation": {"stiffness": 0.15, "tip_stiffness": 0.02, "damping": 2}}
```

Lengths are meters in 3D and pixels in 2D; a 2D file's defaults (in brackets) are in pixels.

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `space` | `"3d"` | `"3d"` or `"2d"` |
| `render` | `"strands"` | `"strands"` (ribbons facing the camera, narrowing to their tips), `"cards"` (a ribbon `card_width` wide per guide, facing the surface, with `texture`) or `"shells"` (3D: `shell_count` layers of the surface raised along its normals) |
| `guides` | `32` | Strands simulated, spread over the surface by area (2D: along the line) |
| `density`, `max_strands` | `2000` (`1`), `4096` | Strands drawn per square meter of surface (2D: per pixel of line), at most `max_strands` |
| `segments` | `6` | Points along a strand after its root |
| `length`, `length_variation` | `0.1` (`24`), `0.2` | A strand's length, and the share it may be shorter at random |
| `length_map`, `density_map`, `color_map` | `""` | Images over the surface's texture coordinates (2D: along the line, their middle row): red scales the length (0 grows none), red keeps a strand by its value, and the color multiplies the strands' |
| `root_color`, `tip_color` | brown | The strands' color at the root and at the tip |
| `width`, `tip_width` | `0.002` (`1.5`), `0.0005` (`0.5`) | A strand's width at its root and its tip, no wider than the root |
| `lift`, `comb` | `1`, `[0, -1, 0]` (`[0, 1, 0]`) | How far strands stand out along the surface's normal (1) rather than turning toward `comb` (0), a direction in the model's (2D: the entity's) space |
| `clumping` | `0.3` | 0 to 1: how far strands gather toward their guide at the tip |
| `curl_radius`, `curl_turns` | `0`, `0` | How far strands curl about their way, and how many times along it (2D: in the plane) |
| `seed` | `0` | Varies where guides and strands grow |
| `card_width`, `texture` | `0.02` (`6`), `""` | Cards: a ribbon's width and its image, alpha cutting it out |
| `shell_count`, `shell_tiling` | `16`, `8` | Shells: layers, and how often the fur's pattern repeats over the texture coordinates |
| `roughness`, `anisotropy`, `specular` | `0.45`, `0.8`, `0.5` | 3D: the hair shading of `Surface3D`, the highlight stretched across the strands |
| `simulation` | | `enabled` (`true`), `stiffness` (`0.5`, the pull back toward the groomed shape at the root), `tip_stiffness` (`0.05`, at the tip), `bend_stiffness` (`0.2`), `damping` (`2` per second), `gravity_scale` (`1`), `drag_coefficient` (`1`, how hard the wind carries it), `point_radius` (`0.002` (`1`), how far points keep from colliders), `precision` (`4` small steps a physics step) |

| Component | Fields (defaults) |
| --- | --- |
| `Hair2D` | `groom` `""`, `root_line` `[[-8, 0], [8, 0]]` (points in the entity's space; strands stand to the line's left as drawn, so up for a line drawn left to right), `modulate` `[1, 1, 1, 1]`, `simulate` `true`, `collide` `true`, `z_index` `0`, `sort_order_relative` `true`, `visible` `true`, `light_mask` `1`, `texture_filter` `"inherit"` |
| `Hair3D` | `groom` `""`, `section` `""` (the material whose surfaces it grows on; `""` all of them), `visible` `true`, `simulate` `true`, `collide` `true`, `cast_shadow` `"on"` |

- Guides grow once per groom, model, section and maps, and grow again when any of them change.
  Each guide's root is carried by the skin where it grows (the blend of its joints' moves, after
  the entity's transform); a strand drawn follows its guide from its own root.
- 3D and 2D physics step the guides in their step, after the bodies have moved, with small steps
  of position-based dynamics: gravity, the wind of `WindSource3D`s or `WindSource2D`s,
  [physics fields](#physics-materials-and-fields), a pull toward the groomed shape that weakens
  from root to tip, bending, follow-the-leader lengths, and the sphere, capsule and box shapes
  (2D: circle, capsule and rectangle) under the topmost entity of the hair's tree, except a
  `CharacterMover3D`'s or `CharacterMover2D`'s. Without `simulate`, the hair keeps its groomed
  shape. Drawing goes between the last two steps.
- Strands and cards draw with the groom's colors as vertex colors, lit as `Surface3D`'s
  anisotropic hair; shells draw a layer each over the skinned section, each layer cutting the
  fur's pattern out by alpha scissor at its height and leaning as the nearest guide's tip moved.
- A groom that can't grow (a missing file, a 2D groom on a `Hair3D` or the other way,
  no model, a section the model lacks) is reported at `/components/Hair3D/groom` or
  `section` by `scene validate`, and at `/components/Hair2D/groom` by `frame.summary`.

### Characters

This follows Unreal's MetaHuman Creator and Mutable: a
`.character.json` recipe says a person's body, face, hair, clothing and props, and both
dimensions build it. A `Model3D` whose `mesh` names the file draws it as a rigged humanoid
model, as any model; a `Character2D` draws it as a side-view cut-out of `Polygon2D` parts.
[`character.generate`](commands.md#charactergenerate) writes new ones unlike the project's others,
[`character.check`](commands.md#charactercheck) holds them to the storyboard's `character_rules`,
and [`character.place`](commands.md#characterplace) puts one in a scene. `slash-cli schema
character` prints the schema, `scene validate` and `scene format` take the files, and exports ship
them. [examples/character-design](../../examples/character-design/) designs a cast.

```json
{"format": 1, "name": "Hero", "role": "player",
 "body": {"height": 1.82, "build": 0.7, "shoulders": 1.15, "skin": [0.78, 0.6, 0.44]},
 "face": {"beard": "stubble"},
 "hair": {"style": "short", "color": [0.06, 0.06, 0.06]},
 "clothing": [{"kind": "shirt", "color": [0.63, 0.13, 0.13]},
              {"kind": "pants", "color": [0.35, 0.23, 0.13]},
              {"kind": "boots", "color": [0.06, 0.06, 0.06], "material": "leather"},
              {"kind": "cape", "color": [0.13, 0.25, 0.63], "cloth": true, "length": 0.8}],
 "props": [{"model": "props/sword.model.json", "point": "right_hand",
            "rotation": [1.5708, 0, 0]}]}
```

Colors are `[r, g, b]` or `[r, g, b, a]` from 0 to 1. Proportions are 1 for an average adult's,
from 0.5 to 1.5.

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `extends` | | A `.character.json` file this one changes, as a JSON Merge Patch: objects merge, other values (`clothing` and `props` included) replace; at most 8 deep |
| `name`, `role`, `faction` | `""`, `"npc"`, `""` | Who it is, `"player"` or `"npc"`, and a storyboard faction's ID |
| `seed` | none | A whole number from 0: the seed `character.generate` made it with, for the record. Building ignores it, and `character.sheet` shows it in its title row. A recipe that `extends` another takes its seed, as it takes any field it doesn't set |
| `body` | | `height` (`1.75` meters to the top of the head, 0.4 to 3), `build` (`0.5`, 0 slight to 1 heavy), `head`, `neck`, `shoulders`, `hips`, `arms`, `legs` (`1`), `skin`, `muscle` (`0.5`, 0 to 1: how big its muscles are) and `fat` (`0.3`, 0 to 1: how thick the fat over them is, which softens how much they show) |
| `face` | | A [face](#faces): a `.face.json` file's fields inline, with `from` naming a `.face.json` file they are a merge patch over |
| `vfx` | `{}` | Effects it plays: a `.vfx.json` recipe by world event about it ([effects from the tools](#effects-from-the-tools)) |
| `hair` | | `style` (`"short"`; `"none"`, `"long"`, `"ponytail"`, `"bun"` or `"mohawk"`), `color`, `length` (`0.5`, how far long hair and ponytails hang) and `groom` (a [`.groom.json`](#hair-and-fur) file grown over the model's `"scalp"` in place of the style; 3D only) |
| `clothing` | `[]` | Up to 16 garments from the skin out, each over the ones before: `kind`, `color`, `material` (`"cloth"`, `"leather"`, `"metal"`, `"silk"` or `"fur"`, which set its roughness and metallic), `length` (`1`: sleeves, legs, hems and boots' shafts), `loose` (`0`, how far it stands off the body) and `cloth` (capes, coats, robes, dresses and skirts: simulated as cloth) |
| `props` | `[]` | Up to 8 models held or worn, one a point: `model` (any model file), `point` (`"right_hand"`, `"left_hand"`, `"back"`, `"hip_left"`, `"hip_right"` or `"head_top"`), `position` (meters), `rotation` (radians, YXZ) and `scale` |

Garment kinds and what they cover: `shirt` (torso, sleeves by `length`), `jacket`, `coat` and
`robe` (torso and arms; coats and robes also hang below the waist by `length`), `dress` (torso
and a skirt), `skirt`, `pants` (to the ankle by `length`), `shorts`, `boots` (feet and a shaft by
`length`), `shoes`, `gloves`, `hat` (a brim and a crown `length` tall), `hood`, `helmet`, `cape`
(behind, from the shoulders down by `length`), `belt`, `armor` (a plate over the torso and
shoulder guards) and `scarf`. Two garments can't cover the same place (a shirt and a dress, a
jacket and a coat, pants and a skirt, boots and shoes, a hat and a hood), only one garment may be
cloth, and only one prop may be at a point; `scene validate` reports each at its pointer.

- **The model** is a skeleton of all 56 bones of the humanoid profile, in its order
  (`Root`, `Hips`, `Spine`, `Chest`, `UpperChest`, `Neck`, `Head`, `LeftEye`, `RightEye`,
  `Jaw`, and `Left`/`Right` `Shoulder`, `UpperArm`, `LowerArm`, `Hand`, the thumb's
  `ThumbMetacarpal`, `ThumbProximal` and `ThumbDistal`, each finger's (`Index`, `Middle`,
  `Ring`, `Little`) `Proximal`, `Intermediate` and `Distal`, `UpperLeg`, `LowerLeg`, `Foot` and
  `Toes`), then a twist bone along each limb (`<side>UpperArmTwist`, `LowerArmTwist`,
  `UpperLegTwist`, `LowerLegTwist`). Each bone is turned as the profile's is, then onto the
  next bone, so its y runs down the limb as in [retargeted](#retargeting) models, and
  animations retarget onto it. Its arms hang 12 degrees out, palms in. The body and hair are
  primitive meshes placed and stretched over the recipe's measures, facing +z with the feet at
  0, and the head is its [face](#faces)'s sculpt: hands with a palm and three phalanges a
  finger, eyeballs (white, iris and pupil) on the eye bones under the sculpt's lids, the lips,
  teeth and a tongue split between the head and jaw.
  Skin bends smoothly: each limb is weighted to its bone, half to the next at each joint, the
  trunk blended down the spine, and the upper arm and thigh near their tops and the forearm and
  shin near their ends to the twist bones. Each garment is the body's shape it covers a little
  further out (more when loose, more for each later layer). Materials are named for what they
  draw: `skin`, `eye_white`, `eyes` (the irises), `pupil`, `lips`, `brows`, `mouth`, `teeth`,
  `tongue`, `hair` (with the beard), `scalp` (with a groom), each garment's kind (a cloth garment's free part, its fitted
  part `<kind>_fitted`), and the props' own. The points are nodes under their bones, unturned
  at rest, which `BoneSocket3D` follows by name.
- **Its animations** are hand poses and the jaw, one key each, to play or blend over others:
  `relaxed_left`, `fist_left`, `grip_left` and `point_left` (and `_right`), which curl the
  fingers and thumb toward the palm, and `jaw_open`; and two loops, `idle` (2 s) and `walk`
  (1 s), each with a key every eighth of the loop and its end equal to its start. The model
  faces +z, and the left side is +x. In `idle` the spine and chest breathe 2° back and forth and
  the arms, hanging 6° out from the body, sway 2°. In `walk` the left leg is farthest forward a
  quarter of the way through and the right half a loop behind (the upper legs swing ±25°); each
  knee bends back 0 to 40° only while its leg swings forward; the upper arms swing ±20° against
  the legs on their side; and the hips sink 2% of the height at each contact and rise to their
  rest as the legs pass, twice a loop. A `.glb` of the character, written by
  [`model.export`](commands.md#modelexport) or by [`character.sheet`](commands.md#charactersheet),
  holds the loops as `idle-loop` and `walk-loop`, so they loop when the file is loaded, and
  `character.sheet` also draws both as sprite frames.
- **The 2D cut-out** is seen from the side, facing right (`flip_h` faces left): bones `pelvis`,
  `chest`, `head` (its outline the face sculpt's profile, with an ear, eye, brow and upper lip)
  with its `jaw` (the chin below the lips' seam, lower lip and beard) and `eye` (the iris), and
  `upper_arm`, `lower_arm`, `hand` with its `fingers`, `index` and `thumb`, `upper_leg`,
  `lower_leg` and `foot`, each `_back` (behind the body, a shade darker) and `_front`. The
  `character_2d` system (priority 880) keeps each as a child entity `<id>_<bone>` with a
  `Transform2D` placed where the cut-out puts it and a `Polygon2D` of its shapes,
  `pixels_per_meter` big, and makes them again when the recipe changes; after that their
  transforms are animations' and ragdolls' to move. While a `Character2D`'s `look_at`,
  `jaw_open`, `hand_front` or `hand_back` is set, the system poses those parts each tick: the
  iris moves toward the entity looked at, the jaw turns down (0.4 radians open) and the fingers
  curl back toward the palm (`"open"`, `"relaxed"`, `"grip"`, `"fist"`, or `"point"` with the
  index straight), turned the way it faces; unset, they go back to rest. Props draw only in 3D.
  `world::cutout_cycle(recipe, "idle" or "walk", seconds)` gives the same two loops for the
  cut-out, as the rotations (radians, counterclockwise, a hanging limb swinging forward is
  positive) and the pelvis's rise (meters) of its bones, seen from the model's right side (the
  `_front` limbs are the model's right ones), from the angles in `world::cycle_angles` that the
  3D clips are keyed by too. A track in an `Animator`'s library with a `target` mapped to a part
  (`"targets": {"leg": "<id>_upper_leg_front"}`) turns it with `Transform2D/rotation` as it does
  any entity.

- **Its anatomy** is a skeleton and muscles under the skin, after Chaos Flesh, sized by the
  recipe's measures and its body's `muscle` and `fat`, the same in both dimensions. The bones are
  tapered capsules of 20 kinds (`skull`, `mandible`, `cervical_spine`, `thoracic_spine`,
  `lumbar_spine`, `ribcage` (eight ribs a side), `sternum`, `pelvis`, `sacrum`, `clavicle`, `scapula`, `humerus`, `radius`, `ulna`, `hand`,
  `femur`, `patella`, `tibia`, `fibula`, `foot`), each on the rig bone that moves it. The muscles
  are 28 kinds, each a spindle from its origin to its insertion that stays outside the bone it
  rests on: `deltoid`, `biceps`, `triceps`, `brachialis`, `brachioradialis`, `forearm_flexors`,
  `forearm_extensors`, `pectoralis`, `latissimus`, `trapezius`, `rhomboids`, `rectus_abdominis`,
  `external_oblique`, `erector_spinae`, `gluteus_maximus`, `gluteus_medius`, `rectus_femoris`,
  `vastus_lateralis`, `vastus_medialis`, `biceps_femoris`, `semitendinosus`, `adductors`,
  `gastrocnemius`, `soleus`, `tibialis_anterior`, `sternocleidomastoid`, `masseter` and
  `temporalis`, named `<kind>_left` and `_right` (`_back` and `_front` in 2D, where a pair in the
  middle of the body keeps only the front one) and in groups (`shoulder`, `arm`, `chest`,
  `back`, `core`, `hip`, `thigh`, `calf`, `neck`, `jaw`). A model drawn as
  `"<file>.character.json::skeleton"` is the bones alone, material `bone`, and
  `"::muscles"` adds the muscles (`muscle`, their tendons `tendon`), both on the same rig as the
  character's own model, so its animations, `Skeleton3D` and modifiers move them, and a
  `Flesh3D` on it shows the muscles themselves bulge and jiggle.
- **Flesh** makes the muscles soft bodies under the skin. Each muscle is rings of points (six
  round a center in 3D, three across in 2D) joined into tetrahedra (triangles in 2D), its end
  rings held where its origin's and insertion's bones carry them. The `flesh_3d` and `flesh_2d`
  systems (priority 957, after physics and ragdolls) step each enabled `Flesh3D` on a character's
  `Model3D`, and each `Flesh2D` on a `Character2D`, from where its posed bones are, as
  Chaos Flesh's XPBD solver does: each element keeps its shape (stiffness) and volume, the
  fibers pull by the muscle's activation, each point springs toward the shape the muscle takes
  between its moved ends (shorter is thicker, and an active muscle thicker in its belly) and
  stays outside its bone, and the body's own acceleration (its root's motion, felt the other way)
  makes the flesh lag and jiggle. A muscle's activation is the larger of `activation` and its
  entry in `muscles` (by name, kind or group), plus, when `automatic`, how far it is shorter
  than at rest. The skin follows: each vertex of the model's skinned surfaces (each point of a
  cut-out part's `Polygon2D`) is bound at rest to the two muscles nearest it under its own part
  and moves as they move from where its bones alone carry them, less under thicker fat; the
  renderer adds it after skinning, eased between ticks. A `Flesh2D`'s `view` shows `"muscles"`
  or `"skeleton"` over the cut-out as a child `<id>_anatomy` with a `Polygon2D`.
  [`flesh.get`](commands.md#fleshget) reads the muscles as they are.
  [examples/character-anatomy](../../examples/character-anatomy/) flexes a strong arm.

| Component | Fields (defaults) |
| --- | --- |
| `Flesh3D` | `enabled` `true`, `stiffness` `0.5` (0 soft to 1 firm), `damping` `0.5`, `jiggle` `0.5` (how far and long flesh swings after the body moves), `activation` `0` (every muscle's), `automatic` `true`, `muscles` `{}` (activations by muscle name, kind or group), `substeps` `4` (1 to 16) |
| `Flesh2D` | `Flesh3D`'s, and `view` `"skin"` (`"muscles"` or `"skeleton"` drawn over the cut-out) |
| `Character2D` | `recipe` `""`, `pixels_per_meter` `100`, `flip_h` `false`, `look_at` none, `jaw_open` `0`, `hand_front` `""`, `hand_back` `""`, `expressions` `{}` (ARKit's [expression shapes](#faces) by name, 0 to 1) |
| `Polygon2D` | `polygon` `[]` (points in its space), `polygons` `[]` (lists of indices into it, each drawn as its own polygon; empty draws `polygon` whole), `color` `[1, 1, 1, 1]`, `vertex_colors` `[]` (a color a point, else `color`), `offset` `[0, 0]`, `texture` `""`, `uv` `[]` (texture pixels a point, else the point itself), `tint` `[1, 1, 1, 1]`, `sort_order` `0`, `sort_order_relative` `true`, `visible` `true`, `light_layers` `1`, `filter` `"inherit"`, `skeleton` none and `bone_weights` `[]` (its [2D skeleton](#2d-skeletons)) |

The storyboard's `character_rules` entries (in `storyboard/design.json`) cover the recipes in
their links, or every one with neither links nor refs: `silhouette_difference` (how different, 0
to 1, each one's outline, front or side, must be from every other's: 1 less the share of cells
they cover together), `color_difference` (how far apart, in Oklab times 100, each one's main
colors must be: each color covering a twentieth of the model or more, its distance to the other's
nearest by its share, the larger way), `min_height`, `max_height`, `palette` (a palette entry
skin, hair and clothing colors keep to, within its `tolerance`) and `max_props`. Without one,
outlines 0.05 apart and colors 5 apart tell characters apart.

### Faces

Faces follow Unreal's MetaHuman Creator: a `.face.json` file (`slash-cli schema
face`), or a character recipe's `face`, sculpts a head from named controls, carves at its
landmarks and blends of other faces, in a style that fits the game's look, and both dimensions
draw it: a character's 3D head is the sculpt, and its 2D cut-out's head the sculpt's profile.
`scene validate` and `scene format` take the files, and exports ship and check them.

```json
{"format": 1, "name": "Rook", "extends": "faces/base.face.json",
 "blend": [{"face": "faces/elder.face.json", "weight": 0.3}],
 "controls": {"nose.length": 0.6, "nose.hook": 0.5, "jaw.angle": 0.8, "cheeks.hollow": 0.4,
              "brow.ridge": 0.7, "eyes.depth": 0.5, "definition": 0.6},
 "carves": [{"kind": "crease", "at": "cheek_left", "offset": [0.05, 0.1], "length": 0.2,
             "angle": 70, "depth": 0.8}],
 "brows": {"thickness": 0.8, "shape": "angled"}, "beard": "stubble",
 "eyes": [0.25, 0.4, 0.3], "asymmetry": 0.3, "seed": 11}
```

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` (files only) |
| `head` | `"procedural"` | `"procedural"` (today's sculpted sphere grid) or `"standard"` (the joined ICT + Momentum scan-based base head). With `"standard"`, own procedural-only fields (`eye_size`, `eye_spacing`, `nose`, `ears`, `style`, `controls`, `carves`) are validation errors; inherited ones from a procedural parent are dropped with one warning naming the parent file |
| `baked` | `""` | Path to a baked `.head.glb` written by exports; valid only when `head` is `"standard"` |
| `shape_space` | `""` | Optional `.shapes.json` learned shape space for a `"standard"` head |
| `identity` | `{}` | Shape-mode weights in standard deviations (`ict_000..099`, `mhr_head_00..19` or `mode_00..`); values past ±3σ build with a warning |
| `regions` | `{}` | Region slider values in each slider's real unit (`mm` or `deg`, 147 sliders in 11 families; individual sliders are decoupled within their family to ≤ 0.2 units over `±safe_limit`) or any of the 46 procedural control names as aliases (`-1` to `1` mapped to each target slider's `±safe_limit`, capped at `±3σ`; composite and cross-family aliases such as `definition` combine their target sliders without cross-family decoupling); values past ±3σ (or aliases past ±1) build with a warning |
| `drags` | `[]` | Up to 64 `{"landmark", "offset_mm": [x, y, z]}` targets on the 76 standard landmarks, solved in shape-mode space (merged by landmark across `extends`) |
| `sculpt` | `""` | Optional `.glb` carrying one morph target on the base vertex count for per-vertex offsets beyond the identity modes |
| `maps` | `{}` | Optional texture overrides for a `"standard"` head: `albedo`, `normal`, `roughness`, `scatter`, `cavity`, `displacement` |
| `tone` | `{}` | Painted skin pigment shares for a `"standard"` head, each 0 to 1: `melanin` (`0.25`), `eumelanin` (`0.7`), `blood` (`0.5`) |
| `age` | `35` | Apparent age in years (18 to 90) for painted skin detail on a `"standard"` head |
| `iris` | `{}` | Standard-head eye appearance: `pupil` (`0.35`), `limbal_ring` (`0.6`), `veins` (`0.3`), optional `texture` and `sclera_texture` |
| `lashes` | `{}` | Standard-head lash groom: `length_mm` (`9`, 0 to 25), `curl` (`0.4`), `clumping` (`0.3`), `density` (`1`) |
| `extends` | | A `.face.json` file this one changes, as a JSON Merge Patch (objects merge, `drags` merge by landmark, `carves` replace); at most 8 deep. A character's inline face says `from` instead |
| `name` | `""` | What it is called |
| `blend` | `[]` | Up to 8 `{"face", "weight"}` presets whose controls, `identity` and `regions` mix by weight (divided by their sum when over 1) under this face's own, which add to them |
| `controls` | `{}` | Procedural sculpt controls, each -1 to 1, 0 an average adult's (below); use `regions` on `"standard"` heads |
| `carves` | `[]` | Procedural only. Up to 32: `kind` (`"dent"` or `"bump"` round a point, `"crease"` or `"ridge"` along a line), `at` (a landmark, below), `offset` (`[0, 0]`, across toward the face's left and up, in half the head's width and height), `radius` (`0.06`), `depth` (`0.5`, -1 to 1; 1 is 5% of the head's depth), `length` (`0`, a crease's or ridge's), `angle` (`0` degrees from across) and `mirror` (`false`) |
| `style` | `"realistic"` | Procedural only: `"realistic"` (fine detail, 80 rings of 112 segments), `"stylized"` and `"painterly"` (controls exaggerated, smoother), `"toon"` (eyes half again as big, a small nose, little detail) or `"low_poly"` (14 rings of 20, flat shaded, the eyes set in the skin) |
| `eyes`, `lips` | | The irises' and lips' colors |
| `eye_size`, `eye_spacing`, `nose`, `ears` | `1` | Procedural only. Overall sizes, 0.5 to 1.5 |
| `brows` | | `color` (the hair's, darkened), `thickness` (`0.5`, 0 for none) and `shape` (`"soft"`, `"straight"`, `"arched"` or `"angled"`) |
| `beard` | `"none"` | `"stubble"`, `"short"` or `"long"`, in the hair's color, grown out from the sculpt's jaw, chin and upper lip |
| `asymmetry`, `seed` | `0`, `0` | How far the sides differ (0 to 1): eyes, brows, cheeks, the nose and mouth a little off, as `seed` picks |
| `skin` | | The 3D head's skin detail, each 0 to 1: `pores`, `blotches` (uneven color and flush) and `oil` (a shine on the forehead, nose and chin), each the style's when left out, and `wrinkles` (`0`: the forehead's lines, crow's feet, the folds from the nose and under the eyes); `resolution` is the maps' width (`256`, `512`, `1024`, `2048`, `4096` or `8192` on procedural heads; `512`, `1024`, `2048`, `4096` or `8192` — default `2048`, square — on `"standard"` heads), the style's when left out on procedural heads |
| `marks` | `[]` | Up to 64 marks on the skin (below): `kind`, `at` (a landmark, `"cheek_left"`), `offset`, `size` and `length` (in half the head's width, `0` for the kind's own), `angle` (degrees from across), `color` (the kind's own when left out), `amount` (`1`, how strong), `age` (`0` fresh to `1` old), `pattern`, `mirror` (`false`) and `seed` |

Learned shape spaces live in `.shapes.json` (`slash-cli schema shapes`, validated and formatted by
`scene validate`, `scene format` and `project validate`): `format` (`1`), `base` (the face base
cache key the space was learned on; mismatched keys are refused at `/shape_space`), `glb` (companion
`.shapes.glb` holding one morph target per mode), `modes` (`[{name, sigma_mm}]`, unique mode names
such as `mode_00`), and optional `skin.regions` per-region pigment/pore/gloss statistics.

The controls: `head.width`, `head.length`, `head.height`, `forehead.height`, `forehead.slope`,
`brow.height`, `brow.ridge`, `brow.tilt`, `eyes.size`, `eyes.spacing`, `eyes.height`,
`eyes.depth`, `eyes.tilt`, `eyes.openness`, `eyes.hooded`, `nose.length`, `nose.width`,
`nose.bridge`, `nose.tip`, `nose.upturn`, `nose.nostrils`, `nose.hook`, `cheeks.bones`,
`cheeks.fullness`, `cheeks.hollow`, `mouth.width`, `mouth.height`, `mouth.corners`,
`lips.upper`, `lips.lower`, `lips.protrusion`, `philtrum.depth`, `jaw.width`, `jaw.angle`,
`chin.length`, `chin.width`, `chin.protrusion`, `chin.cleft`, `ears.size`, `ears.angle`,
`ears.height`, `face.length`, `face.width`, `temples`, `definition` (angular, defined features;
-1 softens them all) and `neck.width`; each schema entry says what 1 does. The landmarks:
`crown`, `forehead`, `glabella`, `brow_left`/`_right`, `eye_left`/`_right`, `temple_left`/`_right`,
`nose_bridge`, `nose_tip`, `nostril_left`/`_right`, `cheekbone_left`/`_right`,
`cheek_left`/`_right`, `upper_lip`, `lower_lip`, `mouth_corner_left`/`_right`, `chin`,
`jaw_left`/`_right`, `ear_left`/`_right` and `back`.

The sculpt (`world::sculpt_head` in `slash/world/face.hpp`) is a grid of rings round the head,
denser over the face, each vertex moved out or in by soft bumps and grooves at the landmarks
(the brow ridge, sockets, nose, philtrum, cheekbones, lips, chin, the corners of the jaw and the
carves) after the skull, jaw and face are stretched as the controls say. The eyelids wrap the
eyeballs, the eyes' openings tucked behind them, and the lips' seam is tucked into the mouth
and split in two (the lower lip's corners on it are copies that move with the jaw), so the jaw
opens it over the teeth. Each triangle is skin, lips, brows or the inside of the mouth, which
draw with their own materials (or, with skin maps, skin, lips and the mouth's walls with the
maps), and the beard grows out over the triangles it covers. It is
built with integer hashes and `slash::exp`, so a face sculpts the same bits everywhere.

The skin is MetaHuman's too: a 3D head draws with skin maps laid over the sculpt's uvs
(`world::face_skin_maps`), an albedo, a tangent-space normal map and a roughness map, made in
code with integer noise, so they are the same bytes everywhere. They carry the style's pores,
blotches and shine (`realistic` most, `stylized` and `painterly` less; `toon` and `low_poly`
none, and no maps at all unless the face has marks or asks for detail), the `skin`'s wrinkles,
the lips' color with a smooth outline and fine lines, and the marks. Marks follow the sculpt's
carves, at a landmark and offset, turned by `angle`:

| `kind` | Draws |
| --- | --- |
| `mole` | A dark, slightly raised spot |
| `freckles` | Scattered small spots over `size`, as dense as `amount` |
| `scar` | A raised, shiny line (`length`), pink when fresh and pale when old; `"stitched"` adds the stitches |
| `wound` | An open, wet cut (`length`) with a dark middle and swollen edges, drying to a scab as it ages; `"stitched"` stitches it |
| `burn` | A mottled patch, raw red when fresh and pale and shiny when old |
| `bruise` | A soft blotch, purple when fresh, then green and yellow as it ages |
| `rash` | Small raised red bumps over a flush |
| `birthmark` | A soft patch with a ragged edge, as `seed` picks |
| `tattoo` | Ink in a `pattern`: `stripes`, `chevron`, `dots`, `ring`, `star`, `spiral`, `teardrop`, `cross` or `lines` (the default), fading and blurring as it ages |
| `paint` | Matte face paint in a `pattern`: those, or `band` (the default, across the face), `mask` (round the eyes) or `half` (the face's side) |

A character's 2D cut-out draws the marks on the side its profile shows (the face's left and its
middle; `mirror` brings a right-side mark round) as polygons over its head, those below the lips
on its jaw, clipped to the outline (`world::face_marks_2d`).

Every sculpt carries ARKit's 52 expression shapes, as MetaHuman faces do, so face capture
(Live Link Face, an `XRFaceTracker`) and animations drive any face, whatever its controls: a
character's 3D model has them as blend shapes (set `Model3D.blend_shapes`, play blend
shape tracks, or follow a tracker with `XRFace3D`), and a `Character2D`'s `expressions`
pose its profile. They are made from the sculpt, so a hooded eye blinks and a wide mouth smiles
as itself: `eyeBlinkLeft`/`Right`, `eyeLookDown`/`In`/`Out`/`Up` (the lids follow the gaze),
`eyeSquint`, `eyeWide`, `jawForward`, `jawLeft`, `jawRight`, `jawOpen` (the chin, lower lip,
lower teeth and tongue turn about the jaw's hinge), `mouthClose`, `mouthFunnel`, `mouthPucker`,
`mouthLeft`, `mouthRight`, `mouthSmile`, `mouthFrown`, `mouthDimple`, `mouthStretch`,
`mouthRollLower`/`Upper`, `mouthShrugLower`/`Upper`, `mouthPress`, `mouthLowerDown`,
`mouthUpperUp`, `browDown`, `browInnerUp`, `browOuterUp`, `cheekPuff`, `cheekSquint`,
`noseSneer` and `tongueOut`, each `Left` and `Right` where ARKit has them, `Left` being the
face's own left. In 2D only the side facing the camera shows, and `jawOpen` turns the jaw bone.
[examples/character-faces](../../examples/character-faces/) sculpts an elder from a preset it
extends and blends, with a crease carved in a cheek, and a toon, has them smile, blink and talk
in 3D and 2D, and marks a fighter with a stitched scar, freckles, a bruise, a tattoo and war
paint.

The storyboard's `face_rules` entries (in `storyboard/design.json`) keep a cast's faces apart
and in the game's look, over the faces in their links, or every one with neither links nor refs:
`shape_difference` (how far apart each face's sculpt must be from every other's where they
differ most, in percent of the head's size; 0.5 if unset), `profile_difference` (the same of
their side profiles, in percent of the head's depth, for 2D casts; off if unset), `styles` (the
sculpt styles faces may have), `controls` (each sculpt control's `[lowest, highest]`), `marks`
(the kinds of mark allowed), `max_marks` and `palette` (a palette entry the eyes, lips, brows and
marks keep to). [`face.check`](commands.md#facecheck) holds the project's faces to them,
[`face.generate`](commands.md#facegenerate) drafts a face from a brief in words within them, and
[`face.portrait`](commands.md#faceportrait) draws a face's portrait, in 3D or as its 2D cut-out,
into a PNG for dialogue boxes and menus. [examples/face-tools](../../examples/face-tools/)
drafts a cast from briefs, catches a face too like another and draws their portraits.

### Creatures

This follows Unreal's Mutable and its animal AI: a `.creature.json`
recipe says an animal's body plan, look, parts and behavior, and both dimensions build it. A
`Model3D` whose `mesh` names the file draws it as a rigged, animated model, as any model;
a `Creature2D` draws it as a side-view cut-out of `Polygon2D` parts. The `fauna` system (priority
964, after navigation) runs each `Creature3D` and `Creature2D` as its behavior says.
[`creature.place`](commands.md#creatureplace) and
[`creature.populate`](commands.md#creaturepopulate) put them in a scene,
[`creature.interact`](commands.md#creatureinteract) feeds, tames, rides and scares them and
[`creature.state`](commands.md#creaturestate) says what they are doing. `slash-cli schema
creature` prints the schema, `scene validate` and `scene format` take the files, and exports ship
them. [examples/fauna](../../examples/fauna/) keeps a meadow of deer, sparrows, a wolf and a dog,
and a pond of minnows in 2D.

```json
{"format": 1, "name": "Deer", "kind": "grazer",
 "body": {"length": 1.6, "height": 1.1, "build": 0.4, "legs": 1.2},
 "look": {"coat": [0.6, 0.4, 0.22], "pattern": "spots", "markings": [0.95, 0.92, 0.85]},
 "parts": {"ears": "long", "horns": "antlers"},
 "behavior": {"temperament": "wary", "flee": 6, "notice": 12, "herd": true,
              "herd_radius": 5, "roam": 15, "walk_speed": 1.2, "run_speed": 6}}
```

Colors are `[r, g, b]` or `[r, g, b, a]` from 0 to 1, lengths meters and speeds meters a second.

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `extends` | | A `.creature.json` file this one changes, as a JSON Merge Patch: objects merge, other values (lists included) replace; at most 8 deep |
| `name`, `species` | `""`, the name | What it is called, and what herds keep to and hunters hunt |
| `kind` | `"grazer"` | `"bird"`, `"fish"`, `"insect"`, `"grazer"`, `"predator"` or `"pet"`, which hunters may hunt by |
| `body` | | `plan` (`"quadruped"`, `"bird"`, `"fish"` or `"insect"`; by kind), `length` (`1`, nose to rump, 0.02 to 8), `height` (`0.8`, to the top of the back), `build` (`0.5`, 0 slight to 1 heavy), `head`, `neck`, `legs` (`1`, 0.5 to 2) and `tail` (`1`, 0 for none, to 2) |
| `look` | | `coat`, `belly`, `markings` (the pattern, hooves, manes and fins), `pattern` (`"plain"`, `"spots"`, `"stripes"` or `"patches"`) and `eyes` |
| `parts` | | `ears` (`"short"`; `"none"`, `"long"` or `"pointed"`), `horns` (`"none"`, `"horns"` or `"antlers"`) and `mane` on quadrupeds; `antennae` on insects; `wings` (meters tip to tip; twice its length for a bird) on birds and insects, which fly with them |
| `behavior` | | See below |
| `vfx` | `{}` | Effects it plays: a `.vfx.json` recipe by world event about it, such as `creature_attacked`, `creature_fed` or `killed` ([effects from the tools](#effects-from-the-tools)) |
| `motion` | `{}` | Its animations tuned, by name; see below |

`behavior` says how the fauna system runs it:

| Key | Default | Meaning |
| --- | --- | --- |
| `temperament` | `"wary"` | `"timid"` flees whoever it notices, `"wary"` whoever comes within `flee`, `"calm"` only what hunts it, `"aggressive"` attacks people it notices, `"friendly"` comes to them |
| `walk_speed`, `run_speed` | `1.2`, `4` | Meters a second; running is never slower than walking |
| `notice`, `flee` | `10`, `5` | How far it sees people and predators, and how near a wary one lets them come |
| `roam` | `12` | How far it wanders from where it started |
| `herd`, `herd_radius` | `false`, `6` | Keeps with others of its species (a herd, flock or school), within that of their middle |
| `hunts` | `[]` | Kinds or species it hunts once hungry |
| `food` | `[]` | What it eats from people's hands; empty for anything |
| `tame`, `ride` | `0`, `false` | Feedings that tame it (0 for never), and whether its owner can ride it then (needs `tame`) |
| `damage`, `reach`, `attack_cooldown` | `10`, `1.2`, `1` | What an attack does, how near it must be to attack or catch, and seconds between attacks |
| `hunger_rate` | `0.02` | Hunger it gains a second, from 0 full to 1 |
| `hunt_hunger` | `0.5` | The hunger past which a hunter hunts and an `NpcAgent`'s `hungry` fact is 1 (0 to 1) |
| `eat_time` | `2` | Seconds it eats what it is fed or caught (0 to 600) |
| `scare_time` | `3` | Seconds `creature.interact`'s `scare` makes it flee (0 to 600) |
| `near`, `follow` | `1.5`, `3` | How near a friendly or tame creature comes to its lead, and how far its owner goes before a tame one follows (running past three times that); 0 to 100 meters |
| `altitude` | `0` | How high `creature.place` and `creature.populate` put fliers above the ground, how deep fish below it: 6 for birds, 1 for insects that fly, 1.5 for fish when 0 |

- **The model** is a skeleton of the plan's bones: a quadruped's `body`, `neck`, `head`, `tail`,
  `leg_front_near`, `leg_front_far`, `leg_back_near` and `leg_back_far`; a bird's `body`, `neck`,
  `head`, `tail`, `leg_near`, `leg_far`, `wing_near` and `wing_far`; a fish's `body`, `head` and
  `tail`; an insect's `body`, `head`, `tail` and `leg_` `front`, `middle` and `back` `_near` and
  `_far`, with `wing_near` and `wing_far` when it has wings (near is +x). Primitive meshes over
  the recipe's measures make the body and parts, facing +z with the feet at 0, each moved by one
  bone. Materials are `coat`, `belly`, `markings` and `eyes`, with `horn`, `antler`, `beak` and
  `wings` (see-through on insects) as it has them; `saddle` and `mouth` are points. Its
  animations are `idle`, `walk`, `run`, `eat`, `attack` (once), `fly` for fliers and `swim` for
  swimmers, timed by its stride and speeds.
- **The 2D cut-out** is seen from the side, facing right (`flip_h` faces left): the same bones
  as the model's, the far legs and wing behind the body a shade darker. The `character_2d`
  system keeps each as a child entity `<id>_<bone>` with a `Transform2D` and a `Polygon2D` of its
  shapes, `pixels_per_meter` big, and makes them again when the recipe changes; the fauna system
  poses them as the model's animations would.
- **Behavior**, each tick, in order: a caught creature stays still; a ridden one goes where its
  rider steers; one that sees what hunts it, or a person its temperament flees, runs away until
  half as far again as it noticed them; an aggressive one attacks people it notices; a hungry
  hunter chases its prey and catches it within `reach`; a tame one follows its owner and a
  friendly one comes to people; the rest idle, graze and wander within `roam` of home, keeping
  with their herd. People are entities with a `CharacterMover3D` or a `Model3D` drawing a
  `.character.json` in 3D, a `CharacterMover2D` or `Character2D` in 2D. A creature moves its
  `Transform3D` (or sets its `CharacterMover3D`'s `velocity`) and faces where it goes, or its
  `Transform2D` in pixels (its `CharacterMover2D`'s `velocity`), flipping to face left; walkers
  keep their height, fliers and fish drift back to theirs. An `Animator` whose library is
  the recipe plays the animation for what it does. It emits `creature_noticed` (`who`),
  `creature_fled` (`from`), `creature_attacked` (`target`, `damage`), `creature_caught` (`prey`),
  `creature_fed` (`by`, `food`), `creature_tamed` (`owner`), `creature_mounted` and
  `creature_dismounted` (`rider`), each with its `creature`. An `NpcAgent` on it has its brain's
  `threatened`, `hungry` and `tamed` facts set as they change. Random choices hash the creature's
  ID and the tick, so runs repeat. `ragdoll.generate` fits a ragdoll to either form.
- Gameplay code calls `npc::feed`, `ride`, `dismount`, `steer`, `release` and `scare`
  (`slash/npc/fauna.hpp`).

`motion` changes its animations, which both forms play, by animation name: the built-in ones, or
a new name with `from` (the built-in one it plays as before its own changes), at most 32.
[`animation.preview`](commands.md#animationpreview) measures an animation as numbers and draws a
filmstrip, and [`animation.tune`](commands.md#animationtune) changes it toward goals, such as
feet that stay planted while it walks. [examples/animation-tuning](../../examples/animation-tuning/)
tunes a deer's walk and a fox's run.

```json
"motion": {
  "walk": {"speed": 1.2, "bones": {"tail": {"scale": 0.5}, "head": {"shift": 0.1}}},
  "stalk": {"from": "walk", "length": 2.4, "amplitude": 0.6, "bones": {"neck": {"pitch": 0.45}},
            "add": [{"bone": "tail", "axis": "yaw", "angle": 0.25, "cycles": 2}]}
}
```

| Key | Default | Meaning |
| --- | --- | --- |
| `from` | | For a new animation: the built-in one it plays as |
| `length` | the built-in's | Seconds a cycle takes (0.05 to 10); walk and run play one stride at their speeds |
| `speed` | `1` | Plays it this many times as fast (its length over this) |
| `loop` | the built-in's | Whether it loops (`attack` plays once) |
| `amplitude` | `1` | Scales every bone's turns (0 to 4) |
| `bones` | `{}` | By bone (the model's names above): `scale` (`1`, times its turns, 0 to 4), `shift` (`0`, cycles later it moves, -1 to 1), and `pitch`, `yaw` and `roll` (radians held all through: about x, a neck down or a leg forward; y, a tail toward its near side; z, a wing up) |
| `add` | `[]` | Waves added to bones' turns after the rest, each `bone`, `axis` (`"pitch"`, `"yaw"` or `"roll"`), `angle` and `offset` (radians), `cycles` (`1`; 0 holds `offset`) and `shift` (`0`): `angle * sin(2 pi (cycles * t + shift)) + offset`, `t` from 0 to 1 through the cycle |

A recipe's motion is part of its model, so a new animation plays in 3D as any of the model's. A
creature's own `motion` is a JSON Merge Patch over its recipe's (`null` removes a key): it retimes
and reshapes the model's animations for that creature alone (the fauna system plays its
`Animator` at the tuned cadence) and poses its cut-out, but adds no animations; add those
to the recipe.

| Component | Fields (defaults) |
| --- | --- |
| `Creature3D` | `recipe` `""`, `enabled` `true`, `motion` `null`, `mind` |
| `Creature2D` | `recipe` `""`, `pixels_per_meter` `100`, `flip_h` `false`, `enabled` `true`, `motion` `null`, `mind` |

`mind` is what the fauna system keeps, saved with the scene: `mode` (`"idle"`, `"grazing"`,
`"wandering"`, `"eating"`, `"fleeing"`, `"hunting"`, `"attacking"`, `"following"`, `"ridden"` or
`"caught"`), `target`, `owner` and `rider` (entities), `fed` (feedings), `hunger`, `timer`,
`homed` and `home` (where it started, in meters), `goal`, `velocity` and `steer` (meters, y up)
and `gait` (the animation playing).

### Vehicle recipes

This follows Unreal's Chaos Vehicles: a `.vehicle.json` recipe
says what a car, bike, truck, tracked vehicle, boat or aircraft looks like and how it handles,
and both dimensions build and drive it from the same recipe. A `Model3D` whose `mesh` names
the file draws its model, as any model. The `vehicles_3d` system (priority 945, before the physics
step) keeps each `Vehicle3D`'s rigid body, its `WheeledBody3D` and its `Wheel3D`s, and
the `vehicles_2d` system keeps each `Vehicle2D`'s side view as Box2D bodies and joints; both run
its drivetrain from its `controls`, float boats, fly aircraft, carry riders and hit characters
and creatures. [`vehicle.place`](commands.md#vehicleplace) puts one in a scene,
[`vehicle.control`](commands.md#vehiclecontrol) drives it and seats riders,
[`vehicle.tune`](commands.md#vehicletune) tunes one vehicle's physics while it runs,
[`vehicle.check`](commands.md#vehiclecheck) test-drives it against its design,
[`vehicle.design`](commands.md#vehicledesign) writes a recipe an agent designed, fitted to the
handling it asks for, and [`vehicle.state`](commands.md#vehiclestate) says what it is doing. `slash-cli schema vehicle`
prints the schema, `scene validate` and `scene format` take the files, and exports ship them.
[examples/vehicles](../../examples/vehicles/) drives a car, a boat and a tank in 3D and a pickup
in 2D.

```json
{"format": 1, "name": "Hatchback", "kind": "car",
 "body": {"length": 4, "width": 1.8, "height": 1.45, "color": [0.1, 0.3, 0.8]},
 "physics": {"mass": 1100, "differential": "front",
             "engine": {"max_torque": 260, "max_rpm": 6500},
             "gears": {"ratios": [3.4, 2.1, 1.5, 1.1, 0.9]}},
 "design": {"top_speed": [30, 60], "acceleration": [5, 14]}}
```

Lengths are meters, facing +z with y up and the ground at 0; speeds are meters a second and
colors `[r, g, b]` or `[r, g, b, a]` from 0 to 1. What is left out follows `kind`: a car's body
and four wheels (the front ones steer, the back ones take the handbrake), a bike's two wheels and
balance, a truck's six wheels and seven gears, a tracked vehicle's ten driven road wheels, which
it slews on its tracks, a boat's hull, propeller thrust and no wheels, and an
aircraft's wings, engines and landing gear.

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `extends` | | A `.vehicle.json` file this one changes (its path from the project), as a JSON Merge Patch: objects merge, other values (lists included) replace; at most 8 deep |
| `name` | `""` | What it is called |
| `kind` | `"car"` | `"car"`, `"bike"`, `"truck"`, `"tracked"`, `"boat"` or `"aircraft"` |
| `body` | by kind | `length`, `width`, `height`, `clearance` (from the ground to the bottom of the body), `cabin` (its share of the length, 0 for none), `color`, `trim` (wheels, tracks and frames), `model` (a model file drawn as the body in 3D) and `draw` (`true`; `false` draws only its parts, wheels and tracks, though the body's box still collides) |
| `parts` | | Up to 64 pieces of its own, below |
| `seats` | by kind | `name`, `position`, `driver` (one must be) and `door` (a door beside it); a car has a driver's and a passenger's seat with doors |
| `wheels` | by kind | `position` (its middle at rest), `radius`, `width`, `steer`, `drive` (the differential's by default) and `handbrake` (behind the middle by default); a boat has none |
| `wings` | aircraft | `span` and `chord`; only aircraft have them |
| `physics` | by kind | See below |
| `damage` | | `per_impulse` (`0.02`, damage a kilogram-meter a second of impulse), `knockdown` (`400`, the impulse that knocks a ragdoll down) and `min_speed` (`1.5`; slower hurts no one) |
| `design` | | What `vehicle.check` holds a test drive to, each a `[min, max]` range (0 for no bound): `top_speed`, `acceleration` (seconds from 0 to 100 km/h), `braking_distance` (meters from 100 km/h, or 90% of its top speed when that is lower) and `turning_radius` (at 5 meters a second, 3D) |
| `vfx` | `{}` | Effects it plays: a `.vfx.json` recipe by world event about it, such as `vehicle_hit` or `wrecked`, and `running` while its throttle is open ([effects from the tools](#effects-from-the-tools)) |

Each of `parts` is a shape or a model file the vehicle is built of, in its space, so an agent
designs a vehicle of its own as Unreal's modular vehicles are put together:

| Key | Default | Meaning |
| --- | --- | --- |
| `name` | required | Letters, digits and `_`; unique, and not one its own pieces take (`body`, `cabin`, `hull`, `frame`, `wing`, `tail`, `track`, `collision`, `wheel_*`) |
| `shape` | `"box"` | `"box"`, `"cylinder"` (along y), `"sphere"` or `"prism"`, a meter across before `size` |
| `model` | | A model file (glTF, OBJ, FBX, a recipe) placed instead; not with `shape`. 3D only |
| `position`, `size`, `rotation` | `[0, 0, 0]`, `[1, 1, 1]`, `[0, 0, 0]` | Its middle, its size (a model's scale) and its Euler angles in radians, as `Transform3D`'s |
| `material`, `color` | `"paint"` | The body's `"paint"`, `"trim"` or `"glass"`, or a name of its own with its `color` |
| `collide` | `false` | Adds its turned box to the vehicle's collision |

In 2D each shape part is a `Polygon2D` piece named by the part: the outline of the shape turned
and seen from the side, drawn after the body's own pieces.

`physics` is the vehicle's own, which `vehicle.tune` changes per vehicle:

| Key | Default | Meaning |
| --- | --- | --- |
| `mass`, `center_of_mass` | `1200`, by its body | Kilograms, and where its weight sits in its space; outside the body is an error |
| `engine` | | `max_torque` (newton-meters), `max_rpm`, `idle_rpm` (`900`), `torque_curve` (`[share of max_rpm, share of max_torque]` points, rpm going up) and `thrust` (newtons a boat's propeller or an aircraft's engines push) |
| `gears` | | `ratios` (each lower than the one before), `reverse`, `final_drive`, `shift_up` and `shift_down` (shares of `max_rpm`), `shift_time` (seconds without torque) and `efficiency` |
| `differential`, `front_share` | `"rear"`, `0.5` | Which wheels drive: `"rear"`, `"front"` or `"all"`, splitting by `front_share` |
| `steering` | | `max_angle` (`0.6` radians the wheels turn; a tracked vehicle slews at 0.6 times it a second), `speed` (`2` radians a second) and `at_speed` (`0.5`, how much less they turn at 30 meters a second) |
| `brakes` | | `force` (`4000` newtons each wheel) and `handbrake` (`6000`) |
| `suspension` | | `stiffness` (`40`), `damping` (`2.5`), `relaxation` (`2.8`), `travel` (`0.2`), `rest` (`0.15`) and `max_force` (`0`: four times its share of the weight); in 2D a spring of its share of the weight over the rest's compression |
| `tires` | | `friction` (`10.5`) and `roll_influence` (`0.1`), the `Wheel3D`'s `wheel_friction_slip` and `wheel_roll_influence` |
| `drag` | `0.35` | Air drag over its front's area; the project's linear damping doesn't slow vehicles |
| `balance` | `0` (bikes `1`) | How hard it keeps itself upright |
| `water` | | Boats: `level` (`0`, where the surface is, meters up; pixels up in 2D), `draft` (`0.5`, how deep the hull sits at rest), `drag` (`2`) and `rudder` (`1.5`, how hard it turns) |
| `flight` | | Aircraft: `lift` (`1.2`, the wings' lift coefficient) and `control` (`1`, how hard its surfaces turn it) |

- **The drivetrain**, each tick, as Chaos Vehicles' simple transmission: the engine's rpm follows
  the driven wheels' through the gear and final drive, held between idle and `max_rpm`; the
  automatic gearbox shifts up past `shift_up` and down below `shift_down`, with no torque for
  `shift_time`; the torque curve gives the wheels' force; throttle against the way it rolls brakes
  until it stops, then reverses; and the steered wheels turn toward `steer` at the steering's `speed`, less
  at speed.
- **In 3D** the system gives the entity a `RigidBody3D` of the recipe's mass and center of mass
  that never sleeps, a `Model3D` drawing it (whose model has a convex collision box, a
  `seat_<name>` point a seat and a `door_<name>` point a door), a `WheeledBody3D`, and for each
  wheel a child `<id>_wheel_<n>` with a `Wheel3D` of the recipe's suspension and tires and
  a child `<id>_wheel_<n>_tire` drawing it, made again when the recipe changes. It sets the wheels'
  engine force, brakes and steering each tick; a tracked vehicle's wheels don't steer: its
  tracks slide (its `tires`' `friction` is `0.8`) as a torque slews it toward 0.6 times its
  steering angle a second. A boat floats at its four corners by how deep each is under the water's `level`, pushed by
  its propeller and turned by its rudder; an aircraft's engines pull it, its wings lift by its
  speed squared and `pitch` and `steer` turn it. A bike keeps upright by `balance`. Drag slows them
  all.
- **In 2D**, seen from the side, nose toward +x (`flip_h` faces -x), `pixels_per_meter` big:
  the entity's `RigidBody2D` and a `<id>_collision` box, a `Polygon2D` child `<id>_<piece>` for
  each piece of its body, and for each wheel on the near side a `RigidBody2D` circle
  `<id>_wheel_<n>` drawn with a `<id>_wheel_<n>_hub` spoke, held under it by a `TrackJoint2D`
  (`<id>_wheel_<n>_groove`) and sprung by a `SpringJoint2D` (`<id>_wheel_<n>_spring`). The
  driven wheels turn by `constant_torque`, brakes oppose their spin, boats float at the
  water's `level` (`-level` pixels in y, y down) and aircraft fly as in 3D; land vehicles
  lean back and forth by `steer`.
- **Riders**: gameplay code calls `physics3d::enter_vehicle` and `exit_vehicle` (or
  `physics2d::`'s), as `vehicle.control` does: whoever gets in takes a named seat or the first
  free one (the driver's first), keeps a `VehicleRider` while riding, and is moved to the seat
  each tick with its body's collision off, and put back beside the vehicle, its collision as it
  was, when they get out. `vehicle_entered` and `vehicle_exited` events carry the `vehicle`,
  `rider` and `seat`.
- **Hits**: a vehicle running into a character (a `CharacterMover3D` or `CharacterMover2D`), a
  creature or a ragdoll faster than `min_speed` pushes it by the impulse between them (as an
  80-kilogram body), knocks its ragdoll down past `knockdown` (as `ragdoll.hit` on the
  nearest bone), scares a creature into fleeing, and emits `vehicle_hit` with the `vehicle`, `target`,
  `impulse`, `damage` (`per_impulse` times the impulse), `speed` and `knocked_down`; the same pair
  hits again after half a second.

| Component | Fields (defaults) |
| --- | --- |
| `Vehicle3D` | `recipe` `""`, `enabled` `true`, `overrides` `null`, `controls`, `drive` |
| `Vehicle2D` | `recipe` `""`, `pixels_per_meter` `50`, `flip_h` `false`, `enabled` `true`, `overrides` `null`, `controls`, `drive` |
| `VehicleRider` | `vehicle` (an entity), `seat` `""`, `collision_layer` and `collision_mask` `1` (its body's, put back when it gets out) |

`overrides` is a merge patch over the recipe's `physics`, `damage` and `design`, as
`vehicle.tune` writes it. `controls` is what drives it: `throttle` (-1 reverse to 1), `brake` and
`handbrake` (0 to 1), `steer` (-1 right to 1 left) and `pitch` (aircraft, -1 down to 1 up).
`drive` is what the system keeps, saved with the scene: `gear` (-1 reverse, 0 neutral), `rpm`,
`shift_timer`, `steer` (the wheels' angle) and `speed` (meters a second forward).

### Physics materials and fields

Everything in a world moves in one simulation, as Unreal's Chaos: bodies of every tool share
physics materials, and fields act on all the bodies and particles in their reach at once. 2D
worlds have the same, in pixels. [examples/physics-fields](../../examples/physics-fields/)
blasts crates, holds a lantern, breaks a window and slides a 2D puck.

A `.physics_material.json` file holds a body's physical material with what Chaos's physical
materials add. A `StaticBody3D`, `MovingBody3D`, `RigidBody3D`, `SimulatedBone3D` or 2D body
names one in `physics_material`, and its values win over the body's `friction` and
`bounce`. `$cli schema physics_material` prints the schema, and `$cli scene validate` and
`$cli scene format` take the files.

```json
{
  "format": 1,
  "friction": 0.7,
  "density": 600,
  "surface": "wood"
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | required | `1` |
| `friction` | `1` | How much it grips, 0 for ice |
| `rough` | `false` | Its friction wins over a smoother material's: two bodies take the smaller friction, a rough one's counting as below every other |
| `bounce` | `0` | How much it bounces, 0 to 1; two bodies add theirs, up to 1 |
| `absorbent` | `false` | Its bounce is taken from the other's instead of added |
| `density` | `0` | Kilograms a cubic meter: a rigid body made of it weighs its shapes' volume times this (in 2D, a square meter of 64 pixels a side). 0 keeps the body's `mass`; shapes with no volume, such as planes and meshes, keep it too |
| `strength` | `0` | Newton-seconds of one impact (or strain) that break a [`Destructible3D`](#destruction) made of it whose `damage_threshold` is 0; 0 never |
| `surface` | `""` | A name such as `"wood"` that [`physics.raycast`](commands.md#physicsraycast) reports, for footsteps, impact sounds and effects |

Materials load through the project's assets and reload when their files change; a file that
can't be read or is invalid is a warning, once, and the body keeps its own values.

A `PhysicsField3D` acts on what is in its reach each physics tick, before the step, as Chaos's
fields. A `PhysicsField2D` does the same in a 2D world, in pixels.

```json
"blast": {
  "components": {
    "PhysicsField3D": {"falloff": "linear", "magnitude": 60000.0, "radius": 3.0},
    "Transform3D": {"position": [-1.0, 0.3, 0.0]}
  }
}
```

| Component | Fields (defaults) |
| --- | --- |
| `PhysicsField3D` | `enabled` `true`, `type` `"radial_force"`, `magnitude` `10`, `shape` `"sphere"`, `radius` `5` (meters), `size` `[10, 10, 10]` (a box's, meters), `falloff` `"none"`, `collision_mask` `0xFFFFFFFF`, `noise_frequency` `2` (changes a second), `particles` `true` |
| `PhysicsField2D` | As `PhysicsField3D`, in pixels: `magnitude` `640`, `radius` `320`, `size` `[640, 640]` |

| `type` | What it does to a body in reach, by `magnitude` times the falloff |
| --- | --- |
| `radial_force` | Pushes out from the field's place, in newtons (2D: kilogram-pixels per second squared); a negative magnitude pulls in |
| `directional_force` | Pushes along the entity's -z (2D: its x axis) |
| `noise_force` | Pushes each body its own way, which changes `noise_frequency` times a second: a noise of whole numbers hashed with the field's and the body's IDs and the tick, so it repeats everywhere |
| `radial_velocity`, `directional_velocity` | Sets the body's velocity to this, in meters (2D: pixels) per second, out from the field or along it |
| `strain` | Breaks a [`Destructible3D`](#destruction) whose threshold (or material `strength`) it reaches, after the step, as an impact that strong would, static ones included. 2D bodies don't break yet |
| `anchor` | Holds a rigid body where it is, as a kinematic body, until the field lets go; its velocity then is what its components last said |
| `kill` | Removes the entity after the step, as a `field_killed` event |
| `sleep` | Puts a body slower than this to sleep, when no force or velocity field also reaches it |

- `shape` is `"sphere"` (to `radius`), `"box"` (`size`, turned with the entity), `"plane"` (the
  space below the plane through the entity, facing its +y; 2D: its -y, up the screen) or
  `"everywhere"`. `falloff` is `"none"`, `"linear"` or `"squared"`: from full strength in the
  middle (a plane's: `radius` below it, or at once with no radius) to none at the edge.
- Fields act on rigid bodies and physical bones whose `collision_layer` meets their
  `collision_mask`; fields of the same kind add up, in the order the world stores them. Soft
  bodies' points feel forces (each point its share) and velocities. Strain also reaches static
  and animatable `Destructible3D`s.
- With `particles` on, force fields push `Emitter3D` and `Emitter2D` particles too,
  each where it is, as a kilogram: the push adds to `gravity`. Fluid particles feel every type
  that way too: forces, velocities, `anchor` (held where they are) and `kill` (removed).
- `physics_3d.substeps` and `physics_2d.substeps` in [`project.json`](project-format.md) give
  each tick more collision steps, as Chaos's substeps, for fast or stacked bodies.

## Navigation

Each world has a 2D
map and a 3D map, made of the regions of navigation mesh and the links that components place on
them. Paths are found with A* over the regions' polygons and pulled tight with a
funnel, so they come out the same on every machine. Each tick, after physics, the
`navigation` system (priority 960) rebuilds the maps whose regions or links changed, then updates
each agent's path and progress, then gives agents that avoid each other their safe velocities.
[examples/navigation](../../examples/navigation/) sends a guard through a hatch and a cat round
the corner of a yard.

### Navigation meshes and polygons

A `.navmesh.json` file is a navigation mesh: convex polygons over shared vertices, in
meters. A `.navmesh2d.json` file is the same in pixels. An agent can write
the polygons, or bake them from the scene with [`navigation.bake`](commands.md#navigationbake)
and the settings below ([Baking](#baking)).

```json
{
  "format": 1,
  "vertices": [[0, 0, 0], [0, 0, 4], [4, 0, 4], [4, 0, 0], [0, 0, 8], [4, 0, 8]],
  "polygons": [[0, 1, 2, 3], [1, 4, 5, 2]],
  "cell_size": 0.25,
  "cell_height": 0.25
}
```

| Field | Required | Default | Meaning |
| --- | --- | --- | --- |
| `format` | Yes | | `1` |
| `vertices` | No | `[]` | Points, as `[x, y, z]` (`[x, y]` in a `.navmesh2d.json` file) |
| `polygons` | No | `[]` | Convex polygons, each a list of three or more indices into `vertices` |
| `cell_size` | No | `0.25` (`1` in 2D) | The cell size it was made for |
| `cell_height` | No | `0.25` | The cell height it was made for, in `.navmesh.json` files only |

`$cli scene validate` and `$cli scene format` take both, and `$cli schema navmesh` and
`$cli schema navmesh2d` print their schemas. Validating reports an index past the vertices, an
index used twice in one polygon and a polygon that isn't convex, each with its JSON Pointer.
Files reload when they change, and their maps rebuild.

### Baking

`navigation.bake` bakes a region's file from the geometry under the region: the region's entity
and those under it in `Transform3D` (or `Transform2D`) children, in the region's space. It
replaces the file's `vertices` and `polygons` and keeps everything else as written, so the
settings below stay in the file. [examples/navigation-baking](../../examples/navigation-baking/)
bakes a courtyard and a garden.

In 3D, what bakes is each `Model3D`'s primitive mesh or model file and the shapes of each
`StaticBody3D` and `MovingBody3D` (on the body or on children with no body of their own): a
primitive shape, a convex polygon as its hull's faces. Recast marks the triangles agents can
walk, voxelizes them into cells, keeps agents `agent_radius` from walls and returns the walkable
area; its detail triangles are the polygons, wound clockwise seen from above. A bake warns when
a setting doesn't fit whole cells, and fails past 30 million cells.

A `NavObstacle3D` under the region with `affect_navigation_mesh` is cut out too: its `vertices`
(turned only about y with the entity, and scaled) from its elevation up by `height`, and a circle
of 12 sides of its `radius`. Its cells are marked unwalkable before the walkable area shrinks by
`agent_radius`, so the hole grows by it like any wall's; with `carve_navigation_mesh` they are
marked after, so it cuts only its own shape.

| Field | Default | Meaning |
| --- | --- | --- |
| `sample_partition_type` | `"watershed"` | How Recast splits the walkable area: `"watershed"`, `"monotone"` or `"layers"` |
| `geometry_parsed_geometry_type` | `"both"` | What bakes: `"mesh_instances"`, `"static_colliders"` or `"both"` |
| `geometry_collision_mask` | `4294967295` | Static bodies bake when their `collision_layer` shares a bit with this |
| `border_size` | `0` | Space kept free inside `filter_baking_aabb`, in meters |
| `agent_height` | `1.5` | How tall agents are; lower ceilings aren't walkable |
| `agent_radius` | `0.5` | How far agents keep from walls |
| `agent_max_climb` | `0.25` | The tallest step agents climb |
| `agent_max_slope` | `45` | The steepest slope agents walk, in degrees (at most 90) |
| `region_min_size` | `2` | Islands smaller than this many cells squared are dropped |
| `region_merge_size` | `20` | Areas smaller than this many cells squared merge into their neighbors |
| `edge_max_length` | `0` | The longest edge along a border; `0` for any |
| `edge_max_error` | `1.3` | How far a border may stray from the walkable area's outline, in cells |
| `vertices_per_polygon` | `6` | The most corners Recast's polygons have before they are split into triangles |
| `detail_sample_distance` | `6` | How far apart the detail mesh samples heights, in cells |
| `detail_sample_max_error` | `1` | How far the detail mesh may stray from the surface, in cell heights |
| `filter_low_hanging_obstacles` | `false` | Walk over obstacles lower than `agent_max_climb` |
| `filter_ledge_spans` | `false` | Leave out ledges agents would step off |
| `filter_walkable_low_height_spans` | `false` | Leave out places lower than `agent_height` |
| `filter_baking_aabb_position`, `filter_baking_aabb_size`, `filter_baking_aabb_offset` | `[0, 0, 0]` | Bake only what is in this box, when its size has volume |

In 2D, a `.navmesh2d.json` file's `outlines` say where agents may walk: closed outlines of `[x,
y]` points, merged where they overlap. The shapes of each `StaticBody2D` and `MovingBody2D`
under the region are cut out of them: a rectangle, a circle of 12 sides, a capsule of 14
corners, a polygon's convex hull, or a `PolygonCollider2D` as written. So is each
`NavObstacle2D` with `affect_navigation_mesh`: its `vertices` and a circle of 12 sides of its
`radius`. Clipper2 merges the outlines and the obstructions, takes one from the other and
shrinks the rest by `agent_radius`, then PolyPartition splits it into convex polygons or
triangles. An obstacle with `carve_navigation_mesh` is taken out after the shrink, so it cuts
only its own shape.

A `TileLayer2D` under the region adds its cells' tiles: each tile's [navigation
outlines](#tile-navigation) on every navigation layer are outlines agents may walk, and its
collision polygons on physics layers whose `collision_layer` shares a bit with
`parsed_collision_mask` are cut out, both turned with the cell. A region whose file has no
`outlines` can bake from its tile map layers alone.

| Field | Default | Meaning |
| --- | --- | --- |
| `outlines` | `[]` | Closed outlines of where agents may walk, each three or more `[x, y]` points |
| `sample_partition_type` | `"convex_partition"` | `"convex_partition"` or `"triangulate"` |
| `parsed_geometry_type` | `"both"` | What bakes: `"mesh_instances"`, `"static_colliders"` or `"both"`. Static bodies and tile collision polygons bake with the last two, tiles' navigation outlines with any |
| `parsed_collision_mask` | `4294967295` | Static bodies, and tiles on physics layers, bake when their `collision_layer` shares a bit with this |
| `border_size` | `0` | Space kept free inside `baking_rect`, in pixels |
| `agent_radius` | `10` | How far agents keep from walls and obstructions, in pixels |
| `baking_rect_position`, `baking_rect_size`, `baking_rect_offset` | `[0, 0]` | Bake only what is in this rect, when it has area |

### Regions

A `NavArea3D` places a `.navmesh.json` file on the 3D map at the entity's `Transform3D`
(position, rotation and scale), and a `NavArea2D` places a `.navmesh2d.json` file on the
2D map at its `Transform2D`.

```json
"house": {"components": {
  "Transform3D": {},
  "NavArea3D": {"navmesh": "nav/house.navmesh.json"}
}}
```

- A region's polygons join where they share an edge. Regions join each other where their edges
  meet, or, with `use_edge_connections` on in both the region and the map, where they come within
  the map's `edge_connection_margin` of each other.
- `navigation_layers` is a bit mask: a path uses only the regions and links whose layers share a
  bit with its own.
- `travel_cost` multiplies the cost of each unit of distance in the region, and `enter_cost` is
  added when a path enters it from another region. The search finds the cheapest way, which is
  not always the shortest. The search charges `enter_cost` by the polygon it took last rather
  than the one the path comes from, so `travel_cost` steers paths more reliably.
- A region that isn't `enabled` is left out of paths, but `navigation.closest` still finds it.
- A file that doesn't load, or is of the wrong kind, leaves the region out of the map, and
  `navigation.map` reports why under `errors`.
- A `TileLayer2D`'s cells are regions too, of its tiles' navigation polygons: see
  [tile navigation](#tile-navigation).

### Links

A `NavLink3D` or `NavLink2D` joins two places the regions don't, such as a jump, a ladder or a
door. `start_position` and `end_position` are in the space of the entity's transform, and each
end joins the closest region polygon within the map's `link_connection_radius`.

```json
"hatch": {"components": {
  "Transform3D": {},
  "NavLink3D": {"start_position": [3, 0, 2], "end_position": [9, 0, 2], "travel_cost": 1.5}
}}
```

- A link that isn't `bidirectional` goes only from start to end.
- `travel_cost` multiplies the cost of its length and `enter_cost` is added when a path takes
  it; `navigation_layers` and `enabled` work as a region's.
- A path through a link has a point at each end. Its metadata names the link as the owner of
  the first, and the region it leads to as the owner of the second.

### Agents

A `NavAgent3D` finds a path on the 3D map from the entity's `Transform3D` to its `target_position`
and keeps track of its progress; a `NavAgent2D` does the same on the 2D map from the entity's
`Transform2D`. Agents move nothing: gameplay code moves the entity toward
`navigation::next_path_position_3d` (or `_2d`), and asks `navigation::is_navigation_finished` when
to stop.

```json
"guard": {"components": {
  "Transform3D": {"position": [1, 0, 1]},
  "NavAgent3D": {"target_position": [10, 0, 6], "path_desired_distance": 0.25,
                        "target_desired_distance": 0.5}
}}
```

- Changing `target_position`, or calling `navigation::set_target_position`, asks for a new path.
  So do a rebuild of the map and the entity straying more than `path_max_distance` from its
  path.
- The agent moves on to the next path point when the entity comes within
  `path_desired_distance` of the one it is going to, and has reached its target within
  `target_desired_distance` of `target_position`. For a target it can't reach, navigation
  finishes at the end of the path, the closest point it can reach.
- `path_height_offset` is how far the navigation mesh is above the entity's origin: it is taken
  off each path point's y.
- `path_postprocessing` shapes the path: `"corridorfunnel"` pulls it tight round corners,
  `"edgecentered"` goes through the middle of each edge it crosses, and `"none"` keeps the
  points where the search entered each polygon. `simplify_path` then drops the points within
  `simplify_epsilon` of a straight line.
- `path_search_max_polygons` and `path_search_max_distance` limit the search, and
  `path_return_max_length` and `path_return_max_radius` cut the path it returns; `0` means no
  limit.
- The agent emits world events: `path_changed` when it has a new path, `waypoint_reached` at
  each point (with its `position`, `type` (`"region"` or `"link"`) and `owner`), also
  `link_reached` at a link's start (with `link_entry_position` and `link_exit_position`), then
  `target_reached` and `navigation_finished`.
- Paths and progress live beside the components, kept by entity ID, so saving, snapshots and
  undo leave them alone; a failed command or a dry run puts them back.

### Avoidance

Agents with `avoidance_enabled` steer round each other and round obstacles, with the optimal
reciprocal collision avoidance of RVO2. Gameplay code sets the agent's `velocity` to where it
wants to go, and the `navigation` system, after updating paths, gives back a safe velocity that
keeps it `radius` from the others for `time_horizon_agents` seconds (and from obstacles' outlines
for `time_horizon_obstacles`), emitted as a `velocity_computed` event with its `safe_velocity`
and returned by `navigation::safe_velocity_2d` (or `_3d`). Gameplay code then moves the entity at
that velocity: in a system above priority 960, or the next tick.
[examples/navigation-avoidance](../../examples/navigation-avoidance/) has walkers weaving past
each other in a plaza.

```json
"walker": {"components": {
  "Transform2D": {"position": [20, 280]},
  "NavAgent2D": {"target_position": [380, 280], "avoidance_enabled": true,
                        "radius": 10, "max_speed": 100}
}}
```

- An agent asks for its `velocity` only while it follows a path: once it finishes, it asks for
  nothing until it has a new target, though others still steer round it. Without
  `avoidance_enabled`, its safe velocity is its `velocity`.
- It looks at the `max_neighbors` closest agents within `neighbor_distance`, and the safe
  velocity is no faster than `max_speed`.
- `avoidance_mask` picks whom an agent makes way for: those on an `avoidance_layers` bit it
  shares. It makes way for none of lower `avoidance_priority` (0 to 1), who make way for it
  fully.
- On the 3D map agents avoid on the ground, by default: those whose spans of `height` up from
  their origins overlap. The velocity's y is left out, and kept and put back after
  (`keep_y_velocity`) or dropped. With `use_3d_avoidance` they avoid as spheres in every
  direction, among the others that do.
- `navigation::set_velocity_forced` replaces the velocity avoidance starts the next step from,
  for an agent moved to a new place.

A `NavObstacle2D` or `NavObstacle3D` is in agents' way. Its `radius` is a circle agents keep out
of, which moves at its `velocity` (gameplay code moves the entity); its `vertices` are an
outline, in the entity's space, that agents don't cross. Listed counterclockwise in x and y (in
2D, clockwise on screen, since y points down), an outline keeps agents out; the other way round,
it keeps them in. Avoidance finds no way round an outline, though: an agent heading straight at
one stops at its edge, so give obstacles `affect_navigation_mesh` for paths to go round them
([Baking](#baking)). A 3D obstacle's outline spans `height` up from its origin, and agents on
the ground avoid it only where their heights overlap; with `use_3d_avoidance` its circle is a
sphere among agents that avoid in 3D. Agents avoid an obstacle when their `avoidance_mask`
shares a bit with its `avoidance_layers`.

| Component | Fields (defaults) |
| --- | --- |
| `NavArea2D` | `navmesh` `""` (a `.navmesh2d.json` file), `enabled` `true`, `use_edge_connections` `true`, `navigation_layers` `1`, `enter_cost` `0`, `travel_cost` `1` |
| `NavArea3D` | `navmesh` `""` (a `.navmesh.json` file), and the rest as `NavArea2D`'s |
| `NavLink2D` | `enabled` `true`, `bidirectional` `true`, `navigation_layers` `1`, `start_position` and `end_position` `[0, 0]`, `enter_cost` `0`, `travel_cost` `1` |
| `NavLink3D` | The same, with `start_position` and `end_position` `[0, 0, 0]` |
| `NavAgent2D` | `target_position` `[0, 0]`, `path_desired_distance` `20`, `target_desired_distance` `10`, `path_max_distance` `100`, `navigation_layers` `1`, `path_postprocessing` `"corridorfunnel"`, `simplify_path` `false`, `simplify_epsilon` `0`, `path_return_max_length` `0`, `path_return_max_radius` `0`, `path_search_max_polygons` `4096`, `path_search_max_distance` `0`; avoidance: `avoidance_enabled` `false`, `velocity` `[0, 0]`, `radius` `10`, `neighbor_distance` `500`, `max_neighbors` `10`, `time_horizon_agents` `1`, `time_horizon_obstacles` `0`, `max_speed` `100`, `avoidance_layers` `1`, `avoidance_mask` `1`, `avoidance_priority` `1` |
| `NavAgent3D` | `target_position` `[0, 0, 0]`, `path_desired_distance` `1`, `target_desired_distance` `1`, `path_height_offset` `0`, `path_max_distance` `5`, and the rest as `NavAgent2D`'s; avoidance as `NavAgent2D`'s but `velocity` `[0, 0, 0]`, `height` `1`, `radius` `0.5`, `neighbor_distance` `50`, `max_speed` `10`, `use_3d_avoidance` `false`, `keep_y_velocity` `true` |
| `NavObstacle2D` | `radius` `0`, `vertices` `[]`, `avoidance_enabled` `true`, `velocity` `[0, 0]`, `avoidance_layers` `1`, `affect_navigation_mesh` `false`, `carve_navigation_mesh` `false` |
| `NavObstacle3D` | `radius` `0`, `height` `1`, `vertices` `[]` (`[x, y, z]` points; y is ignored), `velocity` `[0, 0, 0]`, `use_3d_avoidance` `false`, and the rest as `NavObstacle2D`'s |

The maps' settings are `project.json`'s [`navigation_2d` and `navigation_3d`](project-format.md).
`scene validate` and exports check each region's file and report one that doesn't exist or
validate, or a `.navmesh2d.json` file on a `NavArea3D`. The
[`navigation.*` commands](commands.md#navigationpath) find paths and points and report maps and
agents.

## NPCs

NPCs plan, as F.E.A.R.'s goal-oriented action planning (Jeff Orkin, "Three States and a Plan",
GDC 2006). An `NpcAgent` names a `.npc.json` brain
(`slash-cli schema npc`), which lists what the NPC knows, wants and can do:

- `facts`: every fact by name with its starting value, `true`, `false` (1 and 0) or a whole
  number.
- `goals`: each with a `name`, a `priority` (default 0), `when` it applies and what it `want`s.
  Both are maps of conditions: a value the fact must equal, or a string comparing it (`"!=0"`,
  `"<5"`, `"<=5"`, `">0"`, `">=1"`).
- `actions`: each with a `name`, a `cost` (default 1, more than 0), what it `needs` (conditions),
  its `effects` (a value to set, or `"+1"` and `"-2"` to add) and what it does while it runs,
  `do`: `{"wait": seconds}`, `{"go_to": "<entity ID>"}` (with an optional `speed`) or
  `{"emit": "<event>"}`. With no `do` it ends at once. Its effects apply when it ends.
- `search_limit`: the most states a plan may look at (default 2048).
- `extends`: a shared brain this one builds on (see below), `traits` and `routes`.

```json
{"format": 1,
 "facts": {"hungry": false, "has_food": false, "food": 2, "alarm": false, "at_hall": false},
 "goals": [
   {"name": "hide", "priority": 3, "when": {"alarm": true}, "want": {"at_hall": true}},
   {"name": "eat", "priority": 2, "when": {"hungry": true}, "want": {"hungry": false}}],
 "actions": [
   {"name": "take_food", "needs": {"has_food": false, "food": ">0"},
    "effects": {"has_food": true, "food": "-1"}, "do": {"go_to": "pantry"}},
   {"name": "eat", "needs": {"has_food": true},
    "effects": {"has_food": false, "hungry": false}, "do": {"wait": 1}},
   {"name": "run_to_hall", "cost": 2, "effects": {"at_hall": true},
    "do": {"go_to": "hall", "speed": 4}}]}
```

The `npc` system (priority 965, after navigation) runs each agent's current action every tick,
then has the agents due to think choose: the first goal by priority (ties in the file's order)
whose `when` holds, whose `want` doesn't yet and that a plan reaches, and the cheapest chain of
actions to it, found by A* over the facts' values (ties go to the action earlier in the file, so
a plan is the same everywhere). An agent thinks every `think_interval`, when its plan ends, when
an action fails and, after gameplay code calls `npc::set_fact`, at the next tick. It keeps its
plan while its goal stays the same, and drops it when the next action's needs no longer hold.
Planning runs on the job system's threads, each agent from its own facts, so results don't
depend on the thread count.

A `go_to` walks the entity toward its target's place at `speed`, along its `NavAgent3D` or
`NavAgent2D`'s path when it has one (the system sets the agent's `target_position`), else
straight. It ends within `arrive_distance` and fails when the target is gone or the path ends
short of it. An `emit` emits the world event it names about the agent, with the action's name as
`action`; gameplay code answers it, usually by setting facts. The system emits
`npc_goal_changed` (`goal`, `previous`), `npc_action_started`, `npc_action_finished` and
`npc_action_failed` (`action`).

Everything an agent is doing is in its component, so saving, undo, snapshots and replays keep
it. `facts` holds only the values that differ from the brain's defaults.

| Component | Fields (defaults) |
| --- | --- |
| `NpcAgent` | `brain` `""` (a `.npc.json` file), `facts` `{}`, `goal` `""`, `plan` `[]` (the actions left, the running one first), `action_time` `0`, `think_interval` `0.5`, `think_in` `0` (seconds until it thinks again), `speed` `2`, `arrive_distance` `0.5`, `waypoint` `0` (the next point of the route it follows), `story` null (the entity whose `QuestLog` its `story.<name>` facts read; null for the first in the world), `enabled` `true` |

`scene validate` checks a brain file's facts, names and `do`s, and warns about goals no chain of
actions reaches from the facts' defaults and actions no plan uses. On a scene, it and exports
check each agent's brain loads and that its `facts`, `goal` and `plan` name what the brain has.
A goal whose `when` compares (`<`, `>`, `!=`) counts as met with the nearest value that meets it
for that check. [`npc.plan`](commands.md#npcplan) shows what an agent would choose and why, and
[`npc.draft`](commands.md#npcdraft) has a model write or revise a brain from a brief and the
storyboard, checked the same way.
[examples/npc-planner](../../examples/npc-planner/) has two farmers and a guard.

### Shared brains and traits

Each NPC can have a behavior of its own over one its kind shares. A brain with `extends` (a
`.npc.json` file, by its path in the project) starts from that brain, which may extend another,
up to 16 deep, and changes it:

- `facts`, `traits` and `routes` add to the shared brain's or replace them by name.
- `goals` and `actions` change the shared brain's of the same `name` field by field (a goal's
  `priority`, an action's `do`) or come after them; `"remove": true` drops one.

`traits` are facts no action changes, such as a guard's `"brave": 3`, which goals and needs read
as any fact: an action whose effects name a trait is an error. Validation reads the shared
brains and checks the brain with what it extends, saying so in each message; a brain that
extends itself, through others or not, is an error.

```json
{"format": 1, "extends": "brains/villager.npc.json",
 "traits": {"brave": 3},
 "goals": [{"name": "rest", "priority": 5},
           {"name": "watch", "priority": 3, "when": {"brave": ">=2"}, "want": {"alert": true}}],
 "facts": {"alert": false},
 "actions": [{"name": "beg", "remove": true}, {"name": "look", "effects": {"alert": true}}]}
```

### Daily schedules and routes

The npc clock (project.json's [`npc`](project-format.md): `day_seconds` a day, from
`start_hour`) counts the world's ticks, so it repeats with them. A brain's facts named `hour`
(0 to 23) and `day` (from 0) are the clock's: goals read them to keep a schedule, they are never
stored in an agent's `facts`, and `npc::set_fact` can't change them. A list of conditions on one
fact must all hold, so `"hour": [">=8", "<20"]` is from 8 to 20 o'clock:

```json
{"format": 1,
 "facts": {"hour": 0, "patrolled": false},
 "routes": {"round": {"points": ["gate", "well"], "closed": true}},
 "goals": [{"name": "patrol", "when": {"hour": [">=8", "<20"]}, "want": {"patrolled": true}},
           {"name": "rest", "when": {"hour": ">=20"}, "want": {"patrolled": false}}],
 "actions": [{"name": "walk_round", "effects": {"patrolled": true},
              "do": {"follow_route": "round"}},
             {"name": "go_to_bed", "effects": {"patrolled": false}, "do": {"go_to": "bed"}}]}
```

`routes` names walks: `points`, each an entity ID or a place (`[x, y]` in a 2D world, `[x, y, z]`
in 3D), and whether it is `closed`, coming back to its first point at the end. `{"follow_route":
"<name>"}` (with an optional `speed`) walks them in order from the agent's `waypoint`, along its
navigation agent's path as `go_to` does, and ends at the last; `waypoint` starts again at 0. A
`follow_route` naming a route the brain lacks is an error.

### Story facts

A brain's facts named `story.<name>` are the story's: the facts of the `QuestLog` its agent's
`story` names, else of the first `QuestLog` in the world (usually the player's). NPCs read them
as any fact and, when an action ends, write back what it changed, moving quests on, so a smith
who forges once a sword is ordered finishes the player's quest. `npc::set_fact` on a story fact
sets it in the log.

### Perception

NPCs see and hear, as Unreal's AI Perception. A `Perceiver` sees each `PerceptionSource` in
front of it (along -z in 3D and +x in 2D, turned with the entity) within `sight_angle` degrees
either side and `sight_radius`, keeps seeing it out to `lose_sight_radius` once it has, and with
`line_of_sight` only when no 2D or 3D physics body is between its eyes (`eye_height` above it in
3D) and the source (`height` above it). It hears each noise within its `hearing_range` times the
noise's loudness, but not its own. `groups` limits what it notices to those groups; a source that
isn't `visible` is only heard. The `perception` system (priority 962, between navigation and the `npc` system)
keeps what it senses in `known`, most recent first, with the `sense`, the `group`, where it was
last sensed and its `age`, and forgets an entry `memory` seconds after it stopped sensing it. It
emits `perception_seen` and `perception_lost` (`source`, `group`) when it starts and stops seeing
something, and `perception_heard` (`source`, `group`, `position`, `loudness`) about the
Perceiver.

Gameplay code makes noises with `npc::make_noise` (`slash/npc/perception.hpp`): footsteps, a
shot, a thrown stone, at a place with a `loudness` (1 carries as far as a `hearing_range`, 2 twice
that), from a `maker` whose `PerceptionSource` group it carries. A `flat` noise is heard by 2D
Perceivers only, and others by 3D ones.

An `NpcAgent` with a `Perceiver` gets what it senses as its brain's facts, where the brain has
them: `sees` is 1 while it sees something; `hears` turns 1 when it hears a noise and 0 when it
forgets the last one, so an action whose effects set it to 0 (it went to look) keeps it 0 until
the next noise. Either change has it think at once. `{"go_to": "$seen"}` walks to what it sees,
or to where it last saw it, and `{"go_to": "$heard"}` to the last noise it heard; with nothing
sensed the action fails.

```json
{"goals": [
   {"name": "chase", "priority": 2, "when": {"sees": true}, "want": {"caught": true}},
   {"name": "search", "priority": 1, "when": {"hears": true, "sees": false}, "want": {"hears": false}}],
 "actions": [
   {"name": "run_at", "needs": {"sees": true}, "effects": {"caught": true}, "do": {"go_to": "$seen", "speed": 4}},
   {"name": "look", "needs": {"hears": true}, "effects": {"hears": false}, "do": {"go_to": "$heard"}}]}
```

| Component | Fields (defaults) |
| --- | --- |
| `Perceiver` | `sight_radius` `15`, `lose_sight_radius` `18`, `sight_angle` `60` (degrees either side of forward), `eye_height` `1.6`, `line_of_sight` `true`, `hearing_range` `20`, `memory` `5` (seconds), `groups` `[]` (every group), `known` `[]` (each with `entity`, `sense` `"sight"` or `"hearing"`, `group`, `position`, `age` and `strength`, a noise's loudness), `enabled` `true` |
| `PerceptionSource` | `group` `""`, `visible` `true`, `height` `1` |

[`perception.check`](commands.md#perceptioncheck) says whether a Perceiver sees an entity and
why not, and [`perception.noise`](commands.md#perceptionnoise) makes a noise.
[examples/npc-perception](../../examples/npc-perception/) has a guard who hears a stone, looks,
then sees and chases the player.

## Crowds

A `Crowd3D` holds a crowd of many agents as numbers rather than entities, as Unreal's Mass, so
thousands cost little. The `crowds` system (priority 963) makes `count` agents at places in the
box `extents` either side of the entity (on the navigation map when `use_navigation` is on), gives
each a goal in the box or one of `goals`, and walks it there at `speed` (each agent's own, up to
`speed_variation` of it faster or slower), along the map's paths for its `navigation_layers` or
straight with none. Agents steer apart from neighbours within four times `radius`, by
`separation`; one within `arrive_distance` of its goal counts in `arrived` and picks another.
The same `seed` walks the same way on every platform.

How often an agent moves depends on its distance from the viewer (the `viewer` entity, or the
current camera): within the first of `lod_distances` every tick, within the second every 4th,
within the third every 16th, without steering, and past it every 16th, not drawn. With no viewer
every agent moves every tick. A `ModelInstances3D` on the same entity draws one instance per
agent shown, at its place and facing the way it walks (models face -z); a lower `count` drops the
last agents, and `enabled` `false` stops them where they are.

```json
"crowd": {"components": {"Transform3D": {}, "ModelInstances3D": {"mesh": "people/walker.glb"},
  "Crowd3D": {"count": 500, "extents": [40, 0, 40], "lod_distances": [20, 60, 150]}}}
```

| Component | Fields (defaults) |
| --- | --- |
| `Crowd3D` | `count` `100`, `seed` `0`, `extents` `[10, 0, 10]`, `goals` `[]` (points in the crowd's space; empty: anywhere in the box), `speed` `1.4`, `speed_variation` `0.2`, `radius` `0.3`, `separation` `1`, `arrive_distance` `0.5`, `use_navigation` `true`, `navigation_layers` `1`, `lod_distances` `[20, 60, 150]` (near, far and cull), `viewer` (an entity), `agents` (11 numbers each, written by the system: position, velocity x and z, goal, next corner), `arrived` `0`, `enabled` `true` |

[`crowd.get`](commands.md#crowdget) reports what a crowd is doing.
[examples/crowd](../../examples/crowd/) walks 120 people round a wall between two rooms.

## Abilities

Gameplay abilities, as Unreal's Gameplay Ability System. A `.abilities.json` file
(`slash-cli schema abilities`) is a set of attributes, effects and abilities, and an
`AbilitySystem` component names one. The `abilities` system (priority 961, before perception and
NPCs) ticks each one's effects and cooldowns;
[`ability.activate`](commands.md#abilityactivate) and `npc::activate_ability` use an ability,
[`ability.apply`](commands.md#abilityapply) and `npc::apply_effect` apply an effect, and
[`ability.get`](commands.md#abilityget) shows it all. [examples/abilities](../../examples/abilities/)
has a mage casting a firebolt at a goblin.

```json
{"format": 1,
 "attributes": {"health": {"base": 100, "min": 0, "max": "max_health", "empty_tag": "dead"},
                "max_health": {"base": 100}, "mana": {"base": 50, "min": 0}, "power": {"base": 10}},
 "effects": {"bolt": {"modifiers": [{"attribute": "health", "add": -5,
                                     "by": {"attribute": "power", "scale": -1}}]},
             "burn": {"duration": 3, "period": 1, "tags": ["status.burning"],
                      "modifiers": [{"attribute": "health", "add": -4}]}},
 "abilities": {"firebolt": {"cost": {"mana": 20}, "cooldown": 2, "target": "other",
                            "range": 10, "effects": ["bolt", "burn"],
                            "blocked_by": ["status.stunned", "dead"]}}}
```

- `attributes`: by name, each with its `base` value (0), a `min` and a `max` (numbers, or another
  attribute's name, such as health's max health) and an `empty_tag` its owner has while it is at
  its min.
- `effects`: by name. One without a `duration` is instant: its `modifiers` change base values
  once. One with a `duration` in seconds, or `"infinite"` until it is removed, changes values
  while it works and grants its `tags`; with a `period` it changes base values instead, as it is
  applied and every period. Each modifier names an `attribute` and one of `add`, `multiply` and
  `override`, plus `by`: `scale` (1) times an `attribute` of the effect's source (`of`
  `"source"`) or target (`"target"`). `needs` and `blocked_by` are tags the target must have, or
  mustn't; `removes` removes the effects granting those tags. `stacking` says what applying it
  again does: `"refresh"` starts its duration over, `"stack"` adds a stack (its modifiers times
  the stacks, up to `max_stacks`) and starts over, `"separate"` works on its own.
- `abilities`: by name, each with its `cost` (attributes by name, taken from its user's base
  values; it can't be used without them), `cooldown` in seconds, `target` (`"self"` or
  `"other"`, with `range` in meters or pixels, 0 any), the `effects` it applies to its target and
  `self_effects` to its user, `needs` and `blocked_by` (its user's tags), and `target_needs` and
  `target_blocked_by`.
- Values are the base, plus the adds, times the multiplies, or the last override, held within
  their bounds. Tags are names with dots, and a tag matches the tags under it: `blocked_by`
  `["status"]` is blocked by `status.stunned`.
- An NPC brain's `health` and `dead` facts read an `AbilitySystem`'s `health` against its max.
- `scene validate` and loading check the file: names that are neither an attribute nor an
  effect, with "did you mean", bounds that read each other round, an instant effect with tags or
  a period, a modifier with no or more than one change, and an ability with a `range` whose
  target isn't `"other"`, each at its JSON Pointer.

The system emits, about the entity: `ability_activated` (`ability`, `target`), `effect_applied`
(`effect`, `source`, `stacks`), `effect_removed` (`effect`, `why`: `expired` or `removed`) and
`attribute_emptied` (`attribute`) when an attribute comes down to its min.

| Component | Fields (defaults) |
| --- | --- |
| `AbilitySystem` | `set` `""` (the `.abilities.json` file), `abilities` `[]` (those it may use; empty: every one), `base` `{}` (base values by attribute; missing ones the set's), `tags` `[]` (its own), `effects` `[]` (each with its `set`, `effect`, `remaining` seconds (below 0: infinite), `period` to its next tick, `stacks` and `source`), `cooldowns` `{}` (seconds left by ability); set by the system: `attributes` (values now), `owned` (every tag it has) and `invalid`; `enabled` `true` |

## Quests

A `.quest.json` file (`slash-cli schema quest`) is a questline over story facts. A `QuestLog`
component (usually on the player) holds the facts by name and the quests it has; the `quests`
system (priority 966, after the npc system) moves each active quest on, and
[`quest.set`](commands.md#questset) and `npc::set_story_fact` move it at once.

- `title` and `summary`, as the journal shows them.
- `start_when`: conditions under which a quest waiting in a `QuestLog` (one listed with the state
  `waiting`) starts. [`quest.start`](commands.md#queststart), `npc::start_quest` and a
  dialogue's `start_quest` start one at once.
- `external`: facts the game's code sets, which `quest.check` counts as able to take any value.
- `stages`: the quest starts at the first. Each has an `id`, `journal` text shown once it is
  reached, `objectives` (an `id`, `text`, conditions `when` it is met, which stay met once they
  are, and `optional`), `fail_when` (conditions that fail the quest at this stage), `rewards`
  (effects on facts, as an action's) and `next`: a stage's ID, or branches
  `{"when": {...}, "stage": "<id>"}` tried in order, the first that holds taken (one without
  `when` always holds; with none holding the quest waits). Without `next` the quest goes on to
  the next stage in the file, or succeeds after the last. A stage whose required objectives are
  met applies its rewards, then goes on.
- An `end` stage (`"success"` or `"failure"`) finishes the quest when reached and has no
  objectives, rewards, `fail_when` or `next`.

```json
{"format": 1, "title": "The lost lamb", "start_when": {"met_mira": true},
 "external": ["lamb_found", "wolf_seen", "kept_lamb"],
 "stages": [
   {"id": "find", "journal": "Mira's lamb ran off into the hills.",
    "objectives": [{"id": "search", "text": "Find the lamb", "when": {"lamb_found": true}},
                   {"id": "wolf", "text": "Spot the wolf", "when": {"wolf_seen": true},
                    "optional": true}],
    "next": [{"when": {"kept_lamb": true}, "stage": "thief"}, {"stage": "return"}]},
   {"id": "return", "journal": "I found the lamb.",
    "objectives": [{"id": "give", "text": "Bring it to Mira", "when": {"lamb_returned": true}}],
    "rewards": {"coins": "+5"}},
   {"id": "thanks", "journal": "Mira was overjoyed.", "end": "success"},
   {"id": "thief", "journal": "I kept the lamb.", "end": "failure"}]}
```

The system emits, about the log's entity, `quest_started` (`quest`), `quest_stage_changed`
(`quest`, `stage`, `previous`), `quest_objective_done` (`quest`, `stage`, `objective`) and
`quest_finished` (`quest`, `result`: `succeeded` or `failed`). Titles, journal text and
objectives are translated (`l10n::tr`) when [`quest.state`](commands.md#queststate) or
`npc::quests_of` show them, and `l10n.extract` collects them.

| Component | Fields (defaults) |
| --- | --- |
| `QuestLog` | `quests` `{}` (by `.quest.json` path: `state` `"waiting"`, `"active"`, `"succeeded"` or `"failed"`, the `stage` it is at, the stages `reached` and the objectives `done` in it), `facts` `{}` (the story's facts by name; a fact not here is 0), `enabled` `true` |

## Dialogue

A `.dialogue.json` file (`slash-cli schema dialogue`) is a conversation an NPC has with a
listener, usually the player. `start` is the first line's ID or branches
`{"when": {...}, "line": "<id>"}`, and `lines` holds every line by ID: who says it (`speaker`,
else the speaking entity's ID), its `text`, its `effects` and a `start_quest`, then either
`choices` or `next` (an ID or branches; without it the conversation ends). Each choice has the
`text` the listener says, conditions `when` it is shown, its `effects`, a `start_quest` and its
`next`. Conditions and effects name the listener's story facts, or as `self.<name>` the speaking
NPC's own facts, so what an NPC was told changes its plans.

```json
{"format": 1,
 "start": [{"when": {"lamb_found": true}, "line": "found"}, {"line": "hello"}],
 "lines": {
   "hello": {"speaker": "Mira", "text": "Have you seen my lamb?",
             "choices": [{"text": "I'll look for her.", "effects": {"met_mira": true},
                          "start_quest": "quests/lamb.quest.json", "next": "hope"},
                         {"text": "Not now.", "next": "bye"}]},
   "hope": {"speaker": "Mira", "text": "Thank you!", "effects": {"self.hopeful": true}},
   "found": {"speaker": "Mira", "text": "My lamb!", "effects": {"lamb_returned": true}},
   "bye": {"speaker": "Mira", "text": "Oh."}}}
```

A `Conversation` component on the listener keeps where it is. Reaching a line applies its
effects and starts its quest; choosing applies the choice's. Speakers, lines and choices are
translated as they are shown ([`dialogue.state`](commands.md#dialoguestate),
`npc::current_line`). `npc::start_dialogue` and `npc::advance_dialogue` (and
[`dialogue.start`](commands.md#dialoguestart) and [`dialogue.choose`](commands.md#dialoguechoose))
run it, emitting `dialogue_line` (`dialogue`, `line`, `speaker`) and `dialogue_ended` (`dialogue`,
`line`) about the listener. A line with both `choices` and `next`, and a `next` or `start` naming
a line the file lacks, are errors.

| Component | Fields (defaults) |
| --- | --- |
| `Conversation` | `dialogue` `""` (the `.dialogue.json` file; empty when not talking), `line` `""`, `speaker` null, `said` `[]` (the lines said, in order) |

[`quest.check`](commands.md#questcheck), which `test.run` runs, checks the quests and dialogue
together from every value any file sets each fact to: quests that can't start or be finished,
stages and lines nothing reaches, objectives and choices that never hold. `scene validate` and
`scene format` take both kinds of file, and exports ship them.
[examples/npc-stories](../../examples/npc-stories/) has a village with a questline, a
conversation in two languages and watchmen on their rounds in 2D and 3D.

## Visual effects

A `.vfx.json` file (`slash-cli schema vfx`) is a visual effect, after Unreal's Niagara systems It
lays layers on one timeline. Each layer is an entity of components, written as a scene writes them:
particles (`Emitter3D`, `GpuEmitter3D` and their 2D forms, with trails, mesh particles and flipbooks
as those components draw them), `Decal`s, lights, sounds, screen flashes (a `Widget` with a
`ColorFill`), `CameraShake`s or anything else a scene holds. A layer appears at its `start`, has its
fields moved along `curves` while it lasts and goes at its end; an emitter stops emitting and goes
once its particles' `lifetime` has passed, so they finish what they started. Any value may be an
expression (`"=8 * intensity"`) over the recipe's `parameters`, which an effect sets, and `detail`;
curves also read `t` (seconds into the layer) and `life` (`t` over the layer's length). Whole
numbers come out as integers, and two whole numbers divide as integers (`"=size / 2.0"` keeps the
fraction).

```json
{"format": 1, "name": "Explosion", "duration": 2,
 "parameters": {"size": 1, "color": [1, 0.55, 0.2, 1]},
 "layers": [
   {"name": "flash", "duration": 0.4,
    "components": {"PointLight3D": {"light_color": "=color", "omni_range": "=8 * size"}},
    "curves": {"PointLight3D/light_energy": {"keys": [[0, 12], [0.4, 0]], "ease": "smooth"}}},
   {"name": "smoke", "start": 0.2, "detail": 0.6,
    "components": {"Emitter3D": {"amount": 24, "lifetime": 1.5}}},
   {"name": "scorch", "start": 0.1, "world": true,
    "components": {"Decal": {"size": ["=3 * size", 1, "=3 * size"]}}}],
 "lod": [{"distance": 25, "detail": 0.5}, {"distance": 60, "detail": 0.25}],
 "budget": {"particles": 64, "lights": 1}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | | `1` |
| `name` | `""` | What it is called |
| `dimension` | `"3d"` | `3d` (a `VisualEffect3D` plays it) or `2d` (a `VisualEffect2D`) |
| `duration` | `1` | Seconds it lasts |
| `loop` | `false` | Whether it starts again at its end, each cycle's emitters seeded apart |
| `parameters` | `{}` | Parameters by name with their defaults: numbers, booleans, strings or arrays (colors) |
| `layers[]` | | `name` (letters, digits, `_`), `start` `0`, `duration` `0` (lasts to the end), `offset` (`[x, y, z]` or `[x, y]` in the effect's space), `rotation` (Euler radians, or radians in 2D), `components`, `curves`, `detail` `0` (the least level of detail it plays at), `world` `false` (stays where it appeared: a scorch rather than a flame that follows) |
| `layers[].curves` | `{}` | By field path (`PointLight3D/light_energy`, `ColorFill/color/a`): keys of `[seconds into the layer, value]` in order, or `{"keys": [...], "ease": "linear"}` (`linear`, `smooth` or `step`) |
| `lod[]` | `[]` | Nearest first: from `distance` (meters, 2D pixels) from the current camera on, the effect plays at `detail`: layers needing more drop and emitters' `amount` is scaled by it (never below 1) |
| `budget` | no limit | What it may cost at its busiest at full detail: `particles` (every emitter's amount), `lights`, `sounds`, `decals` and `layers` playing at once; `vfx.check` reports what goes past |

`scene validate` and `scene format` take it; validation also finds expressions that don't parse,
layers named twice, curve keys out of order and levels of detail out of order.

| Component | Fields (defaults) |
| --- | --- |
| `VisualEffect3D` | `recipe` `""`, `parameters` `null` (values over the recipe's), `playing` `true`, `time` `0` (seconds in), `speed_scale` `1`, `lod_bias` `1` (the camera's distance is divided by it), `seed` `0` (added to its emitters' seeds), `free_on_finish` `false` (remove it once a one-shot has finished, or a loop has been stopped, and its particles have gone) |
| `VisualEffect2D` | the same, on a `Transform2D` |
| `VfxPart` | `effect` `""`, `layer` `""`, `cycle` `0`, `linger` `-1` (seconds left for its particles once its layer ended; below 0 playing) |
| `CameraShake` | `strength` `0.1` (meters in 3D, pixels in 2D), `frequency` `12` (shakes a second), `radius` `0` (in which it reaches the camera, less with distance; 0 everywhere), `enabled` `true` |

The `vfx` system (priority 1090, before the particle systems) plays each effect: a layer plays as
the entity `<effect>_<layer>` with a `VfxPart` (numbered past taken names), placed under the
effect in its `Transform3D` or `Transform2D` children (`world` layers are `top_level`, left
where they appeared; layers with a `Widget` are on the screen). It emits `vfx_started` and
`vfx_finished`, and `vfx_failed` once for a recipe or layer that can't play. Parts of an effect
that is removed go with it. Every enabled `CameraShake` shakes the current `Camera3D`'s
`h_offset` and `v_offset` and the current `Camera2D`'s `offset` with smooth noise hashed from its
ID, taking off what it added the tick before, so the camera's own offset comes back.
`world::camera_shake_offsets` says what shakes add now.

A layer can pour fluids: its `FluidEmitter3D`s and `FluidEmitter2D`s stop when it ends, and a
part holding its own `Fluid3D` or `Fluid2D` lingers while its particles last (the recipe's
`lifetime`, or 10 seconds for one that lives for ever), going as soon as they are gone.

### Particle simulation

Simulation stages run over CPU particles, after Unreal's Niagara modules: a
`ParticleSimulation3D` on an entity with a `Emitter3D`, or a `ParticleSimulation2D` on one
with a `Emitter2D`, works on its particles each tick after the emitter moved them (the
`particle_simulation_3d` and `particle_simulation_2d` systems, priority 1105, between the CPU
particles and the GPU ones). In order: new particles take their attributes; neighbors push
apart, pull together and line up; curl noise, attractors (3D) and drag change their velocity and
the speed limits hold it, the change moving them this tick too; they collide; attributes worked
out each tick are; then events fire. Results are the same on any number of threads and every
platform (`world::run_stages`, `slash/world/particle_sim.hpp`, built with `-ffp-contract=off`).

```json
"ParticleSimulation3D": {
  "collide": "colliders", "bounce": 0.3,
  "neighbor_radius": 0.5, "separation": 1, "cohesion": 0.4, "alignment": 1,
  "curl_strength": 2, "max_speed": 3,
  "attributes": [{"name": "alpha", "value": "1 - age / lifetime", "every_tick": true}],
  "events": [{"on": "collision", "spawn": "mist", "count": 2, "speed": 1}]
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `enabled` | `true` | Runs the stages. |
| `neighbor_radius` | `0` | How far a particle feels its neighbors; 0 turns flocking off. Neighbors are found by sorting particles along a Morton curve by their cells of this size and looking up a cell and those round it (27, or 9 in 2D) with binary searches, so no grid is kept. |
| `max_neighbors` | `16` | The most neighbors a particle feels, the nearest first (1 to 256). |
| `separation` | `0` | How hard neighbors push apart, more the closer they are. |
| `cohesion` | `0` | How hard a particle is pulled toward its neighbors' middle (per second squared). |
| `alignment` | `0` | How fast a particle turns to its neighbors' mean velocity (per second). |
| `curl_strength` | `0` | Acceleration of curl noise, which swirls without gathering or spreading particles. |
| `curl_scale` | `1` (`64` in 2D) | The size of its swirls, in meters or pixels. |
| `curl_speed` | `0` | How fast the noise moves. |
| `attractors` | `0` | 3D only: how much `GPUParticlesAttractor*3D`s push these particles (1 as they push GPU particles). |
| `drag` | `0` | The share of velocity lost a second. |
| `min_speed`, `max_speed` | `0` | Speed limits; 0 is none. |
| `collide` | `"none"` | 3D: `colliders` (the `GPUParticlesCollision*3D`s), `depth` (what the current `Camera3D` sees: a 160x90 image of the meshes' depths in front of it, as Niagara's depth buffer collision) or `both`. 2D: `occluders` (`Occluder2D`s and tile occluders with `sdf_collision`, in the world's canvas). |
| `collision_radius` | `0.05` (`2` in 2D) | How near a particle comes to what it collides with. |
| `response` | `"bounce"` | `bounce` (by `bounce` and `friction`), `stick` (stops it) or `kill`. |
| `bounce` | `0.3` | The share of its speed into the surface sent back. |
| `friction` | `0.2` | The share of its speed along the surface lost. |
| `depth_thickness` | `0.5` | 3D only: how far behind what the camera sees a particle still counts as touching it. |
| `attributes` | `[]` | At most 8 named values a particle carries: `name`, `value` (an expression) and `every_tick` (`false` works it out once, when the particle starts). |
| `events` | `[]` | Rules that answer `collision`, `death` or `location`. |

An attribute's value reads the particle's `age`, `life` (age over lifetime), `lifetime`, `speed`,
`x`, `y`, `z`, `vx`, `vy`, `vz` (in its emitter's space), `neighbors`, `index`, `collided`,
`random` (0 to 1, fixed for its life), the simulation's `time` and `delta`, and attributes before
it; a name it can't read is refused with the JSON Pointer of the value. Three names change the
particle: `size` scales it, `alpha` multiplies its color's alpha and `kill` above 0.5 ends it.
An expression that fails as it runs leaves its value at 0 and is logged once.

| Event field | Default | Meaning |
| --- | --- | --- |
| `on` | `"death"` | `collision`, `death` or `location`. |
| `region_position`, `region_size` | `[0, 0, 0]` | For `location`: a box in the world (a rect in 2D, z ignored) the particle is in. |
| `chance` | `1` | The share of times it fires, drawn from the particle and the tick. |
| `spawn` | `""` | Another entity's `Emitter3D` (or `Emitter2D`) to start particles in, where the particle is, even when it isn't emitting (at most 4096 a tick's events keep alive). |
| `count` | `1` | Particles it starts (at most 256 an event). |
| `speed` | `0` | Their speed, in random directions. |
| `inherit_velocity` | `0` | The share of the particle's velocity they take. |
| `name` | `""` | When set, emits a `particle_event` world event about the emitter, its data the `name`, `on` and the world `position`; at most 8 an emitter a tick. |
| `kill` | `false` | Ends the particle when it fires. |

A `ParticleSimulation3D` beside a `GpuEmitter3D` runs on the device instead, after each step
of its particles (`scene3d::gpu_stages`, `render::ParticleStages3D` on each `ParticleStep3D`):
its neighbor stage (at most 32 neighbors), curl noise, drag and speed limits, in the plane when
the process material's `disable_z` is set. Each step, a pass keeps every particle's place and
velocity and writes its key (the Morton code of its cell, then its index), the bitonic sort the
draw passes use sorts the keys, and a pass a particle finds its neighbors with binary searches
over them and changes its velocity, so no particle sees another's new values and the order
threads run in changes nothing. The particle's `userdata.x` holds how many neighbors it felt.
`shaders/particles_stages_3d.hlsl` is the compute shader on Vulkan, Metal, Direct3D 12 and
WebGPU, and `render::run_particle_stages_3d` (`engine/render/src/particles3d.cpp`) its CPU twin,
which the software and OpenGL devices and `particles.eval` run. Attractors are the GPU
particles' own; `attributes`, `events` and `collide` are the CPU stages' alone and do nothing
here.

### Screen distortion

`ScreenDistortion3D` and `ScreenDistortion2D` bend the picture of the world as a heat haze, a
shockwave's refracting ring, ripples or a lens does (Niagara uses a
distortion material). A recipe layer can hold one and move its
`progress` or `strength` along curves. `CanvasRenderer` draws the world, with the canvas layers
below it, into a texture, then shows it through a grid of triangles (96 cells across) whose
texture coordinates are moved by each distortion, so every device draws the same pixels with no
shader of its own; the world's controls and the canvases above it are drawn over it unbent. A
2D one is placed by its canvas's screen transform and its `radius` is in pixels; a 3D one is
placed and sized through the current `Camera3D` and its `radius` is in meters (behind the camera
it bends nothing). `canvas::distortions`, `distortion_offset` and `distortion_mesh`
(`slash/canvas/distortion.hpp`) give what a frame bends, and `CanvasRenderer::distortions_drawn`
counts them.

| Field | Default | Meaning |
| --- | --- | --- |
| `mode` | `"heat"` | `heat` (smooth noise rising at `speed`, `frequency` cells across the radius), `shockwave` (a ring at `progress` of the radius, `width` of it wide: just outside it pushed out, just inside pulled in), `ripple` (`frequency` rings moving out at `speed` a second) or `lens` (bulges from the middle) |
| `radius` | `1` (`48` in 2D) | How far it reaches, falling off smoothly to nothing there |
| `strength` | `6` | The most it moves the picture, in pixels |
| `progress` | `0.5` | Where a shockwave's ring is, from 0 (the middle) to 1 (the edge) |
| `width` | `0.25` | How wide a shockwave's ring is, as a share of the radius |
| `frequency` | `3` | Heat's noise cells, or ripples' rings, across the radius |
| `speed` | `1` | How fast heat rises and ripples move, a second |
| `enabled` | `true` | Whether it bends |

### Effects from the tools

The creature, vehicle, character and foliage recipes (`.creature.json`, `.vehicle.json`,
`.character.json`, `.foliage.json`) take a `vfx` object naming a `.vfx.json` recipe per world
event, as Niagara components on a Blueprint answer its events:

```json
"vfx": {"creature_attacked": "fx/dust.vfx.json", "killed": "fx/feathers.vfx.json"}
```

At the start of each tick the `vfx` system plays what the tick before's events ask (at most 16
a tick): an event about an entity drawn from such a recipe (a `Creature3D` or `Creature2D`, a
`Vehicle3D` or `Vehicle2D`, a `Character2D`, a `Model3D` drawing a `.character.json`, or a
`Grains3D` or `Grains2D`)
whose kind the recipe names starts a one-shot `<entity>_<event>` (numbered past taken names)
with a `VisualEffect3D` or `VisualEffect2D` and `free_on_finish`, at the event's `position`
(or `at`, as grains' events say it) when its data has one, else at the entity. Foliage events (`foliage_parted`,
`foliage_harvested`) look the recipe up by their data's `type`. A vehicle's `running` effect is
not an event: `<vehicle>_running` follows the vehicle while its throttle is open and stops,
letting its particles finish, when it closes. The foliage system emits `foliage_parted` when a
body starts to push an instance aside (at most 8 a tick; data `type`, `group`, `instance` and
`position`). `world::vfx_hooks_of`, `foliage_vfx_hooks` and `play_vfx`
(`slash/world/vfx.hpp`) do the same from gameplay code.

## Fluids

Liquids and gases simulated as particles with no grid (SlashEngine's own),
after Niagara Fluids. A `.fluid.json` recipe (`slash-cli schema fluid`; `slash/world/fluid.hpp`)
says what a fluid is, and `extends` another as a JSON Merge Patch:

```json
{"format": 1, "name": "Water", "particle_radius": 0.05, "iterations": 3, "viscosity": 0.02,
 "max_particles": 2000, "look": {"color": [0.15, 0.4, 0.85, 0.9]},
 "budget": {"particles": 2000, "work": 200000}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `kind` | `"liquid"` | `"liquid"` or `"gas"` (smoke, steam, fire) |
| `space` | `"3d"` | `"3d"` (meters) or `"2d"` (pixels, seen from the side, y down) |
| `particle_radius` | `0.05`, `4` in 2D | Particles sit twice this apart at rest |
| `rest_density` | `1000`, `1.2` for a gas | Mass a cubic meter (a square meter in 2D) |
| `iterations`, `substeps` | `3`, `1` (`2` for 2D liquids) | Density solver passes a step, steps a tick |
| `relaxation` | `0.2` | How soft the density constraint is |
| `viscosity` | `0.02` | The share of neighbors' relative velocity taken (XSPH) |
| `surface_tension` | `0.2`, `0` for a gas | How hard particles pull together |
| `vorticity` | `0.05` | Vorticity confinement |
| `gravity_scale` | `1`, `0` for a gas | How much gravity pulls |
| `drag` | `0`, `2` for a gas | Velocity lost a second; a gas's pull toward the wind |
| `lifetime` | `0`, `4` for a gas | Seconds a particle lives; 0 for ever |
| `max_particles` | `4096` | The most it holds (up to 65536) |
| `bounce`, `friction` | `0`, `0.1` | What surfaces send back and take along them |
| `gas` | | `buoyancy` (1.5: lift as a share of gravity, times the gas's rise over its absolute temperature, as Boussinesq's), `ambient_temperature` (20), `cooling` (0.6), `diffusion` (0.3), `dissipation` (0.15), `ignition` (250), `burn_rate` (1.5), `heat` (600), `smoke_yield` (1), `vortex_share` (0.1), `vortex_strength` (0.5), `spread` (0.05) |
| `look` | | `color`, `foam`, `smoke` and `fire`, as `[r, g, b, a]`; `surface` (`true`: a liquid draws as one smoothed surface with its spray as drops; `false`, a disc a particle), `depth` (8 particle radii: how deep a liquid shows its color's full alpha) and `shadow` (`1`: how dark smoke shades the smoke behind it from the light) |
| `budget` | | `particles` and `work` (neighbor visits a tick), which `fluid.check` holds it to |

A liquid is position-based fluids (Macklin and Müller): each substep moves particles by gravity
and the acceleration given, then a density constraint pushes apart those packed past rest
density, then they collide, take XSPH viscosity, pull together by cohesion and keep their
swirls by vorticity confinement. A gas carries `temperature`, `smoke` and `fuel`: hotter than
ambient it rises, it cools toward ambient and shares heat and smoke with its neighbors, fuel
above `ignition` burns into heat and smoke, smoke thins away, a `vortex_share` of particles (by a
hash of their number) swirl their neighbors, and crowded particles push apart by `spread`.
Neighbors are found by sorting particles along a Morton curve (`world::NeighborIndex`), at most
48 each in the curve's order; the work is split over the job pool by particle and the module
builds with `-ffp-contract=off`, so a fluid steps the same bits on any number of threads.

| Component | Fields |
| --- | --- |
| `Fluid3D`, `Fluid2D` | `recipe`, `enabled`, `overrides` (a merge patch), `fill_size` (a block filled once at the entity), `fill_velocity`, `bounds_size` (a box at the entity the particles stay in); 3D: `visible`, `layers`, `cast_shadow`; 2D: `visible`, `z_index`, `sort_order_relative`, `modulate`, `light_mask` |
| `FluidEmitter3D`, `FluidEmitter2D` | `fluid` (the fluid entity; empty for the fluid on its own entity or the nearest one above it), `rate` a second, `speed`, `spread` (radians), `radius`, `temperature`, `smoke`, `fuel`, `enabled`, `inherit_velocity` (`1`: the share of the emitter's own motion its particles take), `direction` |
| `FluidSink3D`, `FluidSink2D` | `fluid` (empty for every fluid), `size`, `enabled`: removes the particles in its box |

The `fluids` system (priority 958, after physics; added by `canvas::install`) fills, pours into,
steps and drains each fluid, and drops particles that go non-finite or outlive `lifetime`.
Particles live beside the components by entity ID (`world::fluid_particles`), so saving and
undo leave them alone. Gravity is the project's `physics_3d` or `physics_2d` gravity; gases with
`drag` drift with `WindSource3D`s and `WindSource2D`s. Particles collide with 3D and 2D physics
bodies (`world::FluidHost`, which physics3d and physics2d set: each particle a sphere against the
Jolt bodies its bounds reach, or a circle against the Box2D shapes by their manifolds), and push
rigid bodies back with the impulse it took to move them out. They also land on soft bodies and
`Cloth3D`s (their faces as a sheet as thick as their points' radius plus a centimeter) and on
`Cloth2D`s (the outline of the triangles they draw, torn ones left out), pushing the face's or
side's points back by their inverse masses. `PhysicsField3D`s and `PhysicsField2D`s with
`particles` on act on each particle as a kilogram: forces add to gravity, velocities set its
velocity, `anchor` holds it where it is and `kill` removes it. An emitter on any body (a
creature's mouth, a vehicle's exhaust, a hose in a character's hand) pours into the fluid it
names, or the one it is on or under, and throws its particles along with its own motion by
`inherit_velocity`. A `Fluid3D`/`Fluid2D` with emitters can be a layer of a `.vfx.json` effect
(see [Visual effects](#visual-effects)). A `Fluid3D` draws its particles as
discs facing the camera, a liquid's lit and whiter as foam where it runs faster than 40 particle
radii a second, a gas's blended by its smoke and glowing toward the fire color from four fifths
of ignition; a `Fluid2D` draws the same discs in its canvas (`world::fluid_color`,
`scene3d::fluid_quads`).

## Grains

Sand, mud, snow, rubble and flesh as round grains (SlashEngine's own), stepped by XPBD: each
substep moves grains by gravity, then moves them to meet their constraints and reads their
velocities back from how far they went. A `.grains.json` recipe (`slash-cli schema grains`;
`slash/world/grains.hpp`) says what they are, and `extends` another as a JSON Merge Patch:

```json
{"format": 1, "name": "Brick", "grain_radius": 0.05, "packing": "hex", "friction": 0.7,
 "glue": {"reach": 1.5, "break": 0.3}, "attachment": {"start": "dormant"},
 "look": {"color": [0.62, 0.3, 0.22, 1]}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `space` | `"3d"` | `"3d"` (meters) or `"2d"` (pixels, seen from the side, y down) |
| `grain_radius` | `0.05`, `4` in 2D | Grains sit twice this apart at rest |
| `packing` | `"cubic"` | `"cubic"` rows, or `"hex"`: every other row shifted half a grain and rows closer, so more grains fill a shape |
| `density` | `1600` | Mass a cubic meter (a square meter in 2D, at 100 px a meter), for what grains push bodies with |
| `iterations`, `substeps` | `4`, `2` | Solver passes a substep, substeps a tick |
| `solver` | `"auto"` | Where the passes run: `"auto"` on the GPU for bodies of 2048 grains or more when the game's device solves grains, else the CPU; `"cpu"` always the CPU, the same bits on every machine |
| `friction` | `0.5` | How much grains grip each other and colliders (0.2 snow, 0.6 sand) |
| `bounce` | `0` | The share of speed into a collider sent back |
| `gravity_scale`, `drag` | `1`, `0` | How much gravity pulls; velocity lost a second |
| `max_grains` | `8192` | The most it holds (up to 65536) |
| `glue` | | `reach` (`0`: grains within this many spacings when filled are glued; 1.5 takes the diagonals too), `stiffness` (`1`: the share of a link's error fixed a pass), `break` (`0`, never: the stretch, a share of the rest length, that tears a link), `plasticity` (`0`: the share of stretch past `yield` a link keeps as its new rest length a second, so dents stay) and `yield` (`0.1`) |
| `clumping` | `0` | How hard loose grains near each other pull together (wet sand, snow) |
| `attachment` | | `start` (`"free"`; `"dormant"`: grains move with their entity as one piece until woken; `"attached"`: held to their place on it by a spring), `stiffness` (`0.2`) and `break` (`0`, never: the distance from its place that frees an attached grain) |
| `infection` | `0` | The share of a woken grain's dormant neighbors it wakes a second, so waking spreads through a body |
| `look` | | `color` (sand), `color_jitter` (`0.08`: how much each grain's shade varies), `wound` and `wound_mix` (`0`: how far grains whose glue tore turn toward the wound color), `upres` (`1` to `8`, default `1`: points each grain draws as), `strands` (`false`: stretched glue draws as strands), `strand_width` (`0.3` of a grain's width) and `surface` (`false`; 3D: one smooth surface instead of discs) |
| `budget` | | `grains` and `work` (neighbor visits a tick) |
| `vfx` | | Effects its events play (`grains_torn`, `grains_detached`, `grains_woke`), as in [VFX hooks](#vfx-hooks) |

Each pass, every grain gathers its own corrections (Jacobi, averaged over its constraints): it
moves out of the grains it overlaps by its share of their inverse masses, with friction taking
back their sliding past each other up to its grip; clumping pulls loose touching grains
together; glue pulls linked grains to their rest length by `stiffness`; and an attached grain is
pulled toward its place. Dormant grains weigh nothing to the solver: they don't move for their
neighbors. After the passes grains collide with physics bodies and the bounds, then glue tears
past `break` (marking both grains wounded), gives past `yield` by `plasticity`, and attachments
break past their distance. Colliders and the bounds grip the grains resting on them by
`friction`, and a loose grain gains at most 20 radii a second from being pushed out of others,
so a landing pile doesn't fling grains off it. Neighbors are found with the fluids' `world::NeighborIndex`, at most
32 each, the work is split over the job pool by grain and the module builds with
`-ffp-contract=off`, so grains step the same bits on any number of threads.

A body of 2048 grains or more whose recipe's `solver` is `"auto"` hands each substep's passes to
the world's solver when it has one (`world::set_grains_solver`): a game whose device solves
grains on the GPU (`RenderDevice::gpu_grains()`: the GPU device on Vulkan and Metal and the
WebGPU device) sets one that runs them as compute dispatches of `shaders/grains.hlsl`, a thread a
grain, and reads the places back (`scene3d::install_grains_solver`). The rest of the substep
(neighbors, colliders, velocities, tearing) stays on the CPU. `render::solve_grains` is the
shader's CPU twin; the GPU's results match it within float rounding (Metal compiles with fast math,
so there they drift up to a few thousandths of a unit), not bit for bit, so set
`solver` to `"cpu"` where replays must repeat exactly. Headless runs and the editor's sessions
have no device and always solve on the CPU.

| Component | Fields |
| --- | --- |
| `Grains3D`, `Grains2D` | `recipe`, `enabled`, `overrides` (a merge patch), `shape` (`"box"`, `"sphere"` (a disc in 2D), `"model"` in 3D or `"polygon"` in 2D), `fill_size` (the box or sphere centered on the entity, filled once; a sphere is `fill_size`'s x across), `fill_velocity`, `bounds_size` (a box at the entity they stay in), `attach_to` (the entity dormant and attached grains hold to, such as a bone's or a body's; empty for its own); 3D: `model` (with shape `"model"`, the model whose volume it fills), `visible`, `layers`, `cast_shadow`; 2D: `polygon` (with shape `"polygon"`, the outline it fills, in pixels from the entity), `visible`, `sort_order`, `sort_order_relative`, `tint`, `light_layers` |
| `GrainsActivator3D`, `GrainsActivator2D` | `grains` (the body to wake; empty for every one), `shape` (`"sphere"` of `radius`, or `"box"` of `size`), `phase` (`"free"` or `"attached"`), `push` (the speed woken grains are pushed from its middle at), `enabled`: wakes the grains inside it each tick |

The `grains` system (priority 958, after the fluids; added by `canvas::install`) fills each body
once, wakes grains by activators and infection, and steps it. Grains woken free by an activator
or by damage break off the dormant grains they were glued to; grains woken by infection keep
their glue. `damage.apply` at a point with a radius and no `id` wakes every body's grains within
the radius, pushed away at its `push` (`world::wake_grains_area`). Grains collide with 3D and 2D
physics bodies through the fluids' host, push the bodies they hit, and take
`PhysicsField3D`/`PhysicsField2D` forces as particles do. 3D grains also meet the GPU
particles' colliders (`ParticleColliderSphere3D`, `ParticleColliderBox3D` and the baked shapes
of `ParticleColliderSdf3D`, on any layer; height fields aren't read), which hold still and grip
them by the recipe's `friction` (`world::set_grains_contact_source`, set by
`scene3d::install_grains_colliders`). Grains live beside the components by
entity ID (`world::grains_of`), so saving and undo leave them alone. The system emits
`grains_torn` (`count`, `at`: the middle of the glue that tore), `grains_detached` (`count`,
`at`: the middle of the grains whose attachment broke), `grains_woke` (`count`; `at`, the point
hit, when damage woke them) and `grains_failed` (`error`: a recipe that doesn't load or a space that
doesn't match).

Grains draw as round discs facing the camera, with the fluids' disc image (`made:fluid/disc`),
each grain in its color, its normals bulging so light rounds it; a `Grains3D` as one mesh
(`scene3d::grain_quads`, shadows by `cast_shadow`), a `Grains2D` as sprites. With `upres` above 1
each grain draws as that many smaller points, the extra ones a third of the way or less toward
the grains still glued to it (round a loose grain), so a body looks finer than the grains it
steps and its torn edges stay rough (`world::grain_draw_points`). With `strands` on, glue
stretched a tenth past its rest so its grains no longer touch draws as a strip between them,
`strand_width` of a grain wide, as flesh pulls apart in strings (`world::grain_strands`).

With shape `"model"` a `Grains3D` fills the closed volume of `model` (any model a `Model3D`'s
`mesh` names, every part where its node puts it at rest, in the entity's space;
`world::fill_grains_volume`): a lattice point is inside when a line from it along x crosses the
model's triangles an odd number of times. Each grain keeps the texture coordinates of the point
on the model's surface nearest it. With the look's `surface` on, a `Grains3D` draws as one
smooth surface instead of discs (`scene3d::grain_surface`): surface nets over the sum of a soft
bump round each grain, a lone grain's surface 1.3 radii out, each corner colored by and taking
the texture coordinates of the grain nearest it, textured with the albedo image of the model's
first material when it filled a model (set the look's `color` to white to see it as is). Pieces
that drift apart get surfaces of their own, so a torn body shows its insides. A `Grains2D` with
shape `"polygon"` fills its outline (even-odd). A model that doesn't load is reported once in the
log and the body stays empty.

## Water

Oceans, lakes and rivers (SlashEngine's own), after Unreal's Water plugin and
its buoyancy component. A `.water.json` recipe (`slash-cli schema water`;
`slash/world/water.hpp`) says what a body of water is, and `extends` another as a JSON Merge
Patch:

```json
{"format": 1, "name": "Sea", "kind": "ocean",
 "wind": {"speed": 8, "direction": [1, 0.3], "count": 6},
 "look": {"shallow": [0.1, 0.6, 0.6, 0.5], "deep": [0.02, 0.1, 0.25, 0.95]}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `kind` | `"lake"` | `"lake"` (a box of `size`), `"ocean"` (no edge) or `"river"` (along a `Spline3D`) |
| `space` | `"3d"` | `"3d"` (meters, y up) or `"2d"` (pixels, seen from the side, y down) |
| `waves` | none | Up to 16 Gerstner waves: `direction` (`[x, z]`; 2D waves run along x), `wavelength` (8), `amplitude` (0.2), `steepness` (0.5: how far crests lean toward each other, 1 at most), `speed` (0: deep water's, `sqrt(g / k)`), `phase` |
| `wind` | none | Waves raised by a wind of `speed` (6 m/s, 300 px/s) along `direction`: `count` (6) waves round the Pierson-Moskowitz peak, a significant height of `0.21 speed² / g`, turned up to `spread` (0.6 radians) either way, with `steepness` (0.6) and phases hashed from `seed` (1) |
| `density` | `1000`, `0.001` in 2D | Mass a cubic meter (a square pixel in 2D) |
| `buoyancy` | `1` | Lift as a share of the water displaced |
| `drag`, `angular_drag` | `1`, `1` | The share of a floating body's speed relative to the water, and of its spin, taken a second, under water |
| `heave_damping` | `8` | The share of a body's speed up and down taken a second where it is wet, which settles its bobbing as the waves it makes would |
| `current` | none | The water's own velocity (`[x, z]` m/s, or `[x]` px/s), which carries waves and bodies |
| `flow` | `1.5` m/s, `60` px/s | A river's speed down its path, slowing to 0 at its banks |
| `ripples` | | `wavelength` (0.5 m, 30 px), `speed` (0: deep water's), `decay` (1 a second) and `splash` (1: how big rings are) |
| `look` | | `shallow`, `deep` and `foam` as `[r, g, b, a]`; `clarity` (4 m, 200 px: the depth it turns deep by), `crest_foam` (0.85: how sharp a crest foams), `shore_foam` (0.6 m, 12 px: the depth the shallows foam to), `roughness` (0.04), `spacing` (0.5 m, 8 px: the drawn grid's cells) and `view` (120 m: how far an ocean draws) |

The surface moves as Gerstner waves sum: each point of the rest plane goes round its wave's
orbit, `steepness` shared among the waves so they never loop. The height over a place is found by
undoing the waves' sideways shift in five fixed-point steps, and the normal, the water's velocity
and crest foam (where the surface is squeezed together) come from the same sums. Waves shoal:
they shrink where the water is shallower than a third of their length. Rings spread from where
bodies and liquid go in, as bells that travel at their `speed` and die by `decay`, at most 64 a
body, close ones adding up. A lake's or river's ground is measured once under a grid of up to
128 by 128 cells by rays down past what moves (rigid and character bodies), so the water knows
its depth, foams in the shallows and fades toward its shores. Its math builds with
`-ffp-contract=off` and its clock counts ticks, so waves are the same bits everywhere.

| Component | Fields |
| --- | --- |
| `Water3D` | `recipe`, `overrides` (a merge patch), `size` (`[x, z]` meters, a lake's area; default 20 by 20), `path` (a river's `Spline3D` entity), `width` (a river's, 4 m), `visible`, `layers` |
| `Water2D` | `recipe`, `overrides`, `width` (640 px) and `depth` (200 px) from the entity's place, its surface at rest; `visible`, `z_index`, `sort_order_relative`, `modulate`, `light_mask` |

The `water` system (priority 959, after physics and fluids; added by `canvas::install`) keeps the
water's clock and rings. A rigid or character body whose middle goes under the surface emits
`water_entered` (and `water_exited` when it comes out), with the `water` and its vertical
`speed`, and rings the water; one moving along the surface leaves a wake of rings. A liquid
`Fluid3D` or `Fluid2D` falling into it is taken in where it lands, ringing. A recipe that can't
be read emits `water_failed` once and warns. Rigid bodies float: physics3d and physics2d measure
each one at points through its shape (4 by 4 by 4 in 3D, 6 by 6 in 2D, those inside its shape),
lift each by the weight of the water it stands for (Archimedes) and drag it toward the water's
velocity, so waves rock and currents carry it, as Unreal's pontoons. They feel the waves,
current and shores but not the rings, which are too small and quick to push them. A `Water3D` draws a grid
displaced by the waves (an ocean's round the camera, a river's along its path), colored from
shallow to deep by depth and whitened by foam; a `Water2D` draws its surface, a foam band and
its body fading down in its canvas. Gameplay code samples it with `world::sample_water` and
rings it with `world::add_water_ripple`.

## Particles

Each tick, after physics, the `cpu_particles_2d`
system (priority 1100) emits, moves and ages every `Emitter2D`'s particles on the CPU, and
`CanvasRenderer` draws them with the sprites. [examples/particles](../../examples/particles/) has
a fountain, a one-shot burst, smoke and a ring of orbiting particles.

```json
"fountain": {
  "components": {
    "Emitter2D": {
      "amount": 32,
      "color_ramp": [
        {"color": [0.6, 0.85, 1.0, 1.0], "offset": 0.0},
        {"color": [0.3, 0.5, 1.0, 0.0], "offset": 1.0}
      ],
      "direction": [0.0, -1.0],
      "gravity": [0.0, 300.0],
      "initial_velocity_max": 200.0,
      "initial_velocity_min": 160.0,
      "scale_amount_curve": [[0.0, 1.0], [1.0, 0.3]],
      "spread": 12.0,
      "texture": "dot.png"
    },
    "Transform2D": {"position": [80.0, 160.0]}
  }
}
```

- An emitter has `amount` slots and emits from each once a cycle of `lifetime` seconds, slot
  `i` at `i / amount` of the way through, moved later by up to one slot's share times
  `randomness` and pulled toward the cycle's start by `explosiveness`. A particle emitted
  between ticks starts moved on by the time since, so emission is smooth at any tick rate.
- A new particle starts where `emission_shape` says and heads along `direction`, turned up to
  `spread` degrees either way, at a speed between `initial_velocity_min` and `_max`. Unless
  `local_space` is set, both go through the entity's `Transform2D` (scaled, turned, moved) and
  the particle stays in the world when the entity moves.
- Each tick a particle speeds up by `gravity`, its linear, radial and tangential acceleration,
  orbits the entity, slows by `damping`, then moves by its velocity. Radial and tangential
  acceleration and orbits go round the entity's position.
- Each other parameter takes a random value between its `_min` and `_max` when the particle is
  emitted, times its `_curve` at the particle's age as a fraction of its life. Its color is
  `color` × `color_ramp` at that age × its pick of `color_initial_ramp` × its point's
  `emission_colors`, with its hue turned by `hue_variation`.
- With `hframes` or `vframes` over 1, a particle draws the texture frame `anim_offset` +
  `anim_speed` × age-fraction of the way through the frames.
- Random values come from the entity's ID and `seed`, so a scene makes the same particles every
  run and on every platform. [`particles.eval`](commands.md#particleseval) returns them as
  numbers, as they are or after a time, for checks without a screenshot.
- A `one_shot` emits one cycle, then sets `emitting` to false; when its last particle dies it
  emits a `finished` event. Setting `emitting` to true starts a new cycle with new random
  values. Changing `amount` starts the emitter over.
- Particles are not saved: scenes, snapshots, [`undo`](commands.md#undo), dry runs and failed
  commands leave them as they are. An emitter whose entity is destroyed or loses its
  `Emitter2D` loses its particles.

### 3D particles

`Emitter3D` has the same emission, curves, colors and randomness as
`Emitter2D`'s, in meters and three dimensions. The `cpu_particles_3d` system (priority 1100)
runs every emitter each tick, sharing them out on the job system's threads, and
`scene3d::Renderer` draws the entity's mesh at each live particle, between ticks where it was and
where it is. [examples/particles-3d](../../examples/particles-3d/) has a fountain, a fire and
snow.

```json
"fire": {
  "components": {
    "Emitter3D": {
      "amount": 40,
      "angle_max": 360.0,
      "direction": [0.0, 1.0, 0.0],
      "draw_order": "view_depth",
      "emission_shape": "sphere",
      "emission_sphere_radius": 0.25,
      "gravity": [0.0, 1.0, 0.0],
      "initial_velocity_max": 0.9,
      "initial_velocity_min": 0.4,
      "lifetime": 0.9,
      "spread": 20.0
    },
    "QuadGeometry": {"size": [0.5, 0.5]},
    "Surface3D": {
      "billboard_mode": "particles",
      "blend_mode": "add",
      "shading_mode": "unshaded",
      "transparency": "alpha",
      "vertex_color_use_as_albedo": true
    },
    "Transform3D": {"position": [2.0, 0.3, 0.0]}
  }
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `emitting`, `amount`, `lifetime`, `one_shot`, `preprocess`, `speed_scale`, `explosiveness`, `randomness`, `lifetime_randomness`, `seed`, `local_space` | | | As `Emitter2D`'s |
| `draw_order` | `std::string` | `"index"` | `index`, `lifetime` (the oldest first) or `view_depth` (the farthest from the camera first, for blended meshes) |
| `mesh` | `std::string` | `""` | A model file (`.gltf`, `.glb`, `.obj`, `.fbx`, `.blend` or `.model.json`) each particle draws; `""` draws the entity's primitive mesh component (`QuadGeometry`, `BoxGeometry` and the rest). The entity's `Surface3D` overrides the mesh's materials |
| `cast_shadow`, `layers` | | `"on"`, `1` | As `Model3D`'s |
| `emission_shape` | `std::string` | `"point"` | `point`, `sphere` (in a ball), `sphere_surface` (on it), `box`, `points`, `directed_points` or `ring` |
| `emission_sphere_radius` | `float` | `1` | The ball's radius, in meters |
| `emission_box_extents` | `Vec3` | `[1, 1, 1]` | Half the box's size, in meters |
| `emission_ring_axis` | `Vec3` | `[0, 0, 1]` | The ring's axis |
| `emission_ring_radius`, `emission_ring_inner_radius`, `emission_ring_height` | `float` | `1`, `0`, `1` | The ring's outer and inner radius and its height along the axis, in meters |
| `emission_ring_cone_angle` | `float` | `90` | Degrees between the ring's side and its base; under 90 narrows it toward the top |
| `emission_points`, `emission_normals` | `std::vector<Vec3>` | `[]` | As `Emitter2D`'s, in 3D: a `directed_points` particle's velocity turns from `direction` to its point's normal |
| `emission_colors` | `std::vector<Vec4>` | `[]` | Colors multiplying each point's particles |
| `direction` | `Vec3` | `[1, 0, 0]` | Which way particles go |
| `spread` | `float` | `45` | Degrees from `direction`, in a cone, 0 to 180 |
| `flatness` | `float` | `0` | Squashes the cone toward the xz plane of `direction`, 0 to 1 |
| `gravity` | `Vec3` | `[0, -9.8, 0]` | In meters per second squared |
| `wind_influence` | `float` | `0` | How much the [wind](#wind) pushes particles: its velocity times this, in meters per second squared, is added to `gravity` |
| `initial_velocity_min`, `_max`, `linear_accel_min`, `_max`, `radial_accel_min`, `_max`, `tangential_accel_min`, `_max`, `damping_min`, `_max` | `float` | `0` | As `Emitter2D`'s, in meters |
| `angular_velocity_min`, `_max`, `angle_min`, `_max` | `float` | `0` | Degrees per second and degrees: the turn a `"particles"` billboard draws it at |
| `orbit_velocity_min`, `_max` | `float` | `0` | Turns per second round the entity, only with `particle_flag_disable_z` |
| `scale_amount_min`, `_max`, `hue_variation_min`, `_max`, `anim_speed_min`, `_max`, `anim_offset_min`, `_max`, `*_curve`, `color`, `color_ramp`, `color_initial_ramp` | | | As `Emitter2D`'s; the color multiplies the mesh's vertex colors, which show with `vertex_color_use_as_albedo` |
| `split_scale`, `scale_curve_x`, `scale_curve_y`, `scale_curve_z` | | `false`, `[]` | With `split_scale`, three curves scale each axis instead of `scale_amount_curve` |
| `particle_flag_align_y` | `bool` | `false` | Turn each particle so its y axis points along its velocity |
| `particle_flag_rotate_y` | `bool` | `false` | Turn each particle about its y axis by its angle |
| `particle_flag_disable_z` | `bool` | `false` | Keep particles in the xy plane, where orbits work |

- Emission, timing, curves, colors, `one_shot`, `finished` events and randomness work as in
  [Particles](#particles): the same scene makes the same particles on every platform and with
  any number of threads.
- A particle's transform is a basis turned by the flags and scaled by its scale, never less than
  0.00001, then placed through the entity's `Transform3D` unless `local_space` is set.
- The mesh's material decides how it faces the camera: a `Surface3D` with
  `billboard` `"enabled"` faces it, `"fixed_y"` turns only about y toward it, and
  `"particles"` faces it turned by each particle's angle and plays `particles_anim_h_frames` by
  `particles_anim_v_frames` frames of its albedo texture over each particle's life
  (`anim_speed`, `anim_offset`). Billboards apply to `Model3D`s too.
- An emitter with no mesh to draw is a problem in `frame.summary` and `scene validate`.
- Particles are not saved, as `Emitter2D`'s. [`particles.eval`](commands.md#particleseval)
  returns them, with 3D positions, velocities and scales.

### GPU particles

`GpuEmitter2D`: the device moves and draws its particles, as a process material
says. Each tick, after the CPU particles, the `gpu_particles_2d` system (priority 1110) works out
each emitter's steps, and keeps them; the renderer runs the steps it hasn't run on its device,
then draws the particles there. On Metal, Direct3D 12 and Vulkan a compute shader
(`particles_process.hlsl`) runs them and the particles stay on the GPU, so the CPU's work is the
same for ten particles or a hundred thousand. WebGL 2 has no compute shaders, so the OpenGL ES
device (web exports) runs them on the CPU, as the software device does.
[examples/gpu-particles](../../examples/gpu-particles/) has a fire, a burst of sparks and snow.

```json
"fire": {
  "components": {
    "GpuEmitter2D": {
      "amount": 48,
      "particle_rules": "fire.particles.json",
      "texture": "dot.png"
    },
    "Transform2D": {"position": [80.0, 150.0]}
  }
}
```

- A step moves the particles on by `1 / fixed_fps` seconds (times `speed_scale`); with
  `fixed_fps` 0 there is one a tick. With `interpolate`, particles draw where they are between
  steps. `preprocess` runs steps of `1 / fixed_fps` seconds (`1 / 30` with `fixed_fps` 0) when
  the emitter starts.
- The emission cycle: slot `i` of `amount` emits `i / amount` of the way through each
  `lifetime`, pulled toward the start by `explosiveness` and moved by up to `randomness`; only
  the share `amount_ratio` emits. A particle starts and moves as its process material says,
  through the entity's `Transform2D` unless `local_space`, with the emitter's velocity for
  `inherit_velocity_ratio`.
- The steps are the same on every machine, and every device (Metal, Direct3D 12, Vulkan, OpenGL
  ES, the software device) runs them to the same particles, as `render::process_particles` does
  on the CPU. A renderer that starts late, or misses frames, catches up from the steps kept:
  those since the last restart that can still have made a live particle.
- Random values come from `seed` with `use_fixed_seed`; otherwise from the entity's ID and
  `seed`, varied by each `one_shot` restart.
  [`particles.eval`](commands.md#particleseval) runs the steps kept on the CPU to return the
  particles as numbers, or runs the settings from the start for a `time`.
- A `one_shot` stops emitting after one `lifetime` and sets `emitting` to false; it emits a
  `finished` event `lifetime` × (2 - `explosiveness`) after it started, when its particles have had
  time to die. Setting `emitting` to true starts a new cycle at once. Turning `one_shot` off while
  it emits restarts it. Changing `amount`, or turning trails on or off or changing `trail_sections`,
  starts it over.
- Particles are not saved: scenes, snapshots, [`undo`](commands.md#undo), dry runs and failed
  commands leave them as they are.
- Attractors are on the [roadmap](../roadmap.md).

### Process materials

A `.particles.json` file is a process material in 2D, with a default `gravity` of `[0, 98]` on a
`GpuEmitter2D`. `slash-cli schema particles` prints its JSON Schema, and
`slash-cli scene validate` and `scene format` take these files. A `GpuEmitter3D` reads the same
files with 3D fields (see [GPU particles in 3D](#gpu-particles-in-3d)).

```json
{
  "format": 1,
  "emission_shape": "sphere",
  "emission_sphere_radius": 6,
  "direction": [0, -1],
  "spread": 15,
  "gravity": [0, -40],
  "initial_velocity_min": 30,
  "initial_velocity_max": 60,
  "scale_curve": [[0, 1], [1, 0.2]],
  "color_ramp": [{"offset": 0, "color": [1, 0.9, 0.4, 1]}, {"offset": 1, "color": [0.4, 0.1, 0.05, 0]}]
}
```

| Field | Default | What |
| --- | --- | --- |
| `format` | | Must be 1 |
| `emission_shape` | `"point"` | Where particles start: `point`, `sphere` (in a circle), `sphere_surface` (on its edge), `box`, `points`, `directed_points` or `ring` |
| `emission_shape_offset`, `emission_shape_scale` | `[0, 0]`, `[1, 1]` | Move and scale the shape, in pixels |
| `emission_sphere_radius` | `1` | The circle's radius |
| `emission_box_extents` | `[1, 1]` | Half the box's width and height |
| `emission_ring_radius`, `emission_ring_inner_radius` | `1`, `0` | The ring's radii |
| `emission_points`, `emission_normals`, `emission_colors` | `[]` | For `points` and `directed_points`: points in pixels, each one's direction (`directed_points`) and color multiplying its particles; normals and colors are none or one per point |
| `direction`, `spread` | `[1, 0]`, `45` | Which way particles go, and degrees either side, 0 to 180 |
| `gravity` | `[0, 98]` | Pixels per second squared |
| `inherit_velocity_ratio` | `0` | How much of the emitter's velocity particles start with |
| `velocity_pivot` | `[0, 0]` | What `radial_velocity` pushes away from |
| `initial_velocity_min`, `_max` | `0` | Starting speed in pixels per second |
| `angular_velocity_min`, `_max` | `0` | Degrees per second it turns |
| `orbit_velocity_min`, `_max` | `0` | Turns per second round the emitter |
| `radial_velocity_min`, `_max` | `0` | Pixels per second away from `velocity_pivot` |
| `linear_accel_min`, `_max` | `0` | Pixels per second squared along its velocity |
| `radial_accel_min`, `_max` | `0` | Pixels per second squared away from the emitter |
| `tangential_accel_min`, `_max` | `0` | Pixels per second squared round the emitter |
| `damping_min`, `_max` | `0` | Pixels per second squared it slows by, from 0 |
| `angle_min`, `_max` | `0` | Rotation in degrees |
| `scale_min`, `_max` | `1` | Size, times the texture's |
| `hue_variation_min`, `_max` | `0` | Turns its hue by this fraction of the color wheel, -1 to 1 |
| `anim_speed_min`, `_max` | `0` | Times its frames play over its life, from 0 |
| `anim_offset_min`, `_max` | `0` | The frame it starts on, as a fraction of the frames, 0 to 1 |
| `turbulence_influence_min`, `_max` | `0.1` | How far turbulence turns its velocity, 0 to 1 |
| `turbulence_initial_displacement_min`, `_max` | `0` | Pixels turbulence moves it where it starts, times the noise direction's length (a tenth of `turbulence_noise_strength`) |
| `*_curve` | `[]` | Each parameter but `initial_velocity` and `turbulence_initial_displacement` has one (`turbulence_influence_over_life` for turbulence): points `[offset, value]` that multiply it over each particle's life (`anim_offset_curve` adds), offsets from 0 to 1 in order, joined by straight lines |
| `velocity_limit_curve` | `[]` | The fastest a particle moves over its life, in pixels per second |
| `alpha_curve` | `[]` | Multiplies alpha over its life |
| `emission_curve` | `[]` | Brightens it over its life: its color times 1 plus this |
| `color` | `[1, 1, 1, 1]` | Multiplies the texture |
| `color_ramp` | `[]` | Colors over each particle's life, multiplying `color`: stops `{"offset", "color"}` in order |
| `color_initial_ramp` | `[]` | Each particle multiplies its color by one picked at random from this gradient |
| `lifetime_randomness` | `0` | Shortens each particle's life by up to this fraction, 0 to 1 |
| `particle_flag_align_y` | `false` | Turn each particle so its y axis points along its velocity |
| `particle_flag_damping_as_friction` | `false` | Damping grows with speed, as friction |
| `turbulence_enabled` | `false` | Turn particles along moving curl noise |
| `turbulence_noise_strength` | `1` | How sharply the noise turns, 0 to 20 |
| `turbulence_noise_scale` | `9` | The noise's size: swirls about 1 / (4 - scale^0.25 × 2.249) pixels across, so 9 makes them 10 pixels and 9.8 about 50; 10 has none |
| `turbulence_noise_speed` | `[0, 0, 0]` | How the noise moves per second, as `[x, y, z]` |
| `turbulence_noise_speed_random` | `0.2` | How fast the noise changes as it moves, 0 to 4 |
| `collision_mode` | `"disabled"` | What a particle does on touching a shape: `rigid` bounces off it, `hide_on_contact` dies |
| `collision_friction` | `0` | For `rigid`, the fraction of its speed along the surface it loses, 0 to 1 |
| `collision_bounce` | `0` | For `rigid`, the fraction of its speed into the surface sent back, 0 to 1 |
| `collision_use_scale` | `false` | Multiply the emitter's collision size by the particle's scale |
| `sub_emitter_mode` | `"disabled"` | When each particle starts particles in the emitter's [`sub_emitter`](#sub-emitters): `constant`, `at_end` (dying of age), `at_collision` or `at_start` |
| `sub_emitter_frequency` | `4` | For `constant`, times a second of its life, more than 0 |
| `sub_emitter_amount_at_end`, `_at_collision`, `_at_start` | `1` | Particles it starts each time, for that mode |
| `sub_emitter_keep_velocity` | `false` | The particles it starts move on with its velocity too |
| `params`, `nodes`, `start`, `process` | | [Particle graphs](#particle-graphs) that change what the material works out |

Turbulence: each step a particle's velocity, built up and controlled, turns towards the curl of 4D
gradient noise at its position by its `turbulence_influence`, keeping its speed (the part turned out
of the screen still counts toward it). The noise moves with the time since the emitter started over,
back to 0 every hour; its lattice gradients come from an integer hash of each point, so every device
and the CPU make the same noise.

### GPU particle collision

A process material with a `collision_mode` collides with the outlines of `Occluder2D`s whose
`sdf_collision` is on and with tile occluders on occlusion layers whose `sdf_collision` is on,
in every visible canvas. A closed outline of three or more points is solid; an open one is a
line, solid on neither side. A particle collides where it comes nearer to an outline than its
collision size (the emitter's `collision_size`, through its texture and, with
`collision_use_scale`, its scale), or is inside a solid one. Then a `rigid` one is pushed out to
that distance, loses its speed into the outline, slides with `collision_friction` and bounces
back by `collision_bounce` (only when it hits at least 2 / (1 + bounce) pixels a second), and
turbulence leaves it alone that step; a `hide_on_contact` one dies. A particle is measured where
it is at the start of each step, so one that has just reached a shape is in it until its next
step, and one that moves past the middle of a shape in a step comes out the far side: give fast
particles shapes thicker than twice a step's travel.

The shapes are measured exactly, so every device
and the CPU agree. They count everywhere, and
each step takes the nearest the emitter that fit in 1024 points between them. Particles in the
emitter's coordinates (`local_space`) reach them through its transform, and an emitter in a
`ScreenLayer` through that layer's.

### Sub-emitters

A `GpuEmitter2D`'s `sub_emitter` names another that its particles start particles in: its
process material's `sub_emitter_mode` says when (`constant`, `at_end`, `at_collision` or
`at_start`) and its `sub_emitter_amount_*` how many. Each starts where the particle is, turned
and scaled as it is, moving as its own process material says, and with
`sub_emitter_keep_velocity` adds the particle's velocity. An `at_end` particle starts them in
the step it dies of age (in its last two or three), and an
`at_collision` one in each step it touches a shape.

```json
"rockets": {
  "components": {
    "GpuEmitter2D": {"amount": 4, "particle_rules": "rockets.particles.json",
                       "sub_emitter": "burst", "texture": "dot.png"},
    "Transform2D": {"position": [30.0, 175.0]}
  }
},
"burst": {
  "components": {
    "GpuEmitter2D": {"amount": 64, "lifetime": 0.8,
                       "particle_rules": "burst.particles.json", "texture": "dot.png"},
    "Transform2D": {}
  }
}
```

- A sub-emitter emits only the particles it is given: its `emitting`, `one_shot`, `fixed_fps`
  and `preprocess` go unused, and it emits no `finished`. It steps with the emitter before it,
  a step for each of that one's, as long as its `speed_scale` makes it, and sees the particles
  started in that step.
- A sub-emitter takes particles into its slots in turn, carrying on from where the last step
  left off. When they are all alive, new ones take the place of the oldest.
- A sub-emitter can name its own, up to 8 emitters in a chain, which step together. Where two
  name the same one, the one whose ID sorts first has it; a `sub_emitter` naming its own entity
  or one with no `GpuEmitter2D`, or that would loop back or make a chain longer than 8, is
  left out, and the emitter runs on its own. `slash-cli scene validate` and exports report each
  one left out, with why.

### GPU particle trails

With `trail_enabled`, each particle draws: a strip as wide as a frame of its texture, from the
particle back along the path it took over the last `trail_lifetime` seconds, with the frame
running down its length. The particle keeps `trail_sections` copies of itself; when it starts,
each copy starts with it and waits, then follows its path that much later (copy `j` of
`trail_sections` `j` / `trail_sections` of the way back), and the ribbon bends through them in
`trail_section_subdivisions` segments between each two, blending their places and colors. A
trail that waits is drawn back to where its particle started, so it grows out behind it.

```json
"comets": {
  "components": {
    "GpuEmitter2D": {"amount": 4, "lifetime": 1.6,
                       "particle_rules": "comets.particles.json",
                       "texture": "streak.png", "trail_enabled": true, "trail_lifetime": 0.4,
                       "trail_section_subdivisions": 2, "trail_sections": 12},
    "Transform2D": {"position": [20.0, 24.0]}
  }
}
```

- Trails step 60 times a second when `fixed_fps` is 0, since a copy runs a whole number of steps
  behind its particle. Each draws back along its velocity by the part of a step its place
  rounded off.
- When a particle dies its copies run on until they reach the end of the same life, so the
  ribbon shortens from the front and goes; a particle that starts again takes its copies with it.
  An emitter that stops emitting steps until its trails have run out too.
- A copy takes exactly its particle's path: each runs the step it is behind, with that step's
  time, transform and shapes, so it collides where its particle did. A copy starts nothing in
  a [sub-emitter](#sub-emitters).
- the compatibility renderer draws no trails; every SlashEngine device does, the same.
  [`particles.eval`](commands.md#particleseval) reports `trails` and `trail_bounds`, and with
  `list` each particle's `trail`.

### Particle graphs

A process material can carry particle graphs: node graphs, written as [materials](#materials)'
are, that change what the material works out for each particle. `start` runs after the material
places a particle, as a particle shader's `start()`, and `process` each step after the material
has worked the step out, as its `process()`. Each names the parts of the particle it changes and
leaves the rest to the material.

```json
{
  "format": 1,
  "gravity": [0, 0],
  "initial_velocity_min": 30,
  "initial_velocity_max": 30,
  "params": {"swirl": {"type": "float", "value": 120, "doc": "Pixels per second squared round the emitter."}},
  "nodes": {
    "out": {"op": "sub", "args": ["position", "emitter_position"]},
    "round": {"op": "normalize", "args": [{"op": "vec2", "args": [{"op": "negate", "args": ["out.y"]}, "out.x"]}]}
  },
  "start": {"active": {"op": "step", "args": [0.25, "random.x"]}},
  "process": {
    "velocity": {"op": "add", "args": ["velocity", {"op": "mul", "args": ["round", {"op": "mul", "args": ["swirl", "delta"]}]}]},
    "color": {"op": "vec4", "args": [{"op": "hsv_to_rgb", "args": [{"op": "vec3", "args": ["life", 0.7, 1]}]}, {"op": "one_minus", "args": ["life"]}]}
  }
}
```

| Output | Type | In | What it changes |
| --- | --- | --- | --- |
| `position` | vec2 | both | Where the particle is, in pixels. In `process`, where it ends the step instead of moving by its velocity |
| `velocity` | vec2 | both | Its velocity in pixels per second. A change in `process` carries on into the next step, as the forces' velocity does |
| `color` | vec4 | `process` | Its color, multiplying the texture |
| `angle` | float | `process` | Its rotation in radians; with `particle_flag_align_y` it turns the particle instead of its velocity |
| `scale` | float | `process` | Its size, times the texture's |
| `frame` | float | `process` | Where it is in the sprite sheet, from 0 to 1 |
| `active` | float | both | Below 0.5 the particle dies; in `start` it never shows |

| Input | Type | In | Shader name | Value |
| --- | --- | --- | --- | --- |
| `position` | vec2 | both | `TRANSFORM[3].xy` | Where the particle is: in `start` where the material placed it, in `process` where it was at the start of the step |
| `velocity` | vec2 | both | `VELOCITY` | Its velocity, as the material worked it out |
| `color` | vec4 | both | `COLOR` | Its color, as the material worked it out |
| `angle`, `scale` | float | `process` | | Its rotation in radians and its size, as the material worked them out |
| `frame` | float | `process` | `CUSTOM.z` | Where it is in the sprite sheet, from 0 to 1 |
| `age` | float | `process` | `CUSTOM.y * LIFETIME` | Seconds since it started |
| `life` | float | `process` | | How far through its life it is, from 0 to 1, as the material's curves take it |
| `lifetime` | float | both | | Seconds it lives, shortened by `lifetime_randomness` |
| `delta` | float | `process` | `DELTA` | Seconds the step lasts |
| `time` | float | both | `TIME` | Seconds since the emitter started over, back to 0 every hour |
| `index` | float | both | `INDEX` | Its slot, from 0 to `amount` - 1 |
| `number` | float | both | `NUMBER` | The emitter's emission cycle times `amount`, plus `index`: different for each particle a slot starts |
| `amount_ratio` | float | both | `AMOUNT_RATIO` | The emitter's `amount_ratio` |
| `random` | vec4 | both | | Four random numbers from 0 to 1, the same for the whole of its life |
| `emitter_position`, `emitter_velocity` | vec2 | both | `EMISSION_TRANSFORM[3].xy` | Where the emitter is, in the coordinates the particles move in (`[0, 0]` with `local_space`), and its velocity |
| `collided` | float | `process` | `COLLIDED` | 1 in a step it touches a shape (with a `collision_mode`), else 0 |
| `collision_normal`, `collision_depth` | vec2, float | `process` | `COLLISION_NORMAL`, `COLLISION_DEPTH` | The way out of the shape and how far in it is |

- The ops, args and names are a material's, with no textures: `params` are numbers (`float`,
  `vec2`, `vec3`, `vec4` or `color`) the graphs read, set in the file as a particle shader's
  uniforms are set on its material. `nodes` are shared by both stages.
- Each stage runs as one program of at most 64 instructions and 32 constants, with 21 values
  alive at once, and the file has at most 64 nodes. A mistake fails when the file loads, with
  its JSON Pointer and the closest name, as a material's do; `start` reading what only
  `process` knows is one.
- The GPU runs graphs in the particle compute shader, and the CPU (the software and OpenGL ES
  devices, and [`particles.eval`](commands.md#particleseval)) runs them the same way, with
  functions such as `sin` and `exp` that give the same bits on every platform and can differ
  from a GPU's in the last ones.
- A trail's copies run `process` as their particle does, so they keep to its path, and a
  [sub-emitter](#sub-emitters) takes the place and velocity a graph leaves.
- Graphs can't yet keep values of their own, start particles in a sub-emitter or restart
  particles.

### GPU particles in 3D

`GpuEmitter3D` has [`GpuEmitter2D`](#gpu-particles)'s emission and steps in
meters and three dimensions, with a [process material](#process-materials) read with 3D
fields. The `gpu_particles_3d` system (priority 1110) works out each emitter's steps each tick
and keeps them, as the 2D system does; `scene3d::Renderer` runs the steps its device hasn't, then
draws each draw pass's mesh at every live particle, in the visibility box. Metal, Vulkan and
WebGPU run the steps, the view depth sort and the meshes in compute shaders, and Direct3D 12 the
steps, placing the meshes on the CPU for now; the software and OpenGL devices, `particles.eval` and headless runs run the same steps on the CPU
(`render::process_particles_3d`), so tests and replays see the same particles everywhere.
[Attractors](#particle-attractors) pull them; collision is on the [roadmap](../roadmap.md).
[examples/gpu-particles-3d](../../examples/gpu-particles-3d/) has sparks, leaves and streaks.

```json
"sparks": {
  "components": {
    "GpuEmitter3D": {
      "amount": 60,
      "draw_order": "view_depth",
      "lifetime": 1.2,
      "particle_rules": "sparks.particles.json"
    },
    "QuadGeometry": {"size": [0.12, 0.12]},
    "Surface3D": {
      "billboard_mode": "particles",
      "blend_mode": "add",
      "shading_mode": "unshaded",
      "transparency": "alpha",
      "vertex_color_use_as_albedo": true
    },
    "Transform3D": {"position": [-2.0, 0.2, 0.0]}
  }
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `emitting`, `amount`, `amount_ratio`, `lifetime`, `interp_to_end`, `one_shot`, `preprocess`, `speed_scale`, `explosiveness`, `randomness`, `seed`, `use_fixed_seed`, `fixed_fps`, `interpolate`, `smooth_emission`, `local_space` | | | As `GpuEmitter2D`'s |
| `particle_rules` | `std::string` | `""` | Project path of a [`.particles.json`](#process-materials) file; `""` emits still particles at the emitter |
| `mesh_count` | `int` | `1` | How many of the draw passes draw, 1 to 4 |
| `mesh_1` to `mesh_4` | `std::string` | `""` | A model file (`.gltf`, `.glb`, `.obj`, `.fbx`, `.blend` or `.model.json`) each particle draws; a `mesh_1` of `""` draws the entity's primitive mesh component. The entity's `Surface3D` overrides the meshes' materials |
| `draw_order` | `std::string` | `"index"` | `index`, `lifetime` (the oldest first), `reverse_lifetime` (the newest first) or `view_depth` (the farthest from the camera first) |
| `transform_align` | `std::string` | `"disabled"` | `z_billboard` turns each particle's z toward the camera, `y_to_velocity` its y along its velocity, `z_billboard_y_to_velocity` both |
| `visibility_aabb_position`, `visibility_aabb_size` | `Vec3` | `[-4, -4, -4]`, `[8, 8, 8]` | A box in the emitter's space: the emitter isn't drawn when it is out of view |
| `cast_shadow`, `layers` | | `"on"`, `1` | As `Model3D`'s |
| `collision_size` | `float` | `0.01` | How near, in meters, a particle comes to a [collider](#particle-collision-3d) before it touches |
| `wind_influence` | `float` | `0` | How much the [wind](#wind) pushes particles, as `Emitter3D`'s, with attractor interaction on |

A process material's 3D fields, beside the [2D ones](#process-materials):

| Field | Default | What |
| --- | --- | --- |
| `direction`, `gravity`, `emission_shape_offset`, `emission_shape_scale`, `emission_box_extents`, `velocity_pivot`, `emission_points`, `emission_normals` | `[1, 0, 0]`, `[0, -9.8, 0]`, ... | Three numbers in meters; two keep the 3D default's z, so a 2D file reads in 3D |
| `emission_ring_axis` | `[0, 0, 1]` | The ring's axis |
| `emission_ring_height`, `emission_ring_cone_angle` | `1`, `90` | The ring's height along its axis, and degrees between its side and its base |
| `flatness` | `0` | Squashes the spread's cone toward the plane of `direction` and x, 0 to 1 |
| `directional_velocity_min`, `_max`, `directional_velocity_curve` | `1`, `1`, `[]` | Meters per second along each axis over its life, from the curve, times a value between min and max |
| `directional_velocity_global` | `false` | Directional velocity in the world's axes rather than the emitter's |
| `scale_over_velocity_min`, `_max`, `scale_over_velocity_curve` | `0`, `0`, `[]` | Scales each axis by the particle's speed, the curve's offset going from min to max meters per second |
| `particle_flag_rotate_y` | `false` | Turn each particle about its y axis by its angle |
| `particle_flag_disable_z` | `false` | Keep particles in the xy plane |
| `attractor_interaction_enabled` | `true` | [Attractors](#particle-attractors) push the particles |
| `collision_mode`, `collision_friction`, `collision_bounce`, `collision_use_scale` | `"disabled"`, `0`, `0`, `false` | As in 2D, against [colliders](#particle-collision-3d) |

- `scale_curve`, `orbit_velocity_curve`, `directional_velocity_curve` and
  `scale_over_velocity_curve` take one curve or one per axis, `{"x": [...], "y": [...], "z":
  [...]}`; one curve is used for every axis. A `GpuEmitter2D` reads only `x`. Particles
  orbit in 3D only with `orbit_velocity_curve`, about the axes it gives through
  `velocity_pivot`.
- A particle's transform is placed through the entity's `Transform3D` unless `local_space`, and
  its mesh's material decides how it faces the camera, as [`Emitter3D`](#3d-particles)'s
  (`billboard` and particle frames).
- Steps, the emission cycle, `one_shot` and its `finished` event, randomness and catching up
  work as `GpuEmitter2D`'s. An emitter with nothing to draw is a problem in `frame.summary` and
  `scene validate`.
- Particles are not saved: scenes, snapshots, [`undo`](commands.md#undo), dry runs and failed
  commands leave them as they are. [`particles.eval`](commands.md#particleseval) runs the steps
  kept on the CPU and returns them as a `Emitter3D`'s.

#### Particle attractors

`ParticleAttractorSphere3D`, `ParticleAttractorBox3D` and `ParticleFlowField3D` are attractors: each
pulls the particles of `GpuEmitter3D`s inside its shape. Each tick the `gpu_particles_3d` system
pairs every emitter with the attractors that are visible in the tree, whose bounds (the sphere's or
box's, placed by the entity's transform) touch the emitter's visibility box and whose `layer_filter`
shares a bit with its `layers`: at most 32 an emitter, 7 of them vector fields, in the order
entities are stored. The attractors go into that tick's steps in the particles' space (the emitter's
with `local_space`), their bases made orthonormal and their sizes scaled by their transforms (a
sphere's radius by its scale's average), so every device moves the particles the same way.
[examples/particle-attractors-3d](../../examples/particle-attractors-3d/) gathers dust in a well,
blows it with a gust and turns it in a swirl.

```json
"well": {
  "components": {
    "ParticleAttractorSphere3D": {"attenuation": 0.5, "radius": 1.5, "strength": 4.0},
    "Transform3D": {"position": [0.0, 1.0, 0.0]}
  }
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `strength` | `float` | `1` | How hard it pulls toward its center; negative pushes |
| `attenuation` | `float` | `1` | How the pull falls off toward its edge: the share of the way in, raised to this power |
| `directionality` | `float` | `0` | 0 pulls toward the center; 1 pushes along its -z instead, as a wind; between, a blend |
| `layer_filter` | `uint32` | every layer | Acts on emitters whose `layers` share a bit |
| `radius` | `float` | `1` | The sphere's radius (sphere only) |
| `size` | `Vec3` | `[2, 2, 2]` | The box's size, centered on the entity (box and vector field) |
| `texture` | `std::string` | `""` | The vector field's directions: a `.png`, `.jpg` or `.bmp` file cut into slices; `""` reads as white (vector field only) |
| `slices_horizontal`, `slices_vertical` | `int` | `8`, `8` | How the texture is cut (vector field only) |

- A vector field's texture is cut into `slices_horizontal` by `slices_vertical` slices, each
  the image's size over the slices rounded down, left to right then top to bottom, and stacked
  front to back (-z to +z of the box). Each texel's color `c` pushes along `c * 2 - 1` in the
  box's space, by its length, sampled with linear filtering. A texture that can't be read or
  cut reads as white, with a warning, and `scene validate` reports it; a field holds at most
  262144 texels. Exports ship it as it is, never in compressed forms, so particles move the
  same on every GPU.
- A process material with `attractor_interaction_enabled` off ignores attractors.
- `particles.eval` with a `time` runs an emitter's settings apart from the world, so no
  attractor acts there.

#### Particle collision (3D)

`ParticleColliderSphere3D` and `ParticleColliderBox3D` are colliders: the
particles of `GpuEmitter3D`s whose process material has a `collision_mode` collide with them.
Each tick the `gpu_particles_3d` system pairs every emitter
with colliders as it pairs [attractors](#particle-attractors), at most 32 an emitter, and puts
them into that tick's steps the same way. A particle touches a collider when it comes within the
emitter's `collision_size` (times the average length of its axes with the process
material's `collision_use_scale`), or is inside it; touching several, it leaves them all at
once. `rigid` pushes it out and bounces it off by `collision_bounce` (sending back that share of
its speed into the surface, when that speed is enough to bounce) and `collision_friction`
(losing that share of its speed along it), and turbulence leaves it alone in that step;
`hide_on_contact` kills it. [examples/particle-collision-3d](../../examples/particle-collision-3d/)
bounces sparks off a floor and keeps rain off the ground under an umbrella.

```json
"floor": {
  "components": {
    "ParticleColliderBox3D": {"size": [12.0, 1.0, 8.0]},
    "Transform3D": {"position": [1.5, -0.5, 0.0]}
  }
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `layer_filter` | `uint32` | every layer | Collides with emitters whose `layers` share a bit |
| `radius` | `float` | `1` | The sphere's radius (sphere only) |
| `size` | `Vec3` | `[2, 2, 2]` | The box's size, centered on the entity (box only) |

#### SDF and height field collision (3D)

`ParticleColliderSdf3D` and `ParticleColliderHeight3D` are colliders
for shapes and ground, paired and collided as the [sphere and box](#particle-collision-3d) are.
[examples/particle-sdf-collision-3d](../../examples/particle-sdf-collision-3d/) settles snow on a
yard and sparks on a statue.

An SDF collider holds a signed distance field of the meshes in its box: `particles.bake_sdf`
bakes it, from the visible `Model3D`s on layers of its `bake_mask` under its parent (everything
for a root), with the CSG roots and `BlockMap3D`s there, whose triangles touch its box. The box
is `resolution` cells along its longest side and as many whole cells along the others as fit, at
least one; each cell holds its distance to the nearest triangle, less than 0 within `thickness`
cells behind one (a shell: cells deeper inside a mesh hold positive distances again). The bake
writes a `.sdf.png` file, 16-bit samples of half floats with the slices of cells stacked down,
and sets `texture`, `slices_horizontal` 1 and `slices_vertical` the cells' depth. A particle
touches the field where its distance (times the average length of the collider's axes) is under
its size; it leaves along the field's gradient. Without a texture the field is 1 everywhere, and
holds nothing. `scene validate` reports a texture that isn't a `.sdf.png` file or can't be read
or cut into its slices, and exports ship the file as it is, never in compressed forms.

```json
"statue_sdf": {
  "components": {
    "ParticleColliderSdf3D": {"bake_mask": 2, "resolution": "16", "size": [2.0, 2.0, 2.0],
                                   "texture": "main.statue_sdf.sdf.png", "slices_vertical": 16,
                                   "thickness": 2.0},
    "Transform3D": {"position": [2.0, 1.0, 0.0]}
  }
}
```

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `layer_filter` | `uint32` | every layer | Collides with emitters whose `layers` share a bit |
| `size` | `Vec3` | `[2, 2, 2]` | The box's size, centered on the entity |
| `resolution` | `string` | `"64"` | Cells along the longest side: `"16"`, `"32"`, `"64"`, `"128"`, `"256"` or `"512"` |
| `thickness` | `float` | `1` | How far behind a face, in cells, distances are less than 0 |
| `bake_mask` | `uint32` | every layer | The render layers whose meshes the bake reads |
| `texture` | path | none | The `.sdf.png` file of distances |
| `slices_horizontal`, `slices_vertical` | `int` | `1`, `1` | How the texture's slices are laid out, as a vector field's |

A height field collider draws the ground under its box from above: each of
its texels holds the highest point at its center of the opaque triangles of what draws on a
layer of `heightfield_mask` (`Model3D`s, CSG roots, `BlockMap3D`s on layer 1 and `Terrain3D`s),
clipped to the box. It draws again when it moves or its settings change, or every tick with
`update_mode` `"always"`. A particle touches it where its bottom (its center less its size) is
under the ground, and leaves upward; an emitter collides with only the first height field paired
with it. With `follow_camera_enabled` it steps after the current `Camera3D` along its x and z
axes, by their length (a meter unscaled) at a time, writing its `Transform3D`.

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `layer_filter` | `uint32` | every layer | Collides with emitters whose `layers` share a bit |
| `size` | `Vec3` | `[2, 2, 2]` | The box's size, centered on the entity |
| `resolution` | `string` | `"1024"` | Texels along the longer of x and z, the other in proportion: `"256"`, `"512"` or `"1024"` |
| `update_mode` | `string` | `"when_moved"` | `"when_moved"` or `"always"` |
| `follow_camera_enabled` | `bool` | `false` | Steps after the current camera |
| `heightfield_mask` | `uint32` | every layer | The render layers it draws |

## UI and text

A `Widget` places a rect in its parent's rect, or a
[container](#containers) places it; `Label`, `ColorFill`, `Panel`, `Picture`,
`NineSlice`, `ProgressBar` and the [buttons](#buttons) draw in it. An entity with one of those, or a container, and
no `Widget` is placed with `Widget`'s defaults. `CanvasRenderer` draws controls above the
world, unlit. [examples/ui-and-text](../../examples/ui-and-text/) is a pause screen, and
[examples/ui-containers](../../examples/ui-containers/) a themed inventory screen, and
[examples/ui-buttons](../../examples/ui-buttons/) a title menu worked by mouse, keys and touch.

```json
"panel": {
  "components": {
    "ColorFill": {"color": [0.12, 0.13, 0.2, 0.95]},
    "Widget": {
      "anchor_bottom": 0.5,
      "anchor_left": 0.5,
      "anchor_right": 0.5,
      "anchor_top": 0.5,
      "children": ["title", "body"],
      "offset_bottom": 90.0,
      "offset_left": -150.0,
      "offset_right": 150.0,
      "offset_top": -90.0
    }
  }
},
"title": {
  "components": {
    "Widget": {
      "anchor_right": 1.0,
      "offset_top": 10.0,
      "theme_override_constants": {"outline_size": 8},
      "theme_override_font_sizes": {"font_size": 36}
    },
    "Label": {"horizontal_alignment": "center", "text": "Paused"}
  }
}
```

- A control's left edge is at `offset_left` + `anchor_left` × its parent's width, and so on for
  each edge; controls no `children` list names are placed in the viewport, the project's
  `window` size. Anchors 0.5 and offsets ±150 keep the panel centered at 300 pixels wide on any
  window.
- A control is at least its minimum size: the bigger of `min_size` and its content's,
  such as a label's text. When its edges make it smaller, `grow_horizontal` and
  `grow_vertical` say which edge moves: `end` moves the right or bottom one, `begin` the left
  or top one, `both` each by half.
- `rotation` and `scale` turn and scale a control and its children around `pivot` as it
  draws, without changing layout. `visible`, `modulate` and `z_index` apply to its children too.
- Controls draw by `z_index`, then parents before children and children in `children` order,
  then roots in the order their entities were made. An entity with several UI components draws
  its style boxes and textures (panel, color, texture, nine-patch, bar), then its text.
- A child listed by two parents, a control listed in its own subtree, and an entry naming no
  entity or an entity that isn't a control are reported, and the entry is left out.
  [`ui.layout`](commands.md#uilayout) lists them with every control's rect, and
  `slash-cli scene validate` fails them.

### Labels

A `Label` lays out its text:

- Its minimum size is its widest line by its lines' height. With `autowrap_mode` set, the
  text wraps to the rect's width and doesn't widen it. With `clip_text` or a
  `overflow`, the text doesn't set the height either when it wraps (or the width
  when it doesn't), so the rect decides and the text is cut to it; a wrapping label that trims
  with `max_lines_visible` is as tall as those lines.
- Lines are `font`'s line height apart plus `line_spacing`, and paragraphs (lines between
  `"\n"`s) `paragraph_spacing` more. The lines that fit the rect's height are shown, at most
  `max_lines_visible`, after skipping `lines_skipped`.
- Without wrapping, `overflow` cuts every line wider than the rect. With
  wrapping, it cuts the last line shown when lines are hidden, adding the ellipsis in the
  ellipsis modes.
- `visible_characters` counts characters (Unicode code points) from the start of the text.
- Each label draws its shadow's outline, its shadow, its outline, then its text.
- Text is shaped with HarfBuzz, one run per script and direction, and ordered by the Unicode
  Bidirectional Algorithm (SheenBidi): each paragraph goes the way its `text_direction` says, by
  default its first letter's, and runs inside it the other way (an English word in Arabic,
  numbers in Hebrew) keep their own order. `ui.layout` says `rtl` for lines that go right to
  left. Such a line's trailing spaces hang off its left end, and it is trimmed at its left end,
  with the ellipsis there.
- Characters a label's font doesn't have come from its [fallback fonts](#fonts), then from fonts
  installed on the machine; `ui.layout` counts the ones drawn from installed fonts in
  `system_glyphs` and the ones no font has in `missing_glyphs`.

### Right-to-left layout

`layout_direction` `rtl` lays a control out as if its parent were mirrored; `inherited` (the
default) takes the parent's. `application_locale` goes right to left when the game's locale is
written so (Arabic, Dhivehi, Hebrew, Persian, Fula, Kurdish and Urdu), and `system_locale` when
the player's is. At the root, `inherited` follows project.json's
[`root_node_layout_direction`](project-format.md#localization), the game's locale by default, so
a menu turns round when the player switches to Arabic; `force_right_to_left_layout_direction`
makes everything but `ltr` right to left, to check a layout before a translation exists.

- Anchors and offsets count from the right edge, and `grow_horizontal` `end` grows to the left:
  `offset_left` 10 and `offset_right` 110 put a control 10 pixels from its parent's right edge.
- Containers place their children from the right: a row's first child at its right (`begin`
  and `end` alignment swap), a grid's first column, a flow's lines. `shrink_begin` across a
  column is at the right.
- `Label`'s `left` and `right` alignments swap, and a wrapped right-to-left paragraph's lines
  that `fill` doesn't stretch start at the right. A label's text direction is its own: Arabic in
  a left-to-right control goes right to left but is aligned left.
- `Button` swaps its icon's and its text's `left` and `right`, and draws a state's
  `<state>_mirrored` style box (`normal_mirrored`, `hover_mirrored` and so on) when a theme sets
  one. `ProgressBar`'s `begin_to_end` fills from the right.
- [examples/text-languages](../../examples/text-languages/) is a menu in Arabic laid out right
  to left.

### Translated text

A `Label`'s and a button's text, a `TextField`'s and a `TextArea`'s `placeholder_text`, a tooltip
and the items of option buttons, menu buttons and popup menus show in the game's locale through
the project's [translation files](project-format.md#localization), the text as written being the
message looked up. `auto_translate_mode` `disabled` shows a control's text and its children's as
written (version numbers, player names), and a child's `always` translates again; an item's own
mode overrides its owner's, and `tooltip_auto_translate_mode` the control's for its tooltip. A
message with no translation shows as written. A text field's own text never translates. Controls
whose `language` is `""` shape in the game's locale once the project has translations, so fonts'
`language_support` picks the right glyphs (Japanese forms of shared Chinese characters, say).
`ui.layout` returns the lines as shown. [examples/localization](../../examples/localization/) is
a title menu in four languages.

### Containers

A container component places the controls in its `children` and ignores their anchors and
offsets; its own rect is placed as any control's.

| Component | Places its children | Theme constants |
| --- | --- | --- |
| `StackBox` | In a row (`HBoxContainer`), or a column with `vertical` (`VBoxContainer`), each at its minimum size along it plus its share of what is left if it expands | `separation` (4) |
| `GridBox` | In `columns`, left to right, each column as wide as its widest child and each row as tall as its tallest | `h_separation`, `v_separation` (4) |
| `FlowBox` | In rows that wrap to its width, or columns that wrap to its height with `vertical` (`HFlowContainer`, `VFlowContainer`) | `h_separation`, `v_separation` (4) |
| `MarginBox` | Each in its whole rect less its margins | `margin_left`, `margin_top`, `margin_right`, `margin_bottom` (0) |
| `CenterBox` | Each at its minimum size in its center | |
| `PanelBox` | Each in its rect less its `panel` style box's margins, drawn under them | |
| `ScrollBox` | Each at its minimum size, or as wide or tall as the visible area on an axis it expands on, moved by the [scroll](#scrolling) | `scrollbar_margin_*`, `scrollbar_h_separation`, `scrollbar_v_separation` |

- A container is at least as big as its children need: a box the sum of their minimum sizes
  along it plus the separations, a grid its columns' and rows', a margin or panel container its
  biggest child's plus the margins. A container in a container grows to fit, up the tree.
- Where a child gets more room than its minimum size, its `sizing_horizontal` and
  `sizing_vertical` say what it does with it: `fill` takes all of it, `shrink_begin`,
  `shrink_center` and `shrink_end` keep its minimum size at the start, center or end, and the
  `expand` flags also take a share of the space left over along a box or flow line, or make a
  grid column or row expand. Expanding children share by `stretch_ratio`; leftover
  fractions of pixels go to the next child, and the last expanding child reaches the end.
- Hidden children take no room. A wrapping label in a container gets the height of its lines at
  the width the container gives it.
- An entity has one container; `ui.layout` and `scene validate` report a second one.
- A container's children keep their `rotation` and `scale`, drawn around their
  `pivot` without changing the layout.

### Panels, textures and progress bars

- `Panel` draws the theme's `panel` style box over its whole rect. `PanelBox` draws the
  same item and also places children in it.
- `Picture`'s minimum size is its texture's with `expand_mode` `keep_size`; `ignore_size` lets
  its rect decide, and the `fit_*` modes take one side from the other. `stretch_mode` places the
  texture: `keep_aspect_centered` scales it to fit inside the rect, centered, rounded to whole
  pixels.
- `NineSlice`'s corners keep their size, its top and bottom stretch (or tile) across, its
  sides down, and its middle both ways. Its minimum size is its margins.
- `ProgressBar` draws its `background` style box, then its `fill` box as far as its value: the
  fill's margins plus the rest of its length times the value's share of the range. Its
  minimum height fits "100%" in its font, inside the background's margins. `ui.layout` reports
  the percentage it shows as its line.
- `texture_filter` picks how a control's textures are sampled; `inherit` takes the nearest
  parent's that isn't, then the project's `rendering.texture_filter`.

### Buttons

`Button`, `ImageButton` and the [check boxes](#check-boxes) work like this: the `gui` system
(priority -900, right after `input`) sends each tick's [input events](commands.md#inputinject)
to controls, and buttons answer them.

```json
"quit": {
  "components": {
    "Button": {"shortcut": [{"action": "ui_cancel", "type": "action"}], "text": "Quit"},
    "Widget": {}
  }
}
```

- A button is pressed when a click (by a mouse button in `button_mask`) or a tap that started on
  it ends over it, or as it starts with `press_on` `press`; when `ui_accept` (Enter, Space)
  goes down and up while it has focus; when its `shortcut` is pressed, from anywhere and before
  `ui_*` keys a focused control doesn't use; and by [`ui.press`](commands.md#uipress). A
  disabled button isn't pressed. A toggle button flips `pressed` first, and turns the
  others in its `button_group` off; the one that is on stays on.
- Controls emit world events: buttons `button_down`, `pressed`, `toggled` (data `{"toggled_on":
  bool}`) and `button_up`, and any control `mouse_entered`, `mouse_exited`, `focus_entered` and
  `focus_exited`. Gameplay code reads a tick's with `ui::events(world)` or
  `ui::was_pressed(world, button)`; agents subscribe to them with
  [`events.subscribe`](commands.md#eventssubscribe). Only entities with IDs take part.
- The pointer reaches the last control drawn under it, then its parents as `pointer_mode` says:
  `stop` keeps it, `pass` hands it on to the parent too, `ignore` lets it through to whatever is
  under. A control is hovered from when the pointer moves onto it, and its parents too up to the
  first that stops it.
- One control has focus: a left click gives it to the first control up from the one clicked
  whose `focus_mode` is `all` or `click`, without showing it; `ui_focus_next` (Tab),
  `ui_focus_prev` (Shift+Tab), `ui_up`, `ui_down`, `ui_left` and `ui_right` (the arrow keys, a
  gamepad's d-pad and left stick, once per push) move it and show it, to the control a `focus_*`
  field names or else the closest one with `focus_mode` `all` that way. A hidden control, or one
  whose `focus_mode` becomes `none`, loses focus.
- A button draws by its state, its `draw_mode` in [`ui.layout`](commands.md#uilayout): `normal`,
  `hover`, `pressed` (held down, or a toggle button that is on), `hover_pressed` (on and
  hovered, or just pressed by its shortcut) or `disabled`. `Button` draws the style box of that
  name and the `focus` box over it while it shows focus; `ImageButton` draws
  `texture_pressed` for `pressed` and `hover_pressed`, `texture_hover`, `texture_disabled`, else
  `texture_normal`.
- A `Button` is as big as its text and icon plus its style box's margins, so a button that says
  "Play" is 8 pixels wider and taller than a `Label` that does; with `clip_text`, a
  `overflow` or an `autowrap_mode`, the text doesn't widen it. Its text lays out as
  a `Label`'s, centered by default.
- `ui.layout` and `scene validate` report a `shortcut` entry that isn't a binding or names no
  action (with the closest name, among the project's actions too), a `button_group` without
  `toggles`, a `Label` on a button entity (put it in a child), two buttons on one entity and
  a `focus_*` field that names no control.
- Not yet: cursor shapes, theme sounds, `allow_unpress` groups and a click mask for
  `ImageButton`. Tooltips and drag and drop have [a section of their own](#tooltips-and-drag-and-drop). Hiding a button while it is held lets go of it without
  pressing it.

### Check boxes

`CheckBox` and `ToggleSwitch` are toggle buttons with every field of `Button`
(`toggles` starts `true` and `alignment` `"left"`), pressed, toggled and grouped as buttons are.
Instead of a style box they draw an icon beside their text, from their [theme
items](#theme-items): a check box a box before the text, `checked` or `unchecked`, or
`radio_checked` or `radio_unchecked` when it is in a `button_group`; a check button a switch
after it, `checked` or `unchecked`. Disabled, they draw the `_disabled` icons; laid out right to
left, the icon goes to the other side, and a check button draws the `_mirrored` ones.

```json
"vsync": {"components": {"ToggleSwitch": {"pressed": true, "text": "V-Sync"}, "Widget": {}}}
```

- A check box is as big as its text, plus `h_separation` and the largest of its icons, plus its
  style boxes' margins (4 on each side, 6 left and right for a check button), so a check box
  that says "Sound" is 28 pixels wider than a `Label` that does.
- The icon is drawn at its own size, `icon_max_width` aside, at the left margin of the `normal`
  style box (the right one, at the other end), and centered down the button plus
  `check_v_offset`; a check box rounds that down to a whole pixel.
- The default icons are drawn by the engine, so no
  image files are needed; their names start with `builtin:` (`builtin:checked`,
  `builtin:toggle_on_mirrored`), and a theme or `theme_icons` can name them or a PNG.
  `ui.theme` lists the icons a control uses and where each comes from.

### Sliders

`Slider` is a horizontal slider (vertical with `vertical`): a value between `min_value` and
`max_value` that the pointer, keys and gamepads move.

```json
"volume": {"components": {"Widget": {"size_flags_horizontal": "expand_fill"},
  "Slider": {"step": 5, "tick_count": 5, "ticks_on_borders": true, "value": 80}}}
```

- The value is always on its step: a multiple of `step` from `min_value`, rounded with
  `rounded`, and no more than `max_value - page` or less than `min_value` unless `allow_greater`
  or `allow_lesser`. The `gui` system snaps a value set any other way, such as with
  `component.set`, at the next tick.
- A left click moves the middle of the grabber to the pointer and starts a drag
  (`drag_started`, then `value_changed` even if the value stayed); moving drags the grabber with
  the pointer, and letting go emits `drag_ended` with `{"value_changed": bool}`, whether the
  drag changed it. The wheel steps it, and gives it focus.
- With focus, `ui_left` and `ui_right` (or `ui_down` and `ui_up` for a vertical one) step it by
  `step`, mirrored right to left, and `ui_home` and `ui_end` move it to its ends. A gamepad held
  that way steps it again after half a second, then 20 times a second.
- Each change emits `value_changed` with `{"value": number}`. A change made any other way
  emits it at the next tick, once however many times the value changed.
- It draws: its `slider` style box across it, `grabber_area` (or `grabber_area_highlight` while
  hovered or focused) up to the grabber, `tick_count` `tick` icons along it, and the `grabber`
  icon (`grabber_highlight`, `grabber_disabled` when not `editable`). Its minimum size is the
  track's width and the grabber's height (the other way round for a vertical one).
- Not yet: `exp_edit`, `custom_step`, theme sounds and `share` between ranges.

### Scrolling

`ScrollBox` shows its children through its rect, moved by its scroll, with
scroll bars when they don't fit. `ScrollBar` is a horizontal scroll bar (vertical with
`vertical`) on its own. `Widget.clip_children` cuts any control's children off at its rect.

```json
"log": {"components": {
  "Widget": {"children": ["quests"], "offset_right": 160, "offset_bottom": 164},
  "ScrollBox": {"follow_focus": true, "horizontal_scroll_mode": "disabled"}}}
```

- Each child takes its minimum size, or the whole visible width or height on an axis where its
  size flags expand, then moves left and up by `scroll_horizontal` and `scroll_vertical`.
  Scrolling goes as far as the biggest child leaves: `ui.layout`'s `scroll_max`. A scroll set
  from outside the UI, such as with `component.set`, is held to that at the next tick.
- With `auto`, a scroll bar shows on an axis whose children don't fit, along the right edge (the
  left one right to left) or the bottom, and the bars take room from the view. `always` shows
  it anyway, `reserve` keeps its room even while hidden, `never` scrolls with no bar and
  `disabled` doesn't scroll: the container grows to its children's size on that axis.
- The wheel scrolls an eighth of the visible height a turn (Shift, or
  `scroll_horizontal_by_default`, sideways); what it can't scroll goes on to the container
  outside. Buttons and other controls inside let wheel events through.
- A finger scrolls it by dragging past `scroll_deadzone` (`scroll_started`), and it glides on
  when let go, slowing by 1000 pixels a second each second, until it stops or reaches an end
  (`scroll_ended`). Touches start on the container itself or a child that passes the pointer
  (`pointer_mode` `pass`); a button stops them.
- With `follow_focus`, a control inside that gets focus is scrolled into view, the inner
  container first when they nest.
- A scroll bar's grabber is `page`'s share of the bar long. A click before or after it moves the
  value a page; dragging it moves the value with the pointer; the wheel moves it an eighth of a
  page. Each change emits `value_changed` with `{"value": number}` and `scrolling`. A
  container's own bars work the same and move its scroll, emitting nothing; `ui.layout` lists
  which are showing.
- A clipping control (`clip_children`, or any `ScrollBox`) draws its children only inside
  its rect, and the pointer reaches only what shows. `ui.layout` gives a control partly cut off
  a `shown_rect` and one cut off entirely `clipped`; `frame.summary` lists those under
  `clipped` and counts only what shows.
- Not yet: scroll hints (`scroll_hint_mode`) and a scroll bar's smooth scrolling.

### Menus

`Dropdown`, `MenuButton` and `PopupList` are listed together. A `PopupList` is a list of items
shown over every control while `visible`, at its `position`; it
is an entity of its own, not a control. An option button opens a list of its options below it,
as wide as the button at least, and a menu button a menu of its items, both drawn as a
`PopupList` with the [`PopupList` theme items](#theme-items).

```json
"view": {"components": {"Widget": {}, "MenuButton": {"text": "View", "items": [
  {"text": "Show Grid", "checkable": "check", "checked": true},
  {"separator": true, "text": "Zoom"},
  {"text": "1x", "checkable": "radio", "checked": true}, {"text": "2x", "checkable": "radio"}]}}}
```

- One list is open at a time: opening one closes the others. A press of the button opens it (it
  emits `toggled` and `pressed`, and stays pressed while its list is open), and a press while
  it is open closes it.
- A click on an item picks it. A click outside the list closes it at the end of the tick and
  still reaches the control it lands on; one on the list's margin does nothing. A click held
  from the button and let go over an item picks it, once the list has been open 0.4 seconds.
  The pointer over an item focuses it; the wheel scrolls a list taller than the viewport.
- `ui_up` and `ui_down` move to the previous or next item, going round and skipping
  separators and disabled items; `ui_accept` picks the item focused; `ui_cancel` closes the
  list. Typing the start of an item's text, within two seconds a letter, moves to the next item
  that starts so (`allow_search`). Opened by a key, an option button's list starts on the option
  shown, and a menu button's on its first item that isn't disabled.
- Picking an item of a `PopupList` or a menu button emits `id_pressed` and `index_pressed` (data
  `{"id", "index"}`, the ID being the item's index when it has none) and closes the menu as its
  `hide_on_*` fields say. Picking an option of an option button sets `selected` and emits
  `item_selected` (data `{"index"}`) unless it was selected and `allow_reselect` is off. A check
  or radio item isn't checked by being picked:, the game sets `checked`.
- Opening and closing emit `about_to_popup` and `popup_hide` from a `PopupList` or menu button;
  moving to an item with the keys emits `id_focused` (data `{"id"}`), or `item_focused` (data
  `{"index"}`) from an option button.
- A list is as wide as its widest item, its icon and check box, `item_start_padding` and
  `item_end_padding`, plus the panel's margins and a scroll bar's width, and as tall as its items
  with `v_separation` between them, at most the viewport's height; then it scrolls. A separator
  with no text is a line of no height; one with text is a line each side of it. Right to left,
  items lay out from the right and the scroll bar goes on the left.
- A list closes when its button is hidden or destroyed. [`ui.popup`](commands.md#uipopup)
  opens and closes lists, [`ui.select`](commands.md#uiselect) picks an item, and `ui.layout`
  and `frame.summary` report each open list and its items' rects.
- `ui.layout` and `scene validate` report a `checkable` that isn't `none`, `check` or `radio`, a
  `PopupList` on a control entity and a `selected` past the options.
- An item's `tooltip` shows once the pointer rests on it, as a control's
  [`tooltip_text`](#tooltips-and-drag-and-drop) does.
- Not yet: submenus, item shortcuts, multistate items, dragging a list's scroll bar and holding a
  gamepad direction to move on.

### Tooltips and drag and drop

Tooltips and drag and drop: a control's `tooltip_text` shows after the pointer rests
on it, and the `DragAndDrop` component lets a control give, test and take dragged data. From
[examples/ui-drag-and-drop](../../examples/ui-drag-and-drop/):

```json
"sword": {"components": {
  "Widget": {"mouse_filter": "pass", "tooltip_text": "Sword: 12 damage"},
  "ColorFill": {"color": [0.75, 0.78, 0.82, 1]},
  "DragAndDrop": {"drag_data": {"kind": "item", "id": "sword"}, "drag_preview": "sword_ghost"}}},
"slot_3": {"components": {
  "Widget": {"offset_left": 128, "offset_top": 40, "offset_right": 176, "offset_bottom": 88},
  "ColorFill": {},
  "DragAndDrop": {"can_drop": [{"kind": "item"}]}}}
```

- The pointer resting on a control for `ui.tooltip_delay_seconds` (0.5 seconds) with no button held
  shows its `tooltip_text`, or the first parent's up to one that stops the mouse, without the
  blanks at its ends. The tooltip is a `TooltipLabel` in a `TooltipPanel`
  ([theme items](#theme-items)) at `ui.tooltip_offset` (`[10, 10]`) from where the
  pointer came to rest, over every control and popup menu; where it would leave the viewport it
  goes on the other side of the pointer, or against the viewport's edge.
- Moving over the same tooltip keeps it; moving onto a control with another, or more than 5
  pixels while it waits, starts the wait over. A press, Escape (which goes no further), the
  pointer entering the tooltip, or its control hidden or destroyed hides it.
- Pressing on a control and moving more than `ui.drag_threshold` (10) pixels starts a drag of
  what it gives: its `drag_data`, a text field's selection, or else its first parent's that
  gives something, up to one that stops the mouse. The control emits `drag_begin` (data
  `{"data"}`), and its `drag_preview` follows the pointer with its top-left corner, over the
  other controls and under popup menus; the pointer passes through the preview.
- Letting go over a control that takes the data (one of its `can_drop` patterns matches, or a
  text field that is editable and given text), or the first parent that does, drops it there:
  that control emits `drop_data` (data `{"data", "from", "position"}`, the position in its
  rect). The control dragged then emits `drag_end` (data `{"successful"}`). Letting go where
  nothing takes it, a right click or Escape cancels the drag. What a drop means is up to the
  game: read `drop_data` and change the world.
- A text field's selection drags: dropped on another field it moves there, selected, with Ctrl
  (Command on a Mac) held it is copied, and dropped on its own selection nothing changes. A drop
  caret shows where it would go.
- Gameplay code can do the same in C++ with `ui::set_drag_forwarding`, `ui::set_drag_preview`,
  `ui::force_drag`, `ui::show_tooltip` and `ui::cancel_tooltip`.
- [`ui.drag`](commands.md#uidrag) drags one control onto another, [`ui.tooltip`](commands.md#uitooltip)
  shows a tooltip, and `ui.layout` and `frame.summary` report the tooltip shown and the drag
  going on.
- `ui.layout` and `scene validate` report a `tooltip_text` on a control the pointer passes by, a
  `drag_preview` that isn't a control with no parent, and a `DragAndDrop` on an entity with no
  `Widget`.
- Not yet: custom tooltip controls (`_make_custom_tooltip`) and dragging between windows.

### Text fields

`TextField` is a one-line text field. The `gui` system edits it from the tick's [input
events](commands.md#inputinject), so the same keys, clicks and input methods work on every
platform. From [examples/text-input](../../examples/text-input/):

```json
"name": {
  "components": {
    "TextField": {"clear_button_enabled": true, "max_length": 20, "placeholder_text": "Your name"}
  }
}
```

- A click, Tab, `ui.focus` or [`ui_text_submit`](project-format.md#input-actions) while it has
  focus starts editing; focus moved by the arrow keys or a gamepad doesn't. `ui_text_submit`
  (Enter) emits `text_submitted` and stops editing unless `keep_editing_on_text_submit`;
  `ui_cancel` (Escape) and losing focus stop it. A field takes focus by default (`focus_mode`
  `all`).
- While editing, typed characters (key events with a `unicode` character and no Ctrl, Alt or
  Command) go in at the caret, replacing the selection. The
  [text actions](project-format.md#input-actions) move the caret by character, word and line,
  select with Shift, delete, select all, cut, copy, paste, undo and redo. A double click selects
  a word, a triple click all of it, and a drag selects; a right click places the caret.
- An input method's composition (`ime` events) shows at the caret, underlined, until it commits
  the result as typed text. The platform shows its candidate window next to the caret: games
  pass `ui::text_input(world)` to `SdlReader::set_text_input` each tick, which also shows the
  on-screen keyboard of `virtual_keyboard_type` on phones.
- `text` and `caret_column` are the truth: the field writes them as it is edited, and setting
  `text` from outside (a command, an animation, gameplay code) starts its undo history again.
  Undo takes back a tick's typing at a time.
- A field emits `text_changed` (data `{"text": string}`, once a tick, after the tick's typing),
  `text_submitted` (`{"text": string}`), `text_change_rejected` (`{"rejected_substring":
  string}`, what `max_length` left out) and `editing_toggled` (`{"toggled_on": bool}`) as world
  events, with the focus and hover events every control has.
- The clipboard is the session's own headless and in tests; a game in a window shares the
  system's. [`ui.clipboard`](commands.md#uiclipboard) reads and sets it.
- It draws its `normal` style box (`read_only` when not `editable`), the `focus` box while it has
  focus, the selection in `selection_color`, the text (`font_placeholder_color` for the
  placeholder, `font_uneditable_color` when not `editable`, `font_selected_color` where
  selected), the caret `caret_width` wide and the clear button or right icon. Text that doesn't
  fit scrolls to keep the caret in view. Its minimum size is its style box's margins round
  `minimum_character_width` "W"s of its font, its icon and a line's height.
- Not yet: the context menu, middle-click paste of the primary selection and
  `structured_text_bidi_override`. `editing_toggled` is emitted only when editing really
  starts or stops.

### Text fields of several lines

`TextArea` is a text field of several lines. The `gui` system edits it from the tick's
input events. From [examples/text-editor](../../examples/text-editor/):

```json
"letter": {
  "components": {
    "Widget": {"custom_minimum_size": [0.0, 124.0]},
    "TextArea": {"highlight_current_line": true, "placeholder_text": "Write to Mira",
                 "wrap_mode": "boundary"}
  }
}
```

- A click, Tab or `ui.focus` gives it focus, and typing goes in at the caret, as in a
  `TextField`; it has no editing mode. `ui_text_newline` (Enter) starts a line,
  `ui_text_newline_blank` (Ctrl+Enter) a blank one below the caret's and
  `ui_text_newline_above` (Ctrl+Shift+Enter) one above. `ui_text_indent` (Tab) types a tab
  while `tab_input_mode` is on; `ui_focus_mode` (Ctrl+M) turns that off and on.
- The [text actions](project-format.md#input-actions) move the caret by character, word, row
  (keeping its x), page and to the ends of the row, line and text, select with Shift, delete,
  scroll a line (`ui_text_scroll_up`, `ui_text_scroll_down`), select all, select the word
  under the caret, drop the selection (Escape), cut, copy, paste, undo and redo; Insert
  switches to typing over characters. With nothing selected, cut and copy take the caret's line
  and pasting it puts it back as a line above the caret's. A double click selects a word, a
  triple click a line, and a drag selects by character, word or line.
- The wheel scrolls three lines a notch (fifteen with Alt, sideways with Shift); a finger's
  tap places the caret and its drag scrolls. The view follows the caret, a scroll bar shows when
  the text doesn't fit, and tabs stop every four spaces. The scroll bars work as a
  `ScrollBar`'s: a click beside the grabber pages, the grabber drags and the wheel over one
  moves an eighth of a page; the caret stays where it is.
- `text`, `caret_line`, `caret_column`, `scroll_vertical` and `scroll_horizontal` are the truth: the
  field writes them as it is edited. Text set from outside is set as one step that undo takes back,
  and a caret moved from outside drops the selection. Typing is one undo step until a three-second
  pause or another kind of edit.
- It emits `text_changed` and `caret_changed` (once a tick, after the tick's edits),
  `lines_edited_from` (`{"from_line": int, "to_line": int}`, from the last line to the first for
  a removal) for each insertion, removal and change of composition, and `text_set` when text is
  set from outside, as world events.
- It draws its `normal` style box (`read_only` when not `editable`), the `focus` box while it has
  focus, `background_color`, the caret's row in `current_line_color` when
  `highlight_current_line`, the selection, the text (`font_readonly_color` when not `editable`,
  `font_placeholder_color` for the placeholder, `font_selected_color` where selected if not
  transparent), the caret, an input method's composition underlined and the scroll bars, in
  the `VScrollBar` and `HScrollBar` theme types' styles, the grabber lit under the pointer and
  while dragged. Its minimum size is its style box's margins, plus its text with
  `scroll_fit_content_height` or `scroll_fit_content_width`.
- Not yet: several carets, the context menu, the minimap, middle-click paste and smooth
  scrolling.

### Searching and highlighting code

A `TextArea` marks text it is told to look for and colors code, with search highlights and
`SyntaxColors`:

```json
"script": {
  "components": {
    "Widget": {"custom_minimum_size": [0.0, 120.0]},
    "TextArea": {"text": "func jump():\n\tvelocity.y = -400 # up", "search_text": "velocity",
                 "highlight_all_occurrences": true},
    "SyntaxColors": {"number_color": [0.6, 1, 0.7, 1], "symbol_color": [0.7, 0.8, 1, 1],
                        "function_color": [0.3, 0.8, 1, 1],
                        "member_variable_color": [0.7, 0.9, 1, 1],
                        "keyword_colors": {"func": [1, 0.4, 0.5, 1]},
                        "color_regions": {"#": [0.8, 0.8, 0.8, 0.5], "\" \"": [1, 0.9, 0.6, 1]}}
  }
}
```

- `search_text` is marked wherever it occurs in the rows in view, in `search_result_color`
  with a one-pixel `search_result_border_color` outline. It ignores case unless `search_flags`
  has `match_case`, and with `whole_words` takes only matches with a symbol, a space or the
  line's edge on each side. [`ui.search`](commands.md#uisearch) finds the next match from the
  caret, or every match, and `ui.layout` reports the ones in view.
- With `highlight_all_occurrences`, a selection that isn't only whitespace marks its other
  copies in view, whole words of the same case, in `word_highlighted_color`.
- A `SyntaxColors` on the entity colors each line: color regions first, from their start key to
  their end key (over several lines until it comes) or to the line's end, the longest start key
  tried first; in a region that starts with `"` or `'`, a `\` and the character after it take
  `symbol_color`. Then keywords, member keywords (not after a `.`), a word before `(` (spaces
  between allowed) in `function_color`, a word after `.` in `member_variable_color`, symbols,
  and numbers, with hex digits after `0x`, a decimal point, an `f` and an exponent's `e`. The
  rest takes the `TextArea`'s font color, and when it isn't `editable` no color is more opaque
  than `font_readonly_color`. Selected text takes `font_selected_color` when it isn't
  transparent.
- `scene validate` reports a `SyntaxColors` with no `TextArea` beside it and color region
  keys that are refused: a start or end that isn't all symbols, an empty
  start, or two regions with the same start.

### Gutters and line numbers

A `TextArea` draws columns left of its text, called gutters, and a `CodeEditor` beside it makes
it a code editor: line numbers, breakpoints, bookmarks, executing lines and line length
guidelines.

```json
"script": {
  "components": {
    "Widget": {"custom_minimum_size": [0.0, 160.0]},
    "TextArea": {"text": "func jump():\n\tvelocity.y = -400",
                 "gutters": [{"name": "warnings", "width": 16,
                              "lines": [{"line": 1, "text": "!", "color": [1, 0.8, 0.2, 1]}]}]},
    "CodeEditor": {"gutters_draw_line_numbers": true, "gutters_draw_breakpoints_gutter": true,
                 "breakpointed_lines": [1], "line_length_guidelines": [80]}
  }
}
```

- A `CodeEditor` adds two gutters before the `TextArea`'s own: `main_gutter`, a row wide (half
  that when it shows only bookmarks), drawn when it shows breakpoints, bookmarks or executing
  lines, and `line_numbers`, a `0` wider than the digits of the line count (at least
  `gutters_line_numbers_min_digits`), drawn with `gutters_draw_line_numbers`. The text starts 2
  pixels after the last gutter drawn. Gutters take the right side when the control is laid out
  right to left.
- The main gutter draws the `breakpoint` icon on `breakpointed_lines` in `breakpoint_color`, the
  `bookmark` icon on `bookmarked_lines` in `bookmark_color` and the `executing_line` icon on
  `executing_lines` in `executing_line_color`, each inset. Under the pointer it shows where a
  click would put a breakpoint (darker) or take one off (lighter), or a bookmark with Shift
  held. Line numbers are drawn in `line_number_color`, padded to their digits, and
  `line_length_guidelines` as lines a pixel wide in `line_length_guideline_color`, the first one
  brightest.
- The `TextArea`'s own gutters show each entry's `text` (`string`) or `icon` (`icon`, inset a
  sixth of the gutter on each side, keeping its shape) in its `color` on its `line`.
- A left click or a tap in a gutter emits `gutter_clicked` (`{"line": int, "gutter": string}`).
  In a `CodeEditor`, a click in the main gutter toggles a breakpoint (a bookmark with Shift) and
  emits `breakpoint_toggled` (`{"line": int}`); a click on a line number selects the line, and
  dragging from it selects whole lines.
- Breakpoints, bookmarks, executing lines and gutter entries stay on their lines as the user
  types: lines inserted above move them down, a new
  line at a line's start moves that line's down with it, and a line joined onto the one before
  loses its own. `breakpoint_toggled` is emitted for each line a breakpoint left or came to.
  They are part of the
  component and stay as they are when text is set from outside.
- [`ui.layout`](commands.md#uilayout) reports each gutter drawn with its rect on screen and the
  rows' `line_height`. `scene validate` reports a `CodeEditor` with no `TextArea`, a gutter `type`
  other than `string` or `icon`, a negative `width`, and lines below 0 or past the text's last.
- A `CodeEditor` uses its own theme type, which falls back to `TextArea`'s.

### Accessibility

Controls describe themselves to a screen reader in `NOTIFICATION_ACCESSIBILITY_UPDATE`
(`engine/ui/src/accessibility.cpp`): each is an element of the accessibility tree with a role, a
name, a value, states, its bounds and the actions it takes, in the controls' tree.
[`ui.accessibility`](commands.md#uiaccessibility) returns the tree and
[`ui.accessibility_action`](commands.md#uiaccessibility_action) does what a screen reader asks,
so an agent can check a game can be played without seeing it.

| Control | Role | What it adds |
| --- | --- | --- |
| Any | `container` | `accessibility_name`, `_description` and `_live`, `tooltip_text`, the related controls, flags `hidden` (its own `visible` off), `clips_children` and `touch_passthrough` (`pointer_mode` `pass`), and the actions `focus`, `blur`, `show_tooltip`, `hide_tooltip` and `scroll_into_view` |
| `Button`, `CheckBox`, `ToggleSwitch`, `Dropdown`, `MenuButton`, `ImageButton` | `button`, `check_box` (`radio_button` in a `button_group`), `check_button` | `click`; `checked` in toggle mode; `disabled`; the other buttons of its group; a `Button`'s text names it (`"name: text"` with an `accessibility_name`; its tooltip when it has neither); an `Dropdown` opens a `list` popup, a `MenuButton` a `menu` |
| `Label` | `static_text` | Its text as the value |
| `TextField` | `text_field` | Its text as the value (a `secret` one's as its secret characters), the selection or caret, `readonly`, the placeholder (shown while empty, naming it when unnamed) and `set_value` |
| `TextArea`, `CodeEditor` | `multiline_text_field` | As `TextField` |
| `Slider`, `ScrollBar`, `ProgressBar` | `slider`, `scroll_bar`, `progress_indicator` | The range `[value, min, max, step]` (a step of 1 when it has none), `increment`, `decrement` and `set_value` |
| `ScrollBox` | `scroll_view` | `scroll_up`, `scroll_down`, `scroll_left`, `scroll_right` (a page, or an eighth of one for an item) and `set_scroll_offset` |
| `Panel` | `panel` | |
| `ColorFill` | `container` | Its color |
| `Video` | `video` | |
| An open popup menu | `menu`, its items `menu_item`, `menu_item_check_box` or `menu_item_radio` | Under the button that opened it, or a root for a `PopupList`; items say `checked`, `disabled`, `selected` (the one hovered or moved to) and take `click` |

- The control with focus is focused, or while a popup menu is open, its item moved to (or the
  menu).
- A control is served to a screen reader as project.json's
  [`ui.accessibility_support`](project-format.md) says:
  `auto` (while one is in use, which the platform's
  backend reports), `always` or `disabled`. While it is, `focus_mode` `accessibility` takes focus as
  `all` does.
- `ui.accessibility` reports as problems a control that can take focus with no name, an
  `accessibility_name` holding its class name or a control character, and related controls that
  aren't controls.
- Games and `slash-cli run` hand the tree to the system's screen reader through
  [AccessKit](https://github.com/AccessKit/accesskit-c)
  (`engine/accessibility`): UI Automation on Windows (Narrator, NVDA, JAWS), VoiceOver on macOS
  and AT-SPI on Linux (Orca), unless `ui.accessibility_support` is `disabled`. Each tick sends
  the elements that changed, with bounds in the window's pixels, and runs what the screen reader
  asked through `ui.accessibility_action`'s actions. `auto` serves one while Windows' screen
  reader flag or VoiceOver is on, or while AT-SPI reads on Linux. Builds made where cargo isn't
  installed leave AccessKit out and serve none.
- On the web, which has no AccessKit adapter, the tree is a DOM of WAI-ARIA elements (roles such
  as `button`, `checkbox`, `slider`, `textbox` and `menuitem`, with `aria-label`,
  `aria-checked`, `aria-valuenow` and the rest) placed over the canvas inside a
  `#slash-accessibility` element, unseen and taking no pointer events, so the page's screen reader
  reads and works the controls. Focus follows the game's while the page's focus is on the game,
  and a screen reader's click or focus on an element runs as `ui.accessibility_action`'s `click`
  or `focus`. A page can't tell whether a screen reader is running, so `auto` counts one as in use
  from the first click or focus it gives an element.
- On Android, TalkBack reads the tree as virtual views of the game's surface, each the widget its
  role is (`Button`, `CheckBox`, `Switch`, `EditText`, `SeekBar`, `ScrollView` and the rest) with
  its text, hint, state, range and live region, and explores it by touch. Its actions run on the
  controls: click, focus, set text and progress, show on screen, and scrolling forward and
  backward, which steps a range or scrolls a `ScrollBox`. `auto` serves it while a
  touch-exploring service such as TalkBack is on.
- On iOS, VoiceOver reads each control as a `UIAccessibilityElement` in the game's view, with its
  label, value, hint and traits (button, toggle button on iOS 17 and later, static text,
  adjustable, selected, not enabled); containers are left out. A double tap clicks, swipes up and
  down step an adjustable range, and three-finger swipes scroll the `ScrollBox` holding the
  element. VoiceOver follows the game's focus and speaks what changes in a live region. `auto`
  serves it while VoiceOver runs.
- Not yet: text runs and
  selections in a `TextArea`, keyboard drag and drop (`ui_accessibility_drag_and_drop`) and
  announcements.

### Theme items

A control's look comes from theme items: a control uses its `theme_override_*` fields, then its
[themes](#themes), then the defaults below. `ui.layout` and `scene validate` report names its
type doesn't have, with the closest one, and [`ui.theme`](commands.md#uitheme) lists the items a
control uses and where each comes from.

| Type | Kind | Name | Default |
| --- | --- | --- | --- |
| `Label` | font | `font` | The built-in font, Roboto Regular |
| | font size | `font_size` | `16` |
| | color | `font_color` | `[1, 1, 1, 1]` |
| | color | `font_outline_color` | `[0, 0, 0, 1]` |
| | color | `font_shadow_color` | `[0, 0, 0, 0]`, no shadow |
| | constant | `outline_size` | `0`; the outline reaches a quarter of it in pixels |
| | constant | `shadow_offset_x`, `shadow_offset_y` | `1` |
| | constant | `shadow_outline_size` | `1` |
| | constant | `line_spacing` | `3` |
| | constant | `paragraph_spacing` | `0` |
| `Panel`, `PanelBox` | style | `panel` | flat `[0.1, 0.1, 0.1, 0.6]`, `corner_radius` 3 |
| `ProgressBar` | style | `background` | flat `[0.1, 0.1, 0.1, 0.3]`, `corner_radius` 6, `content_margin` 2 |
| | style | `fill` | flat `[1, 1, 1, 0.4]`, `corner_radius` 6, `content_margin` 2 |
| | font, font size | `font`, `font_size` | The built-in font, `16` |
| | color | `font_color` | `[0.95, 0.95, 0.95, 1]` |
| | color | `font_outline_color` | `[0, 0, 0, 1]` |
| | constant | `outline_size` | `0` |
| `Button` | style | `normal` | flat `[0.1, 0.1, 0.1, 0.6]`, `corner_radius` 3, `content_margin` 4 |
| | style | `hover` | flat `[0.225, 0.225, 0.225, 0.6]`, the same shape |
| | style | `pressed` | flat `[0, 0, 0, 0.6]`, the same shape |
| | style | `disabled` | flat `[0.1, 0.1, 0.1, 0.3]`, the same shape |
| | style | `focus` | a `[1, 1, 1, 0.75]` border 2 wide, `outset` 2, no center |
| | style | `hover_pressed` | none: `pressed` is drawn unless a theme sets it |
| | style | `normal_mirrored`, `hover_mirrored`, `pressed_mirrored`, `disabled_mirrored`, `hover_pressed_mirrored` | none: drawn in place of the state's box when the button lays out right to left and a theme sets it |
| | font, font size | `font`, `font_size` | The built-in font, `16` |
| | color | `font_color`, `font_focus_color` | `[0.875, 0.875, 0.875, 1]`, `[0.95, 0.95, 0.95, 1]` |
| | color | `font_hover_color` | `[0.95, 0.95, 0.95, 1]` |
| | color | `font_pressed_color`, `font_hover_pressed_color` | `[1, 1, 1, 1]` |
| | color | `font_disabled_color` | `[0.875, 0.875, 0.875, 0.5]` |
| | color | `font_outline_color` | `[0, 0, 0, 1]` |
| | color | `icon_normal_color`, `icon_hover_color`, `icon_pressed_color`, `icon_hover_pressed_color`, `icon_focus_color` | `[1, 1, 1, 1]` |
| | color | `icon_disabled_color` | `[1, 1, 1, 0.4]` |
| | constant | `outline_size`, `line_spacing` | `0` |
| | constant | `h_separation` | `4`, between the icon and the text |
| | constant | `icon_max_width` | `0`, no limit |
| | constant | `align_to_largest_stylebox` | `0`; 1 keeps the text in place as the style changes |
| `Button`, `ImageButton` | constant | `click_margin` | `0`, pixels round the rect that still hit it |
| `CheckBox`, `ToggleSwitch` | style | `normal`, `pressed`, `hover`, `hover_pressed`, `disabled` | empty, `content_margin` 4 (a check button's 6 left and right) |
| | style | `focus` | as `Button`'s |
| | font, font size, color | `font`, `font_size`, `font_*_color` | as `Button`'s |
| | constant | `h_separation` | `4`, between the icon and the text |
| | constant | `check_v_offset` | `0`, pixels to move the icon down |
| | constant | `outline_size` | `0` |
| `CheckBox` | icon | `checked`, `unchecked` | `builtin:checked`, `builtin:unchecked`: a 16-pixel rounded box, white with a dark check mark, or dark and empty |
| | icon | `radio_checked`, `radio_unchecked` | `builtin:radio_checked`, `builtin:radio_unchecked`: a 16-pixel circle with a dot, or empty |
| | icon | `checked_disabled`, `unchecked_disabled`, `radio_checked_disabled`, `radio_unchecked_disabled` | the same, fainter (`builtin:` and the item's name) |
| | color | `checkbox_checked_color`, `checkbox_unchecked_color` | `[1, 1, 1, 1]`, tinting the icon |
| `ToggleSwitch` | icon | `checked`, `unchecked` | `builtin:toggle_on`, `builtin:toggle_off`: a 32 x 16 switch with its knob at the right, or dark at the left |
| | icon | `checked_disabled`, `unchecked_disabled` | `builtin:toggle_on_disabled`, `builtin:toggle_off_disabled` |
| | icon | `checked_mirrored`, `unchecked_mirrored`, `checked_disabled_mirrored`, `unchecked_disabled_mirrored` | the same switches the other way round, for right to left (`builtin:toggle_on_mirrored` and so on) |
| | color | `button_checked_color`, `button_unchecked_color` | `[1, 1, 1, 1]`, tinting the icon |
| `Dropdown` | style | `normal`, `hover`, `pressed`, `disabled` and their `_mirrored` boxes | as `Button`'s, with `content_margin` 8 left and right |
| | style | `focus` | as `Button`'s |
| | icon | `arrow` | `builtin:option_button_arrow`: a 12-pixel chevron pointing down, at the end of the button |
| | constant | `arrow_margin` | `4`, between the arrow and the button's edge |
| | constant | `modulate_arrow` | `0`; 1 tints the arrow with the font color |
| | font, font size, color, constant | `font`, `font_size`, `font_*_color`, `h_separation`, `outline_size` | as `Button`'s |
| `MenuButton` | style, font, font size, color, constant | | as `Button`'s, but `font_disabled_color` is `[1, 1, 1, 0.3]` |
| `PopupList` | style | `panel` | flat `[0.25, 0.25, 0.25, 1]`, `corner_radius` 3, `content_margin` 4, a `[0.175, 0.175, 0.175, 1]` border 2 wide |
| | style | `hover` | flat `[0.4, 0.4, 0.4, 1]`, `corner_radius` 3, `content_margin` 4: behind the item focused |
| | style | `separator`, `labeled_separator_left`, `labeled_separator_right` | a `[0.5, 0.5, 0.5, 1]` line 1 thick, `content_margin` 4 left and right |
| | icon | `checked`, `unchecked`, `radio_checked`, `radio_unchecked` and their `_disabled` ones | as `CheckBox`'s |
| | font, font size | `font`, `font_size`, `font_separator`, `font_separator_size` | The built-in font, `16` |
| | color | `font_color`, `font_hover_color`, `font_separator_color` | `[0.875, 0.875, 0.875, 1]` |
| | color | `font_disabled_color` | `[0.4, 0.4, 0.4, 0.8]` |
| | color | `font_outline_color`, `font_separator_outline_color` | `[0, 0, 0, 1]` |
| | constant | `v_separation`, `h_separation` | `4`, between items, and between an item's check box, icon and text |
| | constant | `indent` | `10`, pixels per `indent` of an item |
| | constant | `item_start_padding`, `item_end_padding` | `2` |
| | constant | `icon_max_width` | `0`, no limit |
| | constant | `outline_size`, `separator_outline_size` | `0` |
| `TooltipPanel` | style | `panel` | flat `[0, 0, 0, 0.5]`, `corner_radius` 3, `content_margin` 8 left and right, 2 top and bottom |
| `TooltipLabel` | font, font size | `font`, `font_size` | as `Label`'s |
| | color | `font_color` | `[0.875, 0.875, 0.875, 1]` |
| | color, constant | `font_shadow_color`, `font_outline_color`, `shadow_offset_x`, `shadow_offset_y`, `outline_size` | as `Label`'s |
| `HSlider`, `VSlider` | style | `slider` | flat `[0.1, 0.1, 0.1, 0.6]`, `corner_radius` 4, `content_margin` 4: the track |
| | style | `grabber_area`, `grabber_area_highlight` | flat `[1, 1, 1, 0.4]` and `[1, 1, 1, 0.75]`, the same shape: the track up to the grabber |
| | icon | `grabber`, `grabber_highlight`, `grabber_disabled` | `builtin:slider_grabber`, `builtin:slider_grabber_hl`, `builtin:slider_grabber_disabled`: a 16-pixel white circle at 0.75, 1 and 0.37 |
| | icon | `tick` | `builtin:hslider_tick` (4 x 8) or `builtin:vslider_tick` (8 x 4) |
| | constant | `center_grabber` | `0`; 1 lets the grabber's middle reach the ends |
| | constant | `grabber_offset`, `tick_offset` | `0`, pixels to move the grabber and ticks across the track |
| | constant | `grabber_max_size`, `tick_max_size` | `0`, no limit: the largest the icon is drawn, keeping its aspect |
| `TextField` | style | `normal` | flat `[0.1, 0.1, 0.1, 0.6]`, `corner_radius` 3, `content_margin` 4, a `[0, 0, 0, 0.6]` bottom border 2 wide |
| | style | `read_only` | flat `[0.1, 0.1, 0.1, 0.3]`, the same shape, a `[0, 0, 0, 0.3]` bottom border |
| | style | `focus` | as `Button`'s |
| | font, font size | `font`, `font_size` | The built-in font, `16` |
| | color | `font_color`, `font_selected_color` | `[0.875, 0.875, 0.875, 1]`, `[1, 1, 1, 1]` |
| | color | `font_uneditable_color` | `[0.875, 0.875, 0.875, 0.5]` |
| | color | `font_placeholder_color` | `[0.875, 0.875, 0.875, 0.6]` |
| | color | `font_outline_color` | `[0, 0, 0, 1]` |
| | color | `caret_color` | `[0.95, 0.95, 0.95, 1]` |
| | color | `selection_color` | `[0.5, 0.5, 0.5, 1]` |
| | color | `clear_button_color`, `clear_button_color_pressed` | `[0.875, 0.875, 0.875, 1]`, `[1, 1, 1, 1]` |
| | constant | `minimum_character_width` | `4` |
| | constant | `outline_size` | `0` |
| | constant | `caret_width` | `1` |
| `TextArea` | style | `normal`, `read_only`, `focus` | As `TextField`'s |
| | font, font size | `font`, `font_size` | The built-in font, `16` |
| | color | `font_color` | `[0.875, 0.875, 0.875, 1]` |
| | color | `font_selected_color` | `[0, 0, 0, 0]`: selected text keeps its color |
| | color | `font_readonly_color` | `[0.875, 0.875, 0.875, 0.5]` |
| | color | `font_placeholder_color` | `[0.875, 0.875, 0.875, 0.6]` |
| | color | `font_outline_color`, `caret_background_color` | `[0, 0, 0, 1]` |
| | color | `caret_color` | `[0.875, 0.875, 0.875, 1]` |
| | color | `selection_color` | `[0.5, 0.5, 0.5, 1]` |
| | color | `current_line_color` | `[0.25, 0.25, 0.26, 0.8]` |
| | color | `word_highlighted_color` | `[0.5, 0.5, 0.5, 0.25]` |
| | color | `search_result_color` | `[0.3, 0.3, 0.3, 1]` |
| | color | `search_result_border_color` | `[0.3, 0.3, 0.3, 0.4]` |
| | color | `background_color` | `[0, 0, 0, 0]`, none |
| | constant | `line_spacing` | `4` |
| | constant | `outline_size` | `0` |
| | constant | `caret_width` | `1` |
| | constant | `wrap_offset` | `10`, pixels left free at the right of wrapped rows |
| `CodeEditor` | icon | `breakpoint`, `bookmark`, `executing_line` | Built in |
| | color | `breakpoint_color` | `[0.9, 0.29, 0.3, 1]` |
| | color | `bookmark_color` | `[0.5, 0.64, 1, 0.8]` |
| | color | `executing_line_color` | `[0.98, 0.89, 0.27, 1]` |
| | color | `line_number_color` | `[0.67, 0.67, 0.67, 0.4]` |
| | color | `line_length_guideline_color` | `[0.3, 0.5, 0.8, 0.1]` |
| | color | `word_highlighted_color` | `[0.8, 0.9, 0.9, 0.15]` |
| | others | | As `TextArea`'s |
| `HScrollBar`, `VScrollBar` | style | `scroll` | flat `[0.1, 0.1, 0.1, 0.6]`, `corner_radius` 10, `content_margin` 4 across it |
| | style | `scroll_focus` | as `Button`'s `focus` |
| | style | `grabber` | flat `[1, 1, 1, 0.4]`, `corner_radius` 10, `content_margin` 4 |
| | style | `grabber_highlight`, `grabber_pressed` | the same shape, `[1, 1, 1, 0.75]` while hovered and `[0.75, 0.75, 0.75, 0.75]` while dragged |
| | icon | `increment`, `increment_highlight`, `increment_pressed`, `decrement`, `decrement_highlight`, `decrement_pressed` | `""`: no arrows |
| | constant | `padding_top`, `padding_bottom` (`HScrollBar`), `padding_left`, `padding_right` (`VScrollBar`) | `0` |
| `ScrollBox` | style | `panel` | empty: it draws nothing behind its children |
| | style | `focus` | a `[1, 1, 1, 0.75]` border 2 wide, `outset` 4, no center, drawn with `draw_focus_border` |
| | constant | `scrollbar_margin_left`, `scrollbar_margin_top`, `scrollbar_margin_right`, `scrollbar_margin_bottom` | `-1`: the `panel` style box's margin on that side; the gap between the bars and its edges |
| | constant | `scrollbar_h_separation`, `scrollbar_v_separation` | `0`, between the vertical or horizontal bar and the children |
| `StackBox` (`HBoxContainer`, `VBoxContainer`) | constant | `separation` | `4` |
| `GridBox`, `FlowBox` (`HFlowContainer`, `VFlowContainer`) | constant | `h_separation`, `v_separation` | `4` |
| `MarginBox` | constant | `margin_left`, `margin_top`, `margin_right`, `margin_bottom` | `0` |

`Widget`, `ColorFill`, `Picture`, `NineSlice` and `CenterBox` have no theme items.
An entity with several UI components has the items of each.

### Themes

A theme is a `.theme.json` file of items by control type
(`slash-cli schema theme`):

```json
{
  "format": 1,
  "default_font_size": 18,
  "types": {
    "Header": {
      "base_type": "Label",
      "font_sizes": {"font_size": 24}
    },
    "Label": {
      "colors": {"font_color": [0.9, 0.9, 0.95, 1]}
    },
    "PanelBox": {
      "styles": {
        "panel": {"bg_color": [0.12, 0.13, 0.18, 0.95], "content_margin": 16, "corner_radius": 10}
      }
    }
  }
}
```

| Field | Meaning |
| --- | --- |
| `format` | Must be 1 |
| `default_font` | The font of every type in this theme that names none: a `.ttf`, `.otf` or `.font.json` file |
| `default_font_size` | The font size of every type in this theme that names none |
| `types` | Items by type: `colors`, `constants`, `fonts`, `font_sizes`, `icons` and `styles`, each by name |

- A type is a control type name (`Label`, `VBoxContainer`, `Container`,
  `Range` and so on), or a variation: a name with a `base_type`, which can be another
  variation. A control whose `theme_type_variation` names one uses its items first, then its
  base types', then its own type's.
- A type's items apply to the types built on it: `StackBox`'s to `HBoxContainer` and
  `VBoxContainer`, `Container`'s to every container, `Widget`'s to every control.
- A control looks each item up in its `theme_override_*` fields, then in the themes on its own
  and its parents' `Widget.theme`, nearest first, then in the project's `ui.theme`
  ([project.json](project-format.md)), then in the default theme. In each theme a type's
  own item comes before the theme's `default_font` and `default_font_size`.
- `scene validate` checks a theme file for unknown types and item names (with the closest
  ones), base types that lead nowhere or round in a loop, style boxes, icons and font paths. A
  theme that doesn't load, and a `theme_type_variation` no theme defines, are reported by
  `ui.layout` and `scene validate` on the control.
- Themes reload when their files change, as every asset does.

### Style boxes

A style box is what a panel or a bar draws behind its content, and the margins its content
keeps. In a theme's `styles` or a control's `theme_styles` it is an object with a `type` and
these fields:

| Field | Types | Default | Meaning |
| --- | --- | --- | --- |
| `type` | | `"flat"` | `flat` (a rect with rounded corners, borders and a shadow), `texture` (a texture cut into nine parts), `line` or `empty` |
| `content_margin_left`, `_top`, `_right`, `_bottom` | all | `-1` | Room kept for the content on each side; -1 takes the style's own: its border, or its texture margin |
| `outset_left`, `_top`, `_right`, `_bottom` | flat, texture | `0` | Drawn this far outside the rect |
| `fill_center` | flat, texture | `true` | Draw the middle, not only the border or the nine-patch's edges |
| `background_color` | flat | `[0.6, 0.6, 0.6, 1]` | The fill |
| `border_width_left`, `_top`, `_right`, `_bottom` | flat | `0` | Border widths in pixels |
| `border_color` | flat | `[0.8, 0.8, 0.8, 1]` | |
| `border_blend` | flat | `false` | Blend the border into the fill |
| `corner_radius_top_left`, `_top_right`, `_bottom_right`, `_bottom_left` | flat | `0` | Corner radii in pixels, shrunk to fit |
| `corner_segments` | flat | `8` | Points along each corner, 1 to 20 |
| `shadow_color`, `shadow_size`, `shadow_offset` | flat | `[0, 0, 0, 0.6]`, `0`, `[0, 0]` | A shadow that fades out over `shadow_size` pixels |
| `skew` | flat | `[0, 0]` | Slants it: an x of 1 moves the top edge right by half the height and the bottom edge left, a y of 1 the left edge down and the right edge up |
| `anti_aliasing`, `anti_aliasing_size` | flat | `true`, `1` | Smooth the edges of rounded or skewed boxes over this many pixels |
| `texture` | texture | | Project path of a PNG, BMP or KTX2 file |
| `region` | texture | `[0, 0, 0, 0]` | The part of the texture to use; a zero size uses all of it |
| `slice_margin_left`, `_top`, `_right`, `_bottom` | texture | `0` | Pixels on each side that keep their size, as `NineSlice`'s |
| `stretch_horizontal`, `stretch_vertical` | texture | `"stretch"` | `stretch`, `tile` or `tile_fit` |
| `tint` | texture | `[1, 1, 1, 1]` | Tints the texture |
| `color` | line | `[0, 0, 0, 1]` | The line's color |
| `thickness` | line | `1` | The line's width in pixels; half of it is the style's own margin on each side across the line |
| `grow_begin`, `grow_end` | line | `1` | Pixels the line reaches before the rect's start and past its end |
| `vertical` | line | `false` | Run down the rect's left side instead of along its top |

- `content_margin`, `outset`, `border_width`, `corner_radius` and `slice_margin` set all
  four sides or corners at once; the named ones override them.
- Files written with the keys' old names (`bg_color`, `expand_margin`, and the rest in
  [renamed names](renamed-names.md#style-box-keys)) still load.
- Flat boxes are drawn as rings of triangles round each corner, a feathered edge where
  anti-aliasing is on, and the shadow under them. A box with no corners, border, shadow or
  skew is one rect.
- A field its type doesn't use is an error, as is a texture box with no texture.
  [`ui.theme`](commands.md#uitheme) returns style boxes in this form, with only the fields that
  differ from the defaults.

### Fonts

A font is a `.ttf` or `.otf` file (scalable TrueType or OpenType), or a `.font.json` file that
names one and says how it draws (`slash-cli schema font`):

```json
{
  "font": "fonts/roboto.ttf",
  "format": 1,
  "multichannel_signed_distance_field": true
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | | Must be 1 |
| `font` | | Project path of the `.ttf` or `.otf` file |
| `antialiasing` | `"grayscale"` | `grayscale` for smooth edges, `none` for pixel art fonts |
| `hinting` | `"light"` | Snap outlines to pixels: `none`, `light` (vertically only) or `normal` |
| `multichannel_signed_distance_field` | `false` | Draw from one distance field per glyph, made once, which stays sharp at any size, scale and outline |
| `msdf_pixel_range` | `16` | How far from the outline the field reaches, in pixels at `msdf_size`; outlines are at most half of it |
| `msdf_size` | `48` | The font size the field is made at |
| `fallbacks` | `[]` | Fonts (`.ttf`, `.otf` or `.font.json` files) for the characters this one lacks, tried in order; their own fallbacks follow theirs |
| `allow_system_fallback` | `true` | Then take characters no fallback has from fonts installed on the machine |
| `language_support` | `{}` | Whether the font is for a language, by BCP 47 tag, such as `{"ja": true, "*": false}`; `*` is any other |
| `script_support` | `{}` | Whether the font is for a script, by ISO 15924 code, such as `{"Hani": true}`; `*` is any other |

- Each character is drawn by the first font that has it: the font, then its `fallbacks`, those
  that say they support the text's script and language first, then those for its script, then
  the rest, each list in order. A font that doesn't list a language or script supports it. The
  text's language is the label's or button's `language`; its script is the character's own.
- Where no fallback has a character and both the font and the project allow it
  (`ui.system_font_fallback` in [project.json](project-format.md)), it comes from a font
  installed on the machine: the one CoreText (macOS, iOS), DirectWrite (Windows), fontconfig
  (Linux) or the system font list (Android) picks for it. Other machines may lack it, and web
  exports have none, so `ui.layout` and `text.measure` count such characters in
  `system_glyphs`. Characters no font has draw as the first font's missing-glyph box and are
  counted in `missing_glyphs`.
- Lines are as tall as the tallest font drawn in them.
- Glyph images are made the first time they are drawn, for each font, size and outline (once
  per glyph with a distance field), and packed into atlas textures.
- A font that doesn't load is reported by `ui.layout` and `scene validate`, and the label draws
  with the built-in font.
- Fonts reload when their files change, as every asset does.

## XR

Virtual and augmented reality
([`slash/xr/xr.hpp`](../../engine/xr/include/slash/xr/xr.hpp)). An `XROrigin3D` is where the
player's play space is in the world; the XR nodes under it are placed in its space by the poses
of the trackers they follow, each tick, by the `xr` system (priority -850, after input and the
gui). Trackers are kept up to date by an XR interface: sessions use the test headset, a head
(`head`) and two hand controllers (`left_hand`, `right_hand`, each with the poses `default`,
`aim`, `grip` and `palm`) that [`xr.set`](commands.md#xrset) moves
and presses; it starts when project.json's [`xr.openxr.enabled`](project-format.md#xr) is set.

| Component | Fields | Meaning |
| --- | --- | --- |
| `XROrigin3D` | `world_scale` (`1`), `current` (`false`) | The play space. The current one is the first with `current` set, else the first; `world_scale` is world units per meter of the room, so 2 makes the player a giant |
| `XRCamera3D` | none | The headset: with a `Camera3D` on the same entity, it follows the `head` tracker's `default` pose |
| `XRController3D` | `tracker` (`""`), `pose` (`"default"`), `show_when_tracked` (`false`) | A hand controller: follows the pose and sends its tracker's inputs as events |
| `XRAnchor3D` | the same | Something the headset found in the room, such as a table |
| `XRFace3D` | `face_tracker` (`"/user/face_tracker"`), `target` (`""`) | Drives the blend shapes of a face from a face tracker; see [Face tracking](#face-tracking) |

A node's `Transform3D` becomes the pose's transform with its position times the world scale, then
the reference frame `center_on_hmd` set applied. A pose that loses tracking leaves its nodes where
they were; `show_when_tracked` hides them until it comes back. Each node gets its tracker's
signals as world events with its ID:

| Event | Data | When |
| --- | --- | --- |
| `tracking_changed` | `tracking` | The pose is found or lost |
| `button_pressed`, `button_released` | `name` | A button input turns on or off (a new input that is off is a release) |
| `input_float_changed` | `name`, `value` | A trigger or grip's value changes |
| `input_vector2_changed` | `name`, `value` (`[x, y]`) | A thumbstick moves |
| `profile_changed` | `role` | The controller's interaction profile changes |

The server's own events have no entity: `interface_added` and `interface_removed` (`interface`),
`tracker_added`, `tracker_updated` and `tracker_removed` (`tracker`, `type`) and
`reference_frame_changed`. Gameplay code reads inputs: `xr::is_button_pressed`, `get_float` and
`get_vector2` convert between buttons (1 or 0), triggers and thumbsticks (a trigger is `[value,
0]`), and `xr::trigger_haptic_pulse` shakes a controller. `xr.state` lists configuration warnings:
XR nodes that aren't children of an `XROrigin3D`, nodes with no tracker or pose, an `XRCamera3D`
without a `Camera3D` and an `XROrigin3D` without an `XRCamera3D` child.

A headset draws a view for each eye: `xr::views` returns each
one's place (the head's pose with the eye half the distance between the
eyes to its side, its position times the world scale, under the reference frame and the origin) and
its field of view as the tangents of its four edges, which `render::frustum` makes a projection of
with the current camera's `near` and `far`. The test headset's eyes see 50 degrees out, 40 in and 45
up and down, 0.064 m apart, in 1024 by 1024 images; `xr.set`'s `ipd` and `render_target_size` change
them, and `view_configuration` `"mono"` gives one view at the head.
[`frame.capture`](commands.md#framecapture)'s `xr_view` draws one.

### Face tracking

A face tracker (type `face`) holds a weight for each of the 143 face shapes of the Unified
Expressions standard
([`slash/xr/face.hpp`](../../engine/xr/include/slash/xr/face.hpp)). An `XRFace3D` follows the
tracker its `face_tracker` names and, each tick, sets the [blend shapes](#blend-shapes) of the
`Model3D` on its `target` (an entity ID, else its own entity) that stand for face shapes:

- A blend shape stands for a face shape when its name, in any case and with underscores ignored,
  is the shape's name in Unified Expressions (`JawOpen`), Apple ARKit (`jawOpen`,
  `eyeBlinkLeft`), SRanipal or Meta's standard (`xr::face_shape_named`).
- A blended shape (such as `MouthSmile`, made of both sides' corner pulls and slants) is left
  out when the mesh has all its parts, so the face isn't moved twice.
- The modifier writes `Model3D.blend_shapes`, so it can be saved, read with `entity.get`
  and animated over.

The test headset adds a face tracker when [`xr.set`](commands.md#xrset) names one with `type`
`"face"` and its `blend_shapes`. Recordings come in as animations through
[`animation.import_face_capture`](commands.md#animationimport_face_capture). Both fill in the
shapes those given imply, which is SlashEngine's own: each part of a given blended shape takes
its value (ARKit records `mouthSmileLeft`, not the corner pull and slant it is made of), then
each blended shape whose parts are all known takes their mean.
[examples/face-capture](../../examples/face-capture/) smiles live and plays a recording.

### OpenXR

Games with [`xr.openxr.enabled`](project-format.md#xr) run on the headset's own OpenXR runtime
([`slash/xr/openxr.hpp`](../../engine/xr/include/slash/xr/openxr.hpp)),
through the Khronos loader (Apache 2.0), which finds the active runtime or the one
`XR_RUNTIME_JSON` names (or `xr::set_openxr_runtime` and slash-cli's `--openxr-runtime`, which
also hold in elevated processes on Windows, where the loader ignores the variable); sessions switch to it with `xr.set`'s `interface` `"openxr"`. It
asks for OpenXR 1.1, then 1.0, and the runtime's form factor and
view configuration, starts the session when the runtime says it is ready and ends it when the
runtime says it is stopping, and waits for a frame each tick. The play space is the reference
space `reference_space` names; `local_floor` on a runtime without it is the stage's floor under
`local`. The default action map (`xr::default_action_map`: the
actions `trigger`, `grip`, `primary`, `ax_button`, `haptic` and the rest, bound for the simple,
Vive, Windows Mixed Reality, Touch, Pico 4, Index, HP Reverb, Odyssey, Vive Cosmos, Vive Focus 3
and Huawei controllers, each vendor's profile only where the runtime has its extension) reaches
the `left_hand` and `right_hand` trackers, each with the profile the runtime says the hand is
holding; their `aim`, `grip` and `palm` poses, the head's pose and each eye's view come from the
runtime. The session's states are the interface's events, with `interface` `"OpenXR"`:
`session_begun`, `session_synchronized`, `session_visible`, `session_focussed`,
`session_stopping`, `session_loss_pending`, `instance_exiting`, `pose_recentered` and
`play_area_changed`. `xr.state` reports the runtime, its version and the session's state.

A windowed game draws into the headset: `xr::prepare_openxr_device` makes the instance with the
graphics extension of the game's [`rendering.driver`](project-format.md) (`XR_KHR_vulkan_enable2`,
`XR_KHR_D3D12_enable` on Windows, `XR_KHR_metal_enable` on macOS, or `XR_KHR_opengl_enable` for
`opengl`, with `XR_MNDX_egl_enable` for EGL contexts on Linux; `auto` is Direct3D 12 on Windows,
Metal on macOS and Vulkan elsewhere), and the render device is made the way the runtime asks: on
Vulkan the runtime makes the instance and the device and names the GPU, on Direct3D 12 it names the
adapter and on Metal the `MTLDevice`, through hooks a small patch adds to SDL
(`cmake/patches/sdl-openxr.cmake`), and on OpenGL the session takes the context SDL made, on WGL,
GLX or EGL. A Metal session takes the device's command queue, and its swapchains are `MTLTexture`s.
The session then makes a swapchain for each view at the runtime's recommended size, in the first
8-bit RGBA format the runtime lists, sRGB first. Each drawn frame, `xr::begin_openxr_frame` waits
for the runtime's frame and acquires the images, the game draws each eye into a render target of
that size from the eye's place (`scene3d::eye_view`), and `xr::end_openxr_frame` copies them into
the images and ends the frame with a projection layer of the views. The window still shows the
current camera. A game with no window, or a session, makes a headless session instead, which needs a
runtime with `XR_MND_headless` and submits frames with no layers; a runtime that can do neither says
so. `xr.state`'s `openxr` says which driver it draws with (`graphics`).
[examples/openxr-runtime](../../examples/openxr-runtime/) runs a session on the engine's stand-in
runtime.

On Android (Meta Quest, Pico, Android XR and other standalone headsets) the loader is the same
Khronos loader, built into the game: it is given
the app's Java VM and activity (`xrInitializeLoaderKHR`, then `XR_KHR_android_create_instance`)
and asks the system's runtime broker for the active runtime. The game draws with Vulkan
(`XR_KHR_vulkan_enable2`), or with `XR_KHR_opengl_es_enable` on the `opengl_es` driver's EGL
context. An export of a game that enables XR adds to the
manifest: the `org.khronos.openxr.permission.OPENXR` and `OPENXR_SYSTEM` permissions, the queries
for the runtime broker and the runtime's and API layers' services, the
`android.hardware.vr.headtracking` feature, and the `org.khronos.openxr.intent.category.IMMERSIVE_HMD`
and `com.oculus.intent.category.VR` categories that start the game in the headset. The web and
iOS have no loader yet. Headless, a game starts no headset, but looks for the runtime and
reports it in its summary's `xr` (`runtime`, and the `error` when none is found), which an
export's `--test` shows.

## Video

`Video` plays AV1: its `stream` is an IVF file of AV1 video (what
`ffmpeg -c:v libaom-av1` or SVT-AV1 write as `.ivf`), or a WebM or Matroska file (`.webm`,
`.mkv`) whose first AV1 track is the picture, which dav1d decodes, the same pixels on every
machine, and turns into RGBA with integer math by the color matrix and range its sequence header
gives (BT.709 when it gives none). The `video` system (priority 1140) plays each player:
`autoplay` starts it on the first tick it sees, the tick it starts shows the frame it starts at,
and each tick after moves `stream_position` on by the tick's time times `speed_scale`. At the
end it starts again with `loop`, or stops with `playing` false at the video's length and emits
`finished`. Stopped or paused, it shows the frame at `stream_position`, so setting the position
seeks; decoding goes on from the frame before, or from the key frame before when it seeks.

```json
"intro": {"components": {
  "Widget": {"anchor_right": 1, "anchor_bottom": 1},
  "Video": {"stream": "video/intro.ivf", "autoplay": true, "expand": true}
}}
```

The player is a control: it draws its frame in its rect, at the video's size (its minimum size)
or stretched to the rect with `expand`. Anything else that names a texture can show the frame
too: the texture path `video:<id>` is the frame the player with that ID shows, so a `Sprite2D`
or a material's texture can be a screen in the world. Nothing draws before the first frame is
decoded. A stream that doesn't load is a `ui.layout` problem at `/components/Video/stream`,
which `scene validate` reports.

Frames must be key frames or follow one: a file whose first frame isn't a key frame doesn't
load. The video system's players, their decoders and frames show in `perf.stats`'s memory as
`video`.

### Sound in videos

A WebM or Matroska file's audio track plays with its picture: the `audio` system starts the
track `audio_track` names on the player's `bus` at `volume_db` and at `stream_position`, pitched
by `speed_scale`, holds it while the player is paused or stopped and starts it again where the
player seeks or loops, so the sound stays within a tenth of a second of the picture.
`audio.state` lists it among the players with kind `Video`, and a track that can't be played is
its `error` there. Blocks may be laced (Xiph, EBML or fixed) and clusters of unknown size, as
live recordings write them.

Opus tracks (`A_OPUS`), which WebM files and most encoders use, play through libopus: its
`OpusHead` (the track's `CodecPrivate`) sets up the decoder, with its output gain and channel
mapping, and the pre-skip at the start and the last block's `DiscardPadding` at the end are
left out, so the sound is as long as what was encoded. Opus always decodes at 48 kHz. libopus is
built as fixed point, so a file's sound is the same samples on every platform. Tracks of
uncompressed PCM play too: `A_PCM/INT/LIT` (8, 16, 24 or 32 bits) and `A_PCM/FLOAT/IEEE` (32 or
64 bits), in `.mkv` files, since WebM allows only Opus and Vorbis. More than two channels are
mixed down to two as ITU-R BS.775 does, from Opus's surround layouts (Vorbis's order of
speakers) and WAV's alike. Vorbis tracks don't play. To make a file from a video and a WAV:

```bash
ffmpeg -i intro.ivf -i intro.wav -c:v copy -c:a libopus -b:a 128k intro.webm
ffmpeg -i intro.ivf -i intro.wav -c:v copy -c:a pcm_s16le intro.mkv
```

The engine also writes AV1 itself, for tests and placeholders: `video::encode_ivf` and
`video::encode_frame` code every frame as a key frame, losslessly, each block drawn from
palettes of up to 8 colors per plane (AV1's screen content tools), so flat art and screen
recordings come out exactly and busier blocks are reduced to 8 colors. Frames must be a multiple
of 8 pixels wide and high, up to 4096x2304. `video::encode_opus` encodes 48 kHz sound of one to
eight channels as Opus, the same bytes everywhere, and `video::encode_matroska` writes frames
with PCM or Opus tracks (a file whose sound is all Opus is WebM).

The tools and tests code lossy video with libaom (`video::encode_lossy` in
`slash/video/lossy_encoder.hpp`, the `slash::video_encoder` library; games never link it), as
aomenc's good quality mode with `--end-usage=q`: frames of any size become 8-bit 4:2:0 at limited
range in BT.709, a key frame comes every `kf_interval` frames (0 for the first only) and the
frames between are predicted from those before, at a quantizer of `cq_level` (0 to 63, default
32) and a speed of `cpu_used` (0 to 9, default 6). Each temporal unit shows one frame, so the
player seeks to any of them. libaom runs as generic C on one thread, but decides with floating
point and the C library's math, so its bytes can differ a little between machines; dav1d shows
the same pixels for the same bytes. The [`video.encode`](commands.md#videoencode) command codes image files
this way, so frames captured with `frame.capture` become a clip.

## Audio

An `SoundPlayer` plays a sound the
same wherever its entity is; an `SoundPlayer2D` plays at its entity's `Transform2D`, heard
from the current `Listener2D`, and an [`SoundPlayer3D`](#3d-sound) at its
`Transform3D`, heard from the current `Listener3D` or camera. Each plays through a bus of
the project's [bus layout](#bus-layouts), and every bus mixes into Master, which is what plays.
[examples/audio](../../examples/audio/) has music, footsteps and both kinds of bus change,
[examples/audio-3d](../../examples/audio-3d/) a car passing a listener and a cave's reverb, and
[examples/surround-sound](../../examples/surround-sound/) a bee flying round a listener in 7.1.

```json
"music": {
  "components": {
    "SoundPlayer": {"autoplay": true, "bus": "Music", "stream": "audio/theme.ogg"}
  }
}
```

- Sound files load as assets and reload when they change: `.wav` files (8, 16, 24 or 32-bit
  integer or 32-bit float samples, mono or stereo) decode when loaded,
  and `.ogg` (Vorbis) and `.mp3` files decode as they play. More than two channels mix down to
  two.
- Each tick, after every other system, the `audio` system (priority 1200) starts and stops
  players, then mixes the tick's share of frames at the project's `audio.mix_rate` (735 frames
  a tick at 60 ticks a second and 44100 Hz). Mixing follows the ticks rather than the sound
  card, so the same ticks always make the same sound, and headless runs mix too.
- `autoplay` plays when the player is first seen and `playing` plays or stops when
  it changes; [`audio.play`](commands.md#audioplay) and `audio.stop` (and `audio::play` and
  `audio::stop` in C++) do so at the next tick. Playing again restarts the sound, or with
  `max_polyphony` over 1, adds a voice and stops the oldest past the limit. Music, generators,
  polyphonic streams and microphones are monophonic: playing again always starts them over. A
  new `stream` stops the old one.
- When a player's last sound ends, it sets `playing` to false and emits a `finished` event with
  `{"component": "SoundPlayer"}` (or `SoundPlayer2D`, `SoundPlayer3D`) as its
  data. Music also emits
  a [`clip_changed`](#clip-changes) event for each clip it starts.
- An `SoundPlayer2D` fades and pans: its volume is times (1 - distance / `max_distance`) ^
  `attenuation`, and it pans by its offset from the listener over the viewport's width, times
  `panning_strength` and half of `audio.panning_strength_2d`.
- Volume changes ramp over one mix step of 512 frames, and a stopped sound fades out over one,
  so neither clicks. Sound starts 64 frames late, a lookahead for those fades.
- The voices are not saved: scenes, snapshots, undo and dry runs keep only the components'
  fields. Plays and stops a failed command or dry run asked for are dropped, as are its bus
  changes.

### Buses by area

A 2D player inside an `Zone2D` with `bus_override` plays through the area's `audio_bus_name` instead
of its own `bus`, when the area's `collision_layer` shares a bit with the player's `zone_mask`. The
audio system checks each tick, after physics, at the player's position, so a sound moves to the
cave's reverb bus as it walks in and back as it walks out, fading out of the bus it left over one
mix step. With several such areas, the first by ID wins.
`audio.state` shows the bus each player plays through. Reverb bus overrides belong to [3D
areas](#3d-sound).

```json
"cave": {
  "components": {
    "Zone2D": {"audio_bus_name": "Cave", "audio_bus_override": true},
    "Collider2D": {"size": [200, 120]},
    "Transform2D": {"position": [400, 180]}
  }
}
```

### 3D sound

An `SoundPlayer3D` plays at its entity's `Transform3D`, heard from the current
`Listener3D`, in stereo or
[surround](#surround-sound). Distances are meters.

```json
"engine": {
  "components": {
    "SoundPlayer3D": {"autoplay": true, "bus": "Sfx", "doppler_tracking": "physics_step", "max_distance": 60, "stream": "audio/engine.wav", "unit_size": 4},
    "Transform3D": {"position": [0, 0.5, -20]}
  }
}
```

| Component | Field | Type | Default | Meaning |
| --- | --- | --- | --- | --- |
| `SoundPlayer3D` | `stream`, `volume_db`, `pitch_scale`, `playing`, `autoplay`, `stream_paused`, `max_polyphony`, `bus`, `parameters` | | | As `SoundPlayer`'s |
| | `attenuation_model` | `std::string` | `"inverse_distance"` | How it fades with distance: `inverse_distance` (as 1 / distance), `inverse_square_distance`, `logarithmic` (20 dB each time the distance is multiplied by e) or `disabled` |
| | `unit_size` | `float` | `10` | Meters from the listener at which it plays at `volume_db`; larger carries farther |
| | `max_db` | `float` | `3` | The loudest it gets close up, -24 to 6 dB |
| | `max_distance` | `float` | `0` | Meters from the listener beyond which it is silent, fading to it linearly; 0 for no limit |
| | `panning_strength` | `float` | `1` | Times the project's `audio.panning_strength_3d`; 0 for no panning |
| | `zone_mask` | `int` | `1` | `Zone3D` layers, as bits, whose bus and reverb bus take it while it is inside one; 0 ignores areas |
| | `emission_angle_enabled` | `bool` | `false` | Muffle it for a listener outside a cone down the entity's -z |
| | `emission_angle_degrees` | `float` | `45` | The cone's half angle, 0.1 to 90 |
| | `emission_angle_filter_attenuation_db` | `float` | `-12` | How much the high shelf takes off outside the cone, -80 to 0 dB |
| | `attenuation_filter_cutoff_hz` | `float` | `5000` | Where the high shelf that muffles it starts, 1 to 20500 Hz |
| | `attenuation_filter_db` | `float` | `-24` | How much the high shelf takes off as distance silences it, -80 to 0 dB |
| | `doppler_tracking` | `std::string` | `"disabled"` | `idle_step` or `physics_step`: measure how fast it moves, for the Doppler effect |
| | `occlusion_enabled` | `bool` | `false` | Make it quieter and muffled while a physics body is between it and the listener |
| | `occlusion_mask` | `int` | `1` | Physics layers, as bits, whose bodies block it |
| | `occlusion_volume_db` | `float` | `-6` | How much quieter it is while blocked, -80 to 0 dB |
| | `occlusion_filter_db` | `float` | `-18` | How much more the high shelf takes off while blocked, -80 to 0 dB |
| | `occlusion_fade_seconds` | `float` | `0.1` | Seconds it takes to go from clear to blocked or back; 0 at once |
| `Listener3D` | `current` | `bool` | `false` | Hear 3D sounds from this entity's `Transform3D`, facing its -z |
| | `doppler_tracking` | `std::string` | `"disabled"` | As the player's, for the listener's own speed |

- The listener is the first `Listener3D` by ID with `current` set, else the first one by
  ID, else the current `Camera3D`, whose
  `doppler_tracking` counts as a listener's. With neither, 3D sounds are silent.
- Each tick, after physics, the audio system places every 3D player each frame. Its volume is
  `volume_db` faded by the attenuation model at its distance, at most `max_db`, then times (1 -
  distance / `max_distance`) when that is set. Each side gets the square root of (1 -+ *s* cos *a*)
  / 2 of that, where *a* is the angle from the listener's right to the sound, height left out, and
  *s* grows with `panning_strength` times `audio.panning_strength_3d`. In surround it pans over
  every speaker instead, by Spcap.
- As distance fades it, a high shelf above `attenuation_filter_cutoff_hz` takes off the faded
  share of `attenuation_filter_db`, so far sounds are muffled, and with an emission angle
  `emission_angle_filter_attenuation_db` more while the listener is outside the cone. That is the
  shelf's gain;, whose filter squares it, the highest frequencies lose twice as many decibels.
- Past `max_distance` it keeps playing, unheard, and its filter and pitch stay as they were.
- With `doppler_tracking`, the player's speed is measured over its last four moves within a
  fifth of a second (counting ticks in both modes), less the
  listener's when it tracks too. The pitch is `pitch_scale` times 343 / (343 + *v*), where *v* is
  that speed along the line from the listener, positive going away, so it rises as the sound
  comes and falls as it goes, within 1/8 and 8.
- With `occlusion_enabled`, each tick a ray from the listener to the player looks for a body
  on a layer in `occlusion_mask`, leaving out the player's and listener's own bodies and their
  parents'. While one blocks it, the player is `occlusion_volume_db` quieter and its high shelf
  takes off `occlusion_filter_db` more; it moves between clear and blocked linearly over
  `occlusion_fade_seconds`, so a sound passing behind a pillar dips smoothly.
- `audio.state` shows a 3D player's `pitch_scale` with Doppler, its `filter_db`, any `sends` and,
  while something blocks it, its `occlusion` from 0 to 1.

A 3D player inside an `Zone3D` that overrides the bus or has a reverb bus, and whose
`collision_layer` shares a bit with its `zone_mask`, follows the first such area by ID:

- With `bus_override`, it plays through the area's `audio_bus_name`.
- With `reverb_bus_enabled`, it also sends `reverb_bus_amount` of itself to `reverb_bus_name`.
  `reverb_bus_uniformity` blends that send from the sound's direction toward the area's nearest
  point to the listener, so a room's echo surrounds a listener inside it.
- An area with a reverb bus and no bus override plays the sound on the reverb bus alone, and an
  area with uniformity whose nearest point is farther from the listener than a player's
  `max_distance` silences it. A bus the layout doesn't have is Master.

```json
"cave": {
  "components": {
    "Zone3D": {"audio_bus_name": "Cave", "audio_bus_override": true, "reverb_bus_amount": 0.6, "reverb_bus_enabled": true, "reverb_bus_name": "Echo"},
    "Collider3D": {"size": [12, 6, 12]},
    "Transform3D": {"position": [0, 3, -30]}
  }
}
```

### Surround sound

Sound mixes for the speakers of the project's `audio.speaker_mode`: `stereo`, `surround_31`,
`surround_51` or `surround_71`. Its default, `auto`, is the output device's (5.1 for six
channels, 7.1 for eight or more, stereo otherwise), and stereo where nothing plays the sound, as
in headless runs and sessions. SDL folds a mix for more speakers than the device has, so a 7.1
game plays on headphones too. [examples/surround-sound](../../examples/surround-sound/) has a bee
flying round the listener.

```json
"audio": {"speaker_mode": "surround_71"}
```

- Each bus mixes a buffer per speaker pair: front left and right, then center and LFE (3.1 and
  up), rear left and right (5.1 and up) and side left and right (7.1). Each pair runs its own
  copy of the bus's [effects](#effects), and a compressor's `sidechain` listens to the same pair
  of its bus. Capture, record and spectrum effects that `audio.*` commands read are the front
  pair's.
- An `SoundPlayer`'s `mix_target` picks its speakers: the front pair, every speaker or the
  center and LFE, at its `volume_db`. The LFE follows `volume_db`, as a 3D player's does.
- An `SoundPlayer2D` plays on the front pair alone.
- An `SoundPlayer3D` pans over the speakers by Spcap (speaker-placement correction
  amplitude panning): each speaker's gain is 0.5 (1 + cos *a*) ^ *t*, where *a* is the angle
  from the speaker to the sound, height included, over how many speakers face the same way,
  scaled so the gains keep the sound's power. The tightness *t* is twice `panning_strength`
  times `audio.panning_strength_3d`, so 1 by default; the speakers face 45 degrees off ahead and
  behind, straight ahead (center) and to each side. The LFE gets all of it, faded with distance
  as every speaker is. An `Zone3D`'s reverb with uniformity spreads over every speaker alike.
- `audio.state` adds `speaker_mode` and each player's `speakers`, and
  [`audio.capture`](commands.md#audiocapture) each speaker's level and `.wav` files with a
  channel for each speaker.

### Bus layouts

A `.bus_layout.json` file, named by `audio.bus_layout` in [project.json](project-format.md),
lists the buses. With none, there is one Master bus.

```json
{
  "buses": [
    {"name": "Master"},
    {"effects": [{"room_size": 0.6, "type": "reverb", "wet": 0.3}], "name": "Music", "volume_db": -6},
    {"name": "Footsteps", "send": "Sfx"},
    {"effects": [{"ceiling_db": -1, "type": "hard_limiter"}], "name": "Sfx"}
  ],
  "format": 1
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `name` | | What players and sends call it; the first bus is `Master` and names are unique |
| `volume_db` | `0` | Gain in dB after its effects, -80 to 24 |
| `mute` | `false` | Silences it |
| `solo` | `false` | While any bus is solo, only solo buses and the buses they send to play |
| `bypass_effects` | `false` | Skips its effects |
| `send` | `"Master"` | The bus it mixes into, which must come before it in the list; Master sends nowhere |
| `effects` | `[]` | Up to 16 effects it runs in order on what was mixed into it |

- At most 64 buses. A bus goes quiet (and its effects stop) after two seconds under -60 dB with
  nothing playing into it, so a reverb's tail still plays out.
- The layout reloads when its file changes, which starts the buses over. A layout that doesn't
  load is logged, and the last one keeps playing.
- [`audio.set_bus`](commands.md#audioset_bus) changes a bus's volume, switches and effects'
  `enabled` while the game runs; the file stays as it is.

### Effects

Each effect is a `type` and its settings, plus `enabled` (default
`true`). Settings left out take the defaults listed here; `slash-cli schema bus_layout`
gives each one's range and meaning.

| Type | What it does | Settings and defaults |
| --- | --- | --- |
| `amplify` | changes the volume | `volume_db` 0 |
| `low_pass_filter` | cuts frequencies above the cutoff | `cutoff_hz` 2000, `resonance` 0.5, `db` 6 (6, 12, 18 or 24 dB per octave) |
| `high_pass_filter` | cuts frequencies below the cutoff | as `low_pass_filter` |
| `band_pass_filter` | keeps frequencies near the cutoff | as `low_pass_filter` |
| `notch_filter` | cuts frequencies near the cutoff | as `low_pass_filter` |
| `band_limit_filter` | keeps a band from the cutoff | as `low_pass_filter` |
| `low_shelf_filter`, `high_shelf_filter` | scale frequencies below or above the cutoff | as `low_pass_filter`, and `gain` 1 |
| `eq6`, `eq10`, `eq21` | 6, 10 or 21 bands | `band_db`: dB by band frequency, e.g. `{"1000_hz": -3}`; bands left out are 0 |
| `delay` | two echoes and repeating feedback | `dry` 1, `tap1_active` true, `tap1_delay_ms` 250, `tap1_level_db` -6, `tap1_pan` 0.2, `tap2_active` true, `tap2_delay_ms` 500, `tap2_level_db` -12, `tap2_pan` -0.4, `feedback_active` false, `feedback_delay_ms` 340, `feedback_level_db` -6, `feedback_lowpass` 16000 |
| `reverb` | the sound of a room | `predelay_msec` 150, `predelay_feedback` 0.4, `room_size` 0.8, `damping` 0.5, `spread` 1, `hipass` 0, `dry` 1, `wet` 0.5 |
| `chorus` | delayed, wavering copies | `voice_count` 2, `dry` 1, `wet` 0.5, `voices`: up to 4 of `{delay_ms, rate_hz, depth_ms, level_db, cutoff_hz, pan}`, with defaults for the first two |
| `phaser` | notches that sweep | `range_min_hz` 440, `range_max_hz` 1600, `rate_hz` 0.5, `feedback` 0.7, `depth` 1 |
| `distortion` | clips or shapes the waveform | `mode` `"clip"` (`clip`, `atan`, `lofi`, `overdrive`, `waveshape`), `pre_gain` 0, `keep_hf_hz` 16000, `drive` 0, `post_gain` 0 |
| `compressor` | turns loud sound down | `threshold` 0, `ratio` 4, `gain` 0, `attack_us` 20, `release_ms` 250, `mix` 1, `sidechain`: a bus whose level drives it instead |
| `hard_limiter` | keeps the sound under a ceiling | `ceiling_db` -0.3, `pre_gain_db` 0, `release` 0.1 |
| `panner` | moves the sound left or right | `pan` 0 |
| `stereo_enhance` | widens or narrows the stereo image | `pan_pullout` 1, `time_pullout_ms` 0, `surround` 0 |
| `pitch_shift` | changes the pitch and keeps the speed | `pitch_scale` 1 (0.01 to 16), `oversampling` 4 (4 to 32), `fft_size` 2048 (256, 512, 1024, 2048 or 4096) |
| `spectrum_analyzer` | measures frequencies, for [`audio.spectrum`](commands.md#audiospectrum) | `buffer_length` 2, `fft_size` 1024 |
| `capture` | holds what passes for game code to take | `buffer_length` 0.1 (seconds, 0.01 to 10) |
| `record` | records what passes, for [`audio.record`](commands.md#audiorecord) | `format` `"16_bits"` (`8_bits` or `16_bits`) |

A misspelled type is an error naming the closest one, and the type a slot names says which
settings it takes.

- `pitch_shift` is Stephan Bernsee's phase vocoder (`smbPitchShift`, under the Wide Open
  License): each FFT window of `fft_size` frames is analyzed at `oversampling` overlapping
  steps, so it adds `fft_size` frames of latency. At a `pitch_scale` of 1 it passes the sound
  through.
- `spectrum_analyzer`, `capture` and `record` pass the sound through unchanged. In C++,
  `audio::spectrum_analyzer`, `audio::capture_effect` and `audio::record_effect` give a slot's
  running effect, with `magnitude_for_frequency_range`, `get_buffer`,
  `frames_available`, `set_recording_active` and `recording` (a `Sound` to play). The spectrum
  analyzer answers from its newest window of `fft_size` * 2 frames; it keeps `buffer_length`
  seconds of them but reads only the newest. Capture and record keep running while their bus
  is silent, so time has no gaps; the spectrum analyzer pauses with its bus. A recording's IMA
  ADPCM and QOA formats aren't offered: it stays in memory as samples.
- `audio.state` shows a capture's `frames_available` (and `discarded_frames`, when its buffer
  filled) and whether a record effect is `recording`, with the `seconds` it holds.

### Audio streams

A `.audio.json` file is one of eight kinds of stream: a sound with its import
settings, an `AudioStreamRandomizer` (one of several streams each time it plays), an
`AudioStreamPlaylist` (streams in turn), an `AudioStreamSynchronized` (streams together, as
layers), an `AudioStreamInteractive` ([music in clips](#interactive-music) that switch as the
game asks), an `AudioStreamGenerator` or an `AudioStreamPolyphonic`
([sound a game makes as it runs](#generators-and-polyphonic-streams)), or an
`AudioStreamMicrophone` ([what the microphone records](#microphone)). A player's `stream` can
name one, as can another file's streams and clips (except a microphone).
[examples/interactive-music](../../examples/interactive-music/) plays the music kinds,
[examples/generated-audio](../../examples/generated-audio/) generators and polyphonic streams and
[examples/microphone](../../examples/microphone/) a microphone.

```json
{"format": 1, "loop": true, "loop_offset": 4, "source": "music/theme.ogg"}
{"format": 1, "random_pitch": 1.1, "streams": [{"stream": "sfx/step1.wav"}, {"stream": "sfx/step2.wav"}]}
{"format": 1, "fade_time": 0.5, "playlist": [{"stream": "music/a.ogg"}, {"stream": "music/b.ogg"}]}
{"format": 1, "synchronized": [{"stream": "music/drums.ogg"}, {"stream": "music/strings.ogg", "volume_db": -80}]}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `format` | | Must be 1 |
| `source` | | The `.wav`, `.ogg` or `.mp3` file, for a sound |
| `load_mode` | `"auto"` | How the sound loads: `auto` streams files larger than 256 KiB or longer than 10 s from disk, `memory` keeps the whole sound in RAM, and `stream` always reads it from disk as it plays. Custom asset sources without a stream `open` hook fall back to whole-file memory loading even for `"stream"`, while direct stream opening returns an error |
| `loop_mode` | `"disabled"` | `.wav`: `disabled`, `forward`, `pingpong` or `backward` between `loop_begin` and `loop_end` |
| `loop_begin`, `loop_end` | `0`, `-1` | `.wav`: the frames the loop starts and ends at; -1 is the end of the sound |
| `loop` | `false` | `.ogg` and `.mp3`: play again from `loop_offset` seconds at the end |
| `loop_offset` | `0` | `.ogg` and `.mp3`: seconds into the sound a loop goes back to |
| `bpm` | `0` | Beats per minute, which playlists and interactive music time by; an `.ogg` or `.mp3` with `beat_count` too loops after that many beats instead of at the end |
| `beat_count` | `0` | Its length in beats at `bpm`, for loops, playlists and transitions |
| `bar_beats` | `4` | Beats in a bar, 2 to 32, for `next_bar` transitions |
| `streams` | | A randomizer's streams, each `{"stream": path, "weight": 1}` |
| `playback_mode` | `"random_no_repeats"` | How a randomizer picks: `random_no_repeats`, `random` or `sequential` |
| `random_pitch` | `1` | A randomizer's pitch scale varies up to this many times higher or lower |
| `random_volume_offset_db` | `0` | A randomizer's volume varies up to this many dB louder or quieter |
| `playlist` | | A playlist's streams, at most 64, each `{"stream": path}`, played in turn |
| `shuffle` | `false` | A playlist plays in a new random order each time round |
| `loop` | `true` | A playlist starts over after its last stream |
| `fade_time` | `0.3` | Seconds a playlist's stream fades out over the start of the next |
| `synchronized` | | A synchronized stream's layers, at most 32, each `{"stream": path, "volume_db": 0}` |
| `clips`, `initial_clip`, `transitions` | | [Interactive music](#interactive-music) |
| `generator`, `polyphonic` | | [Generators and polyphonic streams](#generators-and-polyphonic-streams) |

- A file is one kind, named by the field it has: `source`, `streams`, `playlist`,
  `synchronized`, `clips`, `generator` or `polyphonic`. It takes only that kind's fields; `bpm`,
  `beat_count` and `bar_beats` go with a sound or a playlist.
- A randomizer's choices, and a shuffled playlist's order, come from the player's entity ID and
  how many times it has played, so a scene makes the same picks every run.
- A playlist plays each stream for its `beat_count` beats at `bpm` if it has them, else to its
  end, then the next starts as that one fades out under it over `fade_time` seconds. It ignores
  the streams' own loops, and their pitch:, it mixes them at their own speed. Its length is the
  sum of theirs.
- A synchronized stream starts every layer at once and ends when the last does. Each layer
  plays at its `volume_db`, which a player's `stream_<index>_volume_db` parameter changes
  (index from 0), ramping over 128 frames.

### Interactive music

Interactive music is `clips`, one playing at a time, that a player's `switch_to_clip`
[parameter](#stream-parameters) switches between. `transitions` say when a switch happens and
how the clips fade, timed by the beats of the clip it leaves (its `bpm`, `beat_count` and
`bar_beats`, from its own `.audio.json` file).

```json
{
  "clips": [
    {"name": "explore", "stream": "music/explore.audio.json"},
    {"name": "combat", "stream": "music/combat.audio.json"},
    {"auto_advance": "enabled", "name": "victory", "next_clip": "explore", "stream": "music/victory.ogg"}
  ],
  "format": 1,
  "transitions": [
    {"fade_mode": "cross", "from": "explore", "from_time": "next_bar", "to": "combat"},
    {"from_time": "end", "to": "explore"}
  ]
}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `clips` | | At most 63, each `{"name", "stream", "auto_advance", "next_clip"}`; names are unique |
| `auto_advance` | `"disabled"` | At a clip's end: `disabled` (it ends), `enabled` (go on to `next_clip`) or `return_to_hold` (go back to the clip a `hold_previous` transition left) |
| `next_clip` | | The clip `enabled` goes on to, by name; another clip |
| `initial_clip` | the first | The clip it starts with |
| `transitions` | | Each `{"from", "to", ...}`; leave out `from` or `to` for any clip |
| `from_time` | `"next_beat"` | When it leaves: `immediate`, `next_beat`, `next_bar` or `end` (of the clip's beats, or its length) |
| `to_time` | `"start"` | Where the next clip starts: `start`, `same_position` (as far in as the last was) or `previous_position` (where it was last left) |
| `fade_mode` | `"automatic"` | `disabled`, `in` (the next fades in), `out` (the last fades out), `cross` (both), or `automatic`: `out` when the next starts at its start, else `cross` |
| `fade_beats` | `1` | Beats a fade takes, or seconds if the clip it leaves has no `bpm` |
| `filler_clip` | | A clip played once between the two, at full volume |
| `hold_previous` | `false` | Remember the clip it left, for a `return_to_hold` clip, the clip it goes to included |

- A switch takes the first transition that fits, in this order: from and to both named,
  then from named, then to named, then neither. With none, it waits for the next beat and fades
  the last clip out over one. A clip with no `bpm` switches at once for `next_beat` and
  `next_bar`.
- A clip that goes on by itself (`auto_advance`) always leaves at its end. Leaving at its
  `end` with no fade out, a clip that doesn't loop plays on past its beats to the end of its
  sound, under the next.
- Two transitions from and to the same clips, a `next_clip` without `"auto_advance":
  "enabled"`, and a name that is no clip are errors; a misspelled name gets a suggestion.
- A `hold_previous` transition straight into a `return_to_hold` clip goes back to the clip it
  left.

### Stream parameters

A player's `parameters` steer its stream as it plays.
They reach each new playback before it starts, and every playback when they change.

| Parameter | Stream | Meaning |
| --- | --- | --- |
| `switch_to_clip` | Interactive music | The clip to switch to, by name. It follows the music: the audio system writes back the clip the music plays or is heading to, so it reads the clip a sting will go on to while the sting plays |
| `stream_<index>_volume_db` | Synchronized | Layer `<index>`'s volume in dB, from 0 |

- Asking for the clip the music plays, or is heading to, changes nothing.
- [`audio.state`](commands.md#audiostate) names the clip each player's music is playing.

### Clip changes

Each time a player's music starts a clip, the player emits a `clip_changed` event, so gameplay code
can follow the music and agents can check it follows the game. Interactive music emits one for each
clip it starts, its first and a transition's filler included, and a playlist for each of its
streams. [`step`](commands.md#step) and [`run.until`](commands.md#rununtil) list the events of the
ticks they ran as `music`, and [`playtest.run`](commands.md#playtestrun) sums them up over its runs.

| Field | Meaning |
| --- | --- |
| `component` | `SoundPlayer`, `SoundPlayer2D` or `SoundPlayer3D` |
| `clip` | The clip's name, or the playlist stream's path; `""` once the music stops |
| `from` | The clip before it; left out as the music starts |
| `transition` | The index of the `transitions` entry the switch followed; left out with none |
| `filler` | `true` for a transition's `filler_clip` |
| `automatic` | `true` when it came by itself (`auto_advance`, a playlist moving on), not a switch asked for |
| `waited` | Seconds from the switch to the clip starting: the wait for its beat or bar, plus any filler; left out when it started at once |

```json
{"automatic":true,"clip":"explore","component":"SoundPlayer","from":"victory","transition":2,"waited":1.003}
```

Waits are measured in mixed frames, rounded to milliseconds. They can be a few milliseconds off
the beat, since a sound's position counts the frames it has read ahead and the mixer works in
steps of 512 frames; the same ticks always give the same waits.

### Generators and polyphonic streams

A `generator`, plays frames a game's code pushes as it runs: a synthesizer, speech from a
library, sound decoded from a network. A `polyphonic` stream, plays streams a game starts on it,
many at once on one player, each with its own volume and pitch.
[examples/generated-audio](../../examples/generated-audio/) has both.

```json
{"format": 1, "generator": {"buffer_length": 0.1, "mix_rate": 22050}}
{"format": 1, "polyphonic": {"polyphony": 16}}
```

| Field | Default | Meaning |
| --- | --- | --- |
| `generator.mix_rate_mode` | `"custom"` | The rate frames are pushed at: `output` (the project's `audio.mix_rate`), `input` (the rate microphone input is recorded at, which is the mix rate) or `custom` (`mix_rate`) |
| `generator.mix_rate` | `44100` | Frames per second pushed, 20 to 192000, with `custom` |
| `generator.buffer_length` | `0.5` | Seconds of frames it holds, 0.01 to 10; it holds the smallest power of two frames above that, less one |
| `polyphonic.polyphony` | `32` | Streams that can play at once, 1 to 128 |

- Gameplay code gets a player's playback with `audio::stream_playback(world, entity)`, and its
  `generator()` or `polyphonic()`. The playback exists from the tick after the player starts
  (the audio system starts voices after gameplay systems run) until its voice ends, so ask for
  it each tick.
- A generator's playback has `push_frame`, `push_buffer`, `can_push_buffer`,
  `frames_available`, `skips` and `clear_buffer`. Push each tick at least the frames the tick
  will mix (`mix_rate` / 60 at 60 ticks a second); a mix that runs out plays silence for the
  rest and counts a skip. Its frames are resampled to the mix rate as other sounds are, which
  delays them by 128 of its frames. It plays until stopped and has no length.
- A polyphonic playback has `play_stream` (a `Stream`, from seconds, volume in dB, pitch
  scale), `set_stream_volume`, `set_stream_pitch_scale`, `is_stream_playing` and `stop_stream`,
  with stream IDs (slot and count). A stream starts at the next mix, a stop fades it out
  over one mix step, and a new volume applies at the next mix. It plays until stopped, silent
  when no stream is going. Agents and `audio::play_stream` play a stream on one with
  [`audio.play`](commands.md#audioplay)'s `stream` at the next tick, starting the player if
  needed.
- [`audio.state`](commands.md#audiostate) shows a generator's free frames and skips, and the
  streams a polyphonic player has going.

### Microphone

A `microphone` stream, plays what the microphone records. It needs the project's
[`audio.input_enabled`](project-format.md), and plays only as a player's own `stream`, not inside
another `.audio.json` file or with `audio.play`'s `stream`. A game usually plays it on a muted bus
whose effects (a `record`, `capture` or `spectrum_analyzer`) hear the player without the speakers
playing them back. [examples/microphone](../../examples/microphone/) lights lanterns when the player
sings.

```json
{"format": 1, "microphone": {}}
```

- A playing microphone player turns input on, which opens the microphone (`audio::SdlInput` in
  games and `slash-cli run`); input turns off, and the microphone closes, when no microphone
  player plays and the game hasn't turned it on. Without `enable_input` the player stops at
  once and a warning is logged.
- Each tick, before the tick is mixed, the audio system pushes that tick's frames from the input
  into the server's input buffer, which holds one second at the mix rate. A microphone plays
  them once 50 ms is recorded; the mix runs up to a mix step ahead of the ticks,
  so the delay heard is a little under that.
- Gameplay code reads input too, with the server's calls: `set_input_active` (turns input
  on for the game; fails without `enable_input`), `input_frames_available`,
  `input_buffer_length_frames` and `input_frames(n)`, which returns the next `n` frames or none
  when fewer are waiting. Frames pushed in a tick are there for gameplay systems the next tick.
- Headless there is no microphone, so the input is silent.
  [`audio.input`](commands.md#audioinput) (`audio::set_input_stream` in C++) plays a sound into
  the input from the next tick in place of the microphone, so agents and tests can speak into a
  game; `audio::set_input_device` gives the world another `audio::InputDevice`.
- [`audio.state`](commands.md#audiostate) shows whether input is on, what feeds it and its peak
  over the last tick.
- On Android, opening the microphone asks the player for the `RECORD_AUDIO` permission and waits
  for the answer. Exports of a project with `enable_input` ask for the microphone on every
  platform that needs it: see [`audio.input_usage_description`](project-format.md).

### Sound graphs

A `graph` stream makes its sound as it plays, as Unreal's MetaSounds: nodes wired together, each
pin a number, the name of one of the graph's `inputs` or another node's name, whose output it
reads a frame at a time. A player's `parameters` set the inputs, at once on a new voice and at the
next mix on one playing. [examples/sound-graph](../../examples/sound-graph/) plays a laser whose
pitch a parameter sets.

```json
{"format": 1, "graph": {
  "inputs": {"pitch": 220},
  "nodes": {
    "tone": {"type": "saw", "frequency": "pitch"},
    "env": {"type": "envelope", "attack": 0.01, "release": 0.3, "duration": 0.4},
    "voice": {"type": "multiply", "inputs": ["tone", "env", 0.5]},
    "out": {"type": "low_pass", "input": "voice", "cutoff": 1200}},
  "output": "out", "length": 1}}
```

| Member | Default | Meaning |
| --- | --- | --- |
| `inputs` | `{}` | Up to 64 values by name, with their defaults |
| `nodes` | required | Up to 256 nodes by name, each with its `type` and pins |
| `output` | required | The node or input that plays on both sides, or `{"left": ..., "right": ...}` |
| `length` | `0` | Seconds it plays, up to 3600; 0 plays until it is stopped |

| Type | Pins (default) | Makes |
| --- | --- | --- |
| `sine`, `saw`, `square`, `triangle` | `frequency` (440), `amplitude` (1), `offset` (0), `phase` (0); `square` also `width` (0.5) | A wave at `frequency` Hz: `offset` plus `amplitude` times the wave, from `phase` (0 to 1) of a cycle. A saw rises from -1 to 1; a square is 1 for `width` of each cycle |
| `noise` | `amplitude` (1), `offset` (0); `seed` (0) | White noise from -1 to 1, the same each time for a seed and a player |
| `envelope` | `gate` (1), `attack` (0.01), `decay` (0.1), `sustain` (1), `release` (0.1); `duration` (-1) | From 0 to 1: while `gate` is above 0.5 it rises over `attack` seconds, falls to `sustain` over `decay` and holds; then it falls to 0 over `release`. A gate that opens again starts it over. `duration` closes the gate that many seconds in |
| `add`, `multiply` | `inputs` (required) | The sum or product of a list of pins |
| `low_pass`, `high_pass`, `band_pass` | `input` (0), `cutoff` (1000), `resonance` (0.707) | `input` filtered at `cutoff` Hz by a biquad whose Q is `resonance` |
| `delay` | `input` (0), `time` (0.25), `feedback` (0), `mix` (0.5); `max_time` (1) | `input` echoed `time` seconds later, up to `max_time` (at most 4), `feedback` of the echo fed back (-0.99 to 0.99), `mix` of the echo with `1 - mix` of the input |
| `wave` | `pitch` (1); `stream` (required), `loop` (false) | A `.wav`, `.ogg` or `.mp3` file played `pitch` times as fast, once or over and over, its channels mixed to one |

- Nodes run in the order their pins need: one whose pins read each other round is an error,
  naming the nodes in the circle. Filters, delays and waves take their pins' values once every 64
  frames; the rest every frame.
- A player's `pitch` plays the whole graph faster: oscillators, envelopes, sounds and its
  `length`.
- `scene validate` and loading check it: pins the type hasn't and names that are neither an
  input nor a node, each with "did you mean", an input and a node of the same name, and sounds
  that aren't sound files, each at its JSON Pointer.
- [`audio.analyze`](commands.md#audioanalyze) plays a graph on its own, with `parameters`, and
  measures it, so an agent can hear what a parameter does without a player.

### Scores

A `.score.json` file is a piece of music written as text, so an agent can change one bar or one
instrument exactly instead of making the whole piece again (`slash-cli schema score`). Games
don't play scores: a score is the source that music is made from, and exports leave it out.
[`score.export`](commands.md#scoreexport) writes it as a Standard MIDI File to play or edit in
any music program, and [`score.import`](commands.md#scoreimport) reads one back.
[examples/music-scores](../../examples/music-scores/) has an eight-bar piece.

```json
{
  "bpm": 92,
  "format": 1,
  "key": "A minor",
  "sections": [{"bar": 0, "name": "intro"}, {"bar": 4, "name": "loop"}],
  "tracks": [
    {
      "bars": ["A1:1.5 A2:0.5 E2:1 A2", "F1:1.5 F2:0.5 C2:1 F2"],
      "instrument": "acoustic_bass",
      "name": "bass"
    },
    {
      "bars": ["", "kick+closed_hat:0.5 closed_hat snare+closed_hat closed_hat"],
      "instrument": "drums",
      "name": "drums",
      "velocity": 90
    }
  ]
}
```

| Key | Default | Meaning |
| --- | --- | --- |
| `format` | | Must be `1` |
| `bpm` | `120` | Beats per minute, 1 to 400 |
| `bar_beats` | `4` | Beats in a bar, 2 to 32 |
| `beat_unit` | `4` | The note a beat is, as a time signature's lower number: 2, 4, 8 or 16 |
| `key` | | Such as `"D minor"` or `"F# major"`: a tonic A to G with `#` or `b`, then `major` or `minor` |
| `bars` | the longest track's | Its length in bars, up to 1024 |
| `sections` | | Named parts in order, each `{"name", "bar"}` from its bar to the next one's |
| `tracks` | | Up to 64 parts, each with a unique `name` |
| `tracks[].instrument` | `"acoustic_grand_piano"` | One of General MIDI's 128 instruments in snake case, such as `"string_ensemble_1"`, `"electric_bass_finger"` or `"lead_square"`, or `"drums"` |
| `tracks[].volume_db` | `0` | Its volume, -80 to 0 |
| `tracks[].pan` | `0` | From -1 (left) to 1 (right) |
| `tracks[].velocity` | `100` | What its notes play at unless they say, 1 to 127 |
| `tracks[].bars` | | A line of notes per bar, `""` for a silent one |

Bars and sections count from 0, as the `bars` arrays do: section `{"bar": 4}` starts at
`/tracks/0/bars/4`. A bar's line is tokens separated by spaces, played one after another from
the start of the bar:

- A note is a letter A to G, then `#` or `b` (at most two), then an octave from -1 to 9: `C4` is
  middle C (MIDI note 60) and `A4` 440 Hz. A MIDI note number from 0 to 127 works too, and on a
  `"drums"` track so do General MIDI's drums by name: `acoustic_kick`, `kick`, `side_stick`,
  `snare`, `clap`, `electric_snare`, the toms (`low_floor_tom`, `high_floor_tom`, `low_tom`,
  `low_mid_tom`, `high_mid_tom`, `high_tom`), `closed_hat`, `pedal_hat`, `open_hat`, `crash`,
  `crash_2`, `ride`, `ride_2`, `ride_bell`, `china`, `splash`, `tambourine`, `cowbell`,
  `vibraslap`, the bongos, congas, timbales and agogos (`high_bongo`, `mute_high_conga`,
  `open_high_conga`, `low_conga`, `high_timbale`, `high_agogo` and their low ones), `cabasa`,
  `maracas`, `short_whistle`, `long_whistle`, `short_guiro`, `long_guiro`, `claves`,
  `high_wood_block`, `low_wood_block`, `mute_cuica`, `open_cuica`, `mute_triangle` and
  `open_triangle`.
- `+` joins notes into a chord: `C4+E4+G4`. `r` is a rest.
- `:` and a length in beats follow a note, chord or rest: `1`, `0.5` or `1/3` for triplets. A
  length carries on to the tokens after it in the voice, and a voice starts at one beat.
- `@` and a velocity from 1 to 127 come last, for that token only: `D4:1@110`.
- `;` starts another voice from the start of the bar, for notes that overlap: `"D2:4 ; D3 F3 A3
  D4"` holds the bass under four quarter notes.
- A voice's tokens must fit in the bar, but its last note may ring past the bar line.

`slash-cli scene validate` checks a score and counts its bars, tracks and notes; every error
names the bar's JSON Pointer and the token at fault, with the closest instrument or drum for a
misspelled one:

```json
{"errors":[{"message":"\"B5:0.5\": starts at beat 4, after the bar's 4 beats","path":"/tracks/0/bars/0"}],"valid":false}
```

### Subtitles

A `Subtitles` component on an entity with a `SoundPlayer`, `SoundPlayer2D`, `SoundPlayer3D` or
[`Video`](#video) gives what it plays timed lines, and each `SubtitleDisplay` shows the lines
playing in its entity's `Label`. The `subtitles` system runs after the audio and video systems
each tick. [examples/subtitles](../../examples/subtitles/) subtitles a radio call.

| Component | Field | Type | Default | Meaning |
| --- | --- | --- | --- | --- |
| `Subtitles` | `file` | `std::string` | `""` | Project path of a `.subtitles.json`, `.srt` or `.vtt` file; `""` for none |
| `SubtitleDisplay` | `captions` | `bool` | `false` | Also show captions, the lines that describe sounds, in brackets: `[Glass shatters]` |
| | `speaker_names` | `bool` | `true` | Put the speaker's name before a line: `Mara: Get down!` |
| | `max_lines` | `int` | `2` | The newest lines shown at once, 1 to 8 |

A line shows while its sound plays (`playing` and not paused) and is at or past its `start` and
before its `end`, in seconds into the sound; a `Video` counts by its `stream_position`. Lines
from every source show oldest first, one to a line of the label, with the text and the speaker's
name translated into the world's language when the project's [translations](localization.md)
have them.

A `.subtitles.json` file lists cues in order:

```json
{
  "cues": [
    {"end": 1.6, "speaker": "Pilot", "start": 0.0, "text": "Tower, we have lost an engine."},
    {"caption": true, "end": 1.8, "start": 0.4, "text": "Alarm beeping"}
  ],
  "format": 1
}
```

| Field | Meaning |
| --- | --- |
| `start`, `end` | Seconds into the sound the line shows from and until |
| `text` | The line; it breaks at `"\n"` |
| `speaker` | Who says it, if anyone |
| `caption` | `true` for a caption, which describes a sound rather than words said |

SubRip (`.srt`) and WebVTT (`.vtt`) files work too. Their tags and SubRip's `{\an8}` placement
codes are dropped, a WebVTT `<v Name>` voice span names the speaker, and a cue wholly in brackets
or parentheses is a caption. [`subtitles.check`](commands.md#subtitlescheck) flags lines that
are hard to read, and [`subtitles.get`](commands.md#subtitlesget) lists the ones playing.

## Replays

A `.replay.json` file is a run recorded with [`replay.record`](commands.md#replayrecord) or
`slash-cli run --record`, which [`replay.run`](commands.md#replayrun) plays back. Engines write
them; `slash-cli schema replay` prints the schema and `slash-cli scene validate` checks one.

```json
{
  "checks": [{"hash": "5f3a0c2b9d4e8a17", "tick": 120}],
  "end": {"tick": 150, "world": {"entities": {...}, "format": 1}},
  "format": 1,
  "prefabs": {"prefabs/crate.prefab.json": {"RigidBody2D": {}, "Collider2D": {"size": [24.0, 24.0]}}},
  "scene": "main.scene.json",
  "start": {"next_id": 1, "tick": 0, "viewport": [320.0, 180.0], "world": {"entities": {...}, "format": 1}},
  "steps": [{"count": 150, "seconds": 0.016666666666666666, "tick": 0}],
  "timeline": [
    {"input": [{"key": "D", "pressed": true, "type": "key"}], "tick": 20},
    {"command": "component.set", "hash": "0b6d1e95c7a2f348", "params": {...}, "tick": 40},
    {"command": "undo", "next_id": 1, "tick": 70, "world": {"entities": {...}, "format": 1}}
  ]
}
```

| Field | Meaning |
| --- | --- |
| `format` | Must be 1 |
| `scene` | The scene file open when the recording started, or `""` |
| `start` | The world's `tick`, the number in its next generated ID (`next_id`), the UI `viewport` and the entities (`world`, as a scene file holds them) when the recording started |
| `prefabs` | The components of each prefab the entities extend, by path, so the file plays back after the prefab files change |
| `steps` | The ticks the host stepped outside commands, in runs: `tick` (the first), `count` and `seconds` (each tick's length) |
| `timeline` | What happened from outside the systems, in order, each before the step of its `tick` |
| `checks` | A hash of the entities before every 60th tick the host stepped |
| `end` | The world's `tick` and the entities when the recording stopped |

A timeline entry is one of:

- `input`: events the platform queued, as [`input.inject`](commands.md#inputinject) takes them, or
  `{"type": "release_all"}` when the window lost focus.
- `command` with `params`: a command to run again, and the `hash` of the entities after it.
- `command` with `world`: what the command left, to put back, with `next_id`, `end_tick` if it
  stepped, `path` for a scene it opened and `prefabs` whose files changed since the start. Undo,
  redo, `world.restore`, `scene.open`, `scene.new`, hot reloads (`"command": "asset.reload"`) and
  batches holding any of them are kept this way.
- `viewport`: the size the host set the UI viewport to, as a window does when it is resized.

A hash is FNV-1a 64 of the entities' compact JSON (the scene form, keys sorted), as 16 lowercase
hex digits. Ticks only grow: steps don't overlap, entries come in order and every tick is
between the start's and the end's.

## Tests

A `.test.json` file holds headless tests, which [`test.run`](commands.md#testrun) and
`slash-cli test` run. Keep them anywhere in the project (games made by `slash-cli init` use
`tests/`); `slash-cli schema test` prints the schema and `slash-cli scene validate` checks one.

```json
{
  "scene": "main.scene.json",
  "tests": {
    "crate_lands": {
      "steps": [
        {
          "command": "run.until",
          "expect": {"entities": ["crate"], "matched": true},
          "params": {"ticks": 600, "where": [{"component": "RigidBody2D", "field": "sleeping", "value": true}]}
        }
      ]
    },
    "sound_button_toggles": {
      "steps": [
        {"command": "ui.press", "params": {"id": "sound"}},
        {"command": "step"},
        {
          "command": "world.query",
          "expect": {"entities": ["sound"]},
          "params": {"where": [{"component": "Button", "field": "pressed", "value": true}]}
        }
      ]
    }
  }
}
```

| Field | Meaning |
| --- | --- |
| `scene` | The scene file every test starts from, relative to the project. With none, tests start from an empty world |
| `tests` | Tests by name. Each has `steps` and, to start from another scene than the file's, its own `scene` |

A step is a command call, as [`batch`](commands.md#batch) takes one: `command`, `params`, and
`expect`, what its reply must hold.

- An object needs only the members `expect` names, each holding what it says.
- An array needs the same number of items, each holding what its counterpart says.
- Any other value must be equal; numbers compare by value, so `2` holds `2.0`.

Each test opens its scene file in a session of its own, with no undo history, at tick 0, and
runs its steps in order. It fails at its first failed check: a step's command failing, a reply
not holding what the step expects, or a warning or an error logged while the scene opened or a
step ran. Tests can't write files: `scene.save`, `prefab.save`, `storyboard.edit`,
`replay.record`, and `frame.capture` or `audio.capture` with a `path` fail, and `export.run`
isn't there. A test also can't run `test.run`.
