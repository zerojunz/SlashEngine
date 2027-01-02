# Command reference

Every command the engine registers, with its params, the capabilities it needs and a real example.
The same commands are available everywhere:

Status: current · Updated: 2026-12-16

| Front end | How to call `entity.create` |
| --- | --- |
| MCP | Tool `entity_create` with the params as arguments |
| JSON-RPC | `{"jsonrpc":"2.0","id":1,"method":"entity.create","params":{...}}` |
| REST | `POST /v1/commands/entity.create` with the params as the body |
| CLI | `slash-cli call entity.create '{...}'` |

The engine is the source of truth for this page: `engine.describe` with `"full": true`, or
`schema.get` with `"kind": "command"`, returns each command's live params schema. Examples below
run against `tests/data/basic.scene.json`, which holds `camera` (a `Transform3D`), `player` (a
`Transform2D`) and `spawn_point` (no components).

Rules that apply to every command (see [concepts.md](../concepts.md#sessions)):

- Params are a JSON object, checked against the command's schema before it runs. Unknown params
  are errors. Left out, params take the defaults listed here.
- A failed command changes nothing.
- Commands that change the world (marked "Takes `dry_run`" below) accept `"dry_run": true`; see
  [Dry runs](#dry-runs).
- Paths are relative to the project folder and cannot leave it. Names Windows keeps for devices
  (`con`, `prn`, `aux`, `nul`, `com1` to `com9`, `lpt1` to `lpt9`, with any extension) are
  refused on every platform, since opening one on Windows reaches the device.
- Component fields are written as in scene files: vectors as arrays (`[x, y]`), quaternions as
  `[x, y, z, w]`.

## Dry runs

Add `"dry_run": true` to the params of any command that changes the world (`scene.new`,
`scene.open`, `entity.create`, `entity.destroy`, `component.set`, `component.remove`, `step`,
`run.until`, `world.restore`, `storyboard.edit`, `navigation.bake`, `lightmap.bake`, `voxel_lighting.bake`, `occluder.bake`, `particles.bake_sdf`, `replay.run`, `replay.seek` and `batch`) to see what it would do. The command runs, then
the world, the scene's path, the next generated ID and the tick counter are put back, and no undo
step is recorded. An error is returned as usual. The result holds the command's own result and the
changes, in the same form as [`world.diff`](#worlddiff):

```json
{"id": "player", "dry_run": true, "components": {"Transform2D": {"rotation": 1.0}}}
```

```json
{"changes":{"changed":{"player":{"Transform2D":{"rotation":1.0}}}},"dry_run":true,"result":{"changed":{"Transform2D":{"rotation":1.0}},"id":"player"}}
```

A batch takes `dry_run` itself; the commands inside it cannot. In a dry-run batch, `scene.save`
and `prefab.save` check everything and return their usual result but write no file, and
`storyboard.edit` returns the versions it would write and `navigation.bake`, `lightmap.bake`, `voxel_lighting.bake`, `occluder.bake` and `particles.bake_sdf` what they would bake. Commands that change nothing, such
as `entity.get`, reject it as an unknown param.

## Contents

| Group | Commands |
| --- | --- |
| Describe | [`engine.describe`](#enginedescribe), [`schema.get`](#schemaget), [`project.map`](#projectmap) |
| Scene | [`scene.get`](#sceneget), [`scene.new`](#scenenew), [`scene.open`](#sceneopen), [`scene.save`](#scenesave) |
| Entities | [`entity.create`](#entitycreate), [`entity.destroy`](#entitydestroy), [`entity.get`](#entityget), [`entity.place`](#entityplace) |
| Prefabs | [`prefab.save`](#prefabsave) |
| Assets | [`asset.list`](#assetlist), [`aseprite.info`](#asepriteinfo) |
| Sprite sheets | [`sprite.sheet`](#spritesheet), [`sprite.check`](#spritecheck) |
| Materials | [`material.eval`](#materialeval) |
| Textures | [`texture.generate`](#texturegenerate), [`texture.inspect`](#textureinspect), [`texture.edit`](#textureedit), [`texture.check`](#texturecheck), [`texture.from_blender`](#texturefrom_blender), [`paint.edit`](#paintedit), [`paint.bake`](#paintbake), [`paint.preview`](#paintpreview), [`paint.draft`](#paintdraft) |
| Scatter | [`scatter.run`](#scatterrun) |
| Procedural graphs | [`pcg.run`](#pcgrun), [`pcg.preview`](#pcgpreview), [`pcg.check`](#pcgcheck) |
| Foliage | [`foliage.paint`](#foliagepaint), [`foliage.erase`](#foliageerase), [`foliage.get`](#foliageget), [`foliage.harvest`](#foliageharvest), [`foliage.sway`](#foliagesway) |
| Hair | [`hair.get`](#hairget) |
| Damage | [`damage.apply`](#damageapply), [`damage.state`](#damagestate), [`damage.check`](#damagecheck) |
| Animations | [`animation.eval`](#animationeval), [`animation.seek`](#animationseek), [`motion_matching.get`](#motion_matchingget) |
| Models | [`model.inspect`](#modelinspect), [`model.cleanup`](#modelcleanup), [`model.bake_maps`](#modelbake_maps), [`model.retarget`](#modelretarget), [`model.export`](#modelexport), [`spline_mesh.get`](#spline_meshget), [`skeleton.get`](#skeletonget), [`skeleton.bind`](#skeletonbind), [`solid.get`](#csgget) |
| Props | [`prop.draft`](#propdraft), [`prop.generate`](#propgenerate), [`prop.sheet`](#propsheet) |
| Paths | [`path.get`](#pathget) |
| Grid maps | [`blockmap.set`](#gridmapset), [`blockmap.get`](#gridmapget) |
| Terrains | [`terrain.generate`](#terraingenerate), [`terrain.import`](#terrainimport), [`terrain.brush`](#terrainbrush), [`terrain.get`](#terrainget) |
| Tile maps | [`tilemap.paint`](#tilemappaint), [`tilemap.generate`](#tilemapgenerate), [`tilemap.set`](#tilemapset), [`tilemap.get`](#tilemapget), [`tilemap.convert`](#tilemapconvert) |
| Physics | [`physics.raycast`](#physicsraycast), [`physics.overlap`](#physicsoverlap), [`physics.contacts`](#physicscontacts), [`physics.gravity`](#physicsgravity), [`physics.soft_body`](#physicssoft_body), [`physics.break`](#physicsbreak), [`physics.debug`](#physicsdebug), [`physics.cache`](#physicscache) |
| Ragdolls | [`ragdoll.generate`](#ragdollgenerate), [`ragdoll.hit`](#ragdollhit), [`ragdoll.tune`](#ragdolltune) |
| World streaming | [`streaming.state`](#streamingstate) |
| Wind | [`wind.sample`](#windsample) |
| Navigation | [`navigation.path`](#navigationpath), [`navigation.closest`](#navigationclosest), [`navigation.random`](#navigationrandom), [`navigation.map`](#navigationmap), [`navigation.agent`](#navigationagent), [`navigation.bake`](#navigationbake) |
| NPCs | [`npc.plan`](#npcplan), [`npc.draft`](#npcdraft), [`perception.check`](#perceptioncheck), [`perception.noise`](#perceptionnoise), [`crowd.get`](#crowdget) |
| Abilities | [`ability.activate`](#abilityactivate), [`ability.apply`](#abilityapply), [`ability.get`](#abilityget) |
| Quests and dialogue | [`quest.start`](#queststart), [`quest.set`](#questset), [`quest.state`](#queststate), [`quest.check`](#questcheck), [`dialogue.start`](#dialoguestart), [`dialogue.choose`](#dialoguechoose), [`dialogue.state`](#dialoguestate) |
| Visual effects | [`vfx.play`](#vfxplay), [`vfx.state`](#vfxstate), [`vfx.check`](#vfxcheck), [`vfx.preview`](#vfxpreview) |
| Particles | [`particles.eval`](#particleseval), [`particles.bake_sdf`](#particlesbake_sdf) |
| Lights | [`light.sample`](#lightsample), [`light.tune`](#lighttune), [`lighting.check`](#lightingcheck) |
| Global illumination | [`lightmap.bake`](#lightmapbake), [`voxel_lighting.bake`](#voxel_gibake) |
| Occlusion culling | [`occluder.bake`](#occluderbake) |
| HLODs | [`hlod.build`](#hlodbuild) |
| UI and text | [`ui.layout`](#uilayout), [`ui.theme`](#uitheme), [`ui.press`](#uipress), [`ui.popup`](#uipopup), [`ui.select`](#uiselect), [`ui.drag`](#uidrag), [`ui.tooltip`](#uitooltip), [`ui.focus`](#uifocus), [`ui.accessibility`](#uiaccessibility), [`ui.accessibility_action`](#uiaccessibility_action), [`ui.search`](#uisearch), [`ui.clipboard`](#uiclipboard), [`text.measure`](#textmeasure) |
| Input | [`input.inject`](#inputinject), [`input.state`](#inputstate), [`input.actions`](#inputactions) |
| Audio | [`audio.state`](#audiostate), [`audio.capture`](#audiocapture), [`audio.analyze`](#audioanalyze), [`audio.play`](#audioplay), [`audio.stop`](#audiostop), [`audio.set_bus`](#audioset_bus), [`audio.spectrum`](#audiospectrum), [`audio.record`](#audiorecord), [`audio.input`](#audioinput) |
| Soundtrack | [`score.import`](#scoreimport), [`score.export`](#scoreexport), [`soundtrack.render`](#soundtrackrender), [`soundtrack.plan`](#soundtrackplan), [`soundtrack.arrange`](#soundtrackarrange), [`soundtrack.check`](#soundtrackcheck) |
| Video | [`video.encode`](#videoencode) |
| Localization | [`l10n.state`](#l10nstate), [`l10n.set_locale`](#l10nset_locale), [`l10n.extract`](#l10nextract), [`l10n.check`](#l10ncheck) |
| Services | [`services.state`](#servicesstate), [`services.test`](#servicestest), [`online.state`](#onlinestate), [`online.test`](#onlinetest) |
| Subtitles | [`subtitles.check`](#subtitlescheck), [`subtitles.get`](#subtitlesget) |
| Save data | [`save.list`](#savelist), [`save.read`](#saveread), [`save.write`](#savewrite), [`save.delete`](#savedelete) |
| Crash reports | [`crash.analyze`](#crashanalyze) |
| Network | [`net.host`](#nethost), [`net.join`](#netjoin), [`net.state`](#netstate), [`net.rpc`](#netrpc), [`net.input`](#netinput), [`net.rewind`](#netrewind), [`net.close`](#netclose), [`net.http`](#nethttp), [`net.http_fake`](#nethttp_fake) |
| XR | [`xr.state`](#xrstate), [`xr.set`](#xrset) |
| Storyboard | [`storyboard.query`](#storyboardquery), [`storyboard.brief`](#storyboardbrief), [`storyboard.check`](#storyboardcheck), [`storyboard.review`](#storyboardreview), [`storyboard.edit`](#storyboardedit), [`style.mark`](#stylemark), [`style.check`](#stylecheck) |
| Components | [`component.set`](#componentset), [`component.remove`](#componentremove) |
| Query | [`world.query`](#worldquery) |
| Snapshots | [`world.snapshot`](#worldsnapshot), [`world.diff`](#worlddiff), [`world.restore`](#worldrestore) |
| Run | [`step`](#step), [`run.until`](#rununtil), [`play`](#play), [`pause`](#pause) |
| Replays | [`replay.record`](#replayrecord), [`replay.stop`](#replaystop), [`replay.run`](#replayrun), [`replay.seek`](#replayseek) |
| Tests | [`test.run`](#testrun), [`playtest.run`](#playtestrun) |
| History | [`undo`](#undo), [`redo`](#redo), [`history.get`](#historyget), [`history.log`](#historylog), [`history.show`](#historyshow), [`history.diff`](#historydiff), [`history.status`](#historystatus), [`history.label`](#historylabel), [`history.snapshot`](#historysnapshot), [`history.restore`](#historyrestore), [`history.revert`](#historyrevert), [`history.conflicts`](#historyconflicts), [`history.resolve`](#historyresolve), [`history.sync`](#historysync) |
| Work | [`work.feed`](#workfeed), [`work.digest`](#workdigest), [`work.checkpoint`](#workcheckpoint), [`work.checkpoints`](#workcheckpoints), [`work.compare`](#workcompare), [`work.view`](#workview), [`work.timeline`](#worktimeline), [`work.report`](#workreport), [`work.plan`](#workplan), [`work.pause`](#workpause), [`work.resume`](#workresume), [`work.note`](#worknote) |
| Several at once | [`batch`](#batch) |
| Observe | [`events.subscribe`](#eventssubscribe), [`events.read`](#eventsread), [`events.unsubscribe`](#eventsunsubscribe), [`log.tail`](#logtail), [`frame.capture`](#framecapture), [`frame.summary`](#framesummary), [`canvas.convert`](#canvasconvert) |
| Display | [`display.list`](#displaylist), [`display.set`](#displayset), [`perf.stats`](#perfstats), [`debug.overlay`](#debugoverlay) |
| Editor | [`editor.open`](#editoropen), [`editor.state`](#editorstate), [`editor.select`](#editorselect), [`editor.tool`](#editortool), [`editor.pick`](#editorpick), [`editor.camera`](#editorcamera), [`editor.prompt`](#editorprompt), [`editor.code`](#editorcode), [`editor.place`](#editorplace), [`editor.play`](#editorplay), [`editor.stop`](#editorstop) |
| Import | [`project.import`](#projectimport) |
| Export | [`export.run`](#exportrun), [`publish.run`](#publishrun), [`texture.forms`](#textureforms), [`sdk.check`](#sdkcheck), [`sdk.add`](#sdkadd), [`sdk.lock`](#sdklock), [`data.list`](#datalist), [`data.install`](#datainstall) |
| Gameplay code | [`gameplay.build`](#gameplaybuild), [`build.check`](#buildcheck), [`api.search`](#apisearch) |
| AI | [`ai.providers`](#aiproviders), [`ai.complete`](#aicomplete) |
| Asset library | [`asset.search`](#assetsearch), [`asset.generate`](#assetgenerate), [`asset.refine`](#assetrefine), [`asset.info`](#assetinfo), [`asset.use`](#assetuse), [`asset.add`](#assetadd), [`asset.feedback`](#assetfeedback), [`asset.check`](#assetcheck), [`asset.style`](#assetstyle), [`asset.review`](#assetreview), [`asset.sync`](#assetsync) |


## Describe

### engine.describe

Lists the components with their default field values, the command names, the granted
capabilities and the open scene. Call this first.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `full` | boolean | `false` | Also return each command's description, capabilities and params schema, and each component's field schema with docs and ranges |

Needs: `read`.

```json
{}
```

```json
{"capabilities":["read","edit","run","filesystem","build","network"],"commands":["animation.eval","asset.list","batch","component.remove","component.set","engine.describe","entity.create","entity.destroy","entity.get","events.read","events.subscribe","events.unsubscribe","export.run","history.get","light.sample","log.tail","material.eval","particles.eval","physics.contacts","physics.gravity","physics.overlap","physics.raycast","prefab.save","redo","run.until","scene.get","scene.new","scene.open","scene.save","schema.get","step","storyboard.brief","storyboard.check","storyboard.edit","storyboard.query","text.measure","tilemap.get","tilemap.paint","tilemap.set","ui.layout","ui.theme","undo","world.diff","world.query","world.restore","world.snapshot"],"components":[{"defaults":{"children":[],"position":[0.0,0.0],"rotation":0.0,"scale":[1.0,1.0],"skew":0.0,"top_level":false},"doc":"Position, rotation and scale in 2D. Units are pixels and y points down. The entities in children are placed in its space: they move, turn and scale with it, and draw after it.","name":"Transform2D"},{"defaults":{"position":[0.0,0.0,0.0],"rotation":[0.0,0.0,0.0,1.0],"scale":[1.0,1.0,1.0]},"doc":"Position, rotation and scale in 3D. Units are meters and y points up.","name":"Transform3D"},{"defaults":{"ids":[]},"doc":"The storyboard entries this entity stands for.","name":"StoryRef"},{"defaults":{"centered":true,"flip_h":false,"flip_v":false,"frame":0,"hframes":1,"light_mask":1,"material":"","material_params":{},"modulate":[1.0,1.0,1.0,1.0],"normal_texture":"","offset":[0.0,0.0],"region":[0.0,0.0,0.0,0.0],"specular_color":[1.0,1.0,1.0,1.0],"specular_shininess":1.0,"specular_texture":"","texture":"","texture_filter":"inherit","vframes":1,"visible":true,"z_as_relative":true,"z_index":0},"doc":"A texture drawn at the entity's Transform2D. Sprites draw in order of z_index, then in the order their entities were made.","name":"Sprite2D"},{"defaults":{"animation":"default","frame":0,"frame_progress":0.0,"playing":true,"speed_scale":1.0,"sprite_frames":""},"doc":"Plays an animation from a .frames.json file on the entity's Sprite2D, which it adds if missing. Emits animation_finished when an animation that doesn't loop ends.","name":"Flipbook2D"},{"defaults":{"animation":"","backwards":false,"library":"","playing":true,"speed_scale":1.0,"targets":{},"time":0.0},"doc":"Plays a keyframe animation from a .anim.json file on the entity's components, and on the entities its targets name. Emits animation_finished when an animation that doesn't loop ends, and the events of its event tracks.","name":"Animator"},{"defaults":{"collision_enabled":true,"legend":{},"light_mask":1,"modulate":[1.0,1.0,1.0,1.0],"occlusion_enabled":true,"origin":[0,0],"rows":[],"texture_filter":"inherit","tile_set":"","visible":true,"z_as_relative":true,"z_index":0},"doc":"A grid of tiles from a .tileset.json file, drawn at the entity's Transform2D if it has one. Cells are text: rows of legend keys, \".\" for empty. Edit them with tilemap.paint and tilemap.set.","name":"TileLayer2D"},{"defaults":{"blend_mode":"add","color":[1.0,1.0,1.0,1.0],"enabled":true,"energy":1.0,"height":0.0,"offset":[0.0,0.0],"range_item_cull_mask":1,"range_layer_max":0,"range_layer_min":0,"range_z_max":1024,"range_z_min":-1024,"shadow_color":[0.0,0.0,0.0,0.0],"shadow_enabled":false,"shadow_filter":"none","shadow_filter_smooth":0.0,"shadow_item_cull_mask":1,"texture":"","texture_scale":1.0},"doc":"A light shining from the entity's Transform2D through a texture. It lights sprites and tile map layers whose light_mask shares a bit with range_item_cull_mask, in canvases its layer range holds; with shadow_enabled, Occluder2D polygons and tiles' occluders cast shadows from it.","name":"PointLight2D"},{"defaults":{"blend_mode":"add","color":[1.0,1.0,1.0,1.0],"enabled":true,"energy":1.0,"height":0.0,"max_distance":10000.0,"range_item_cull_mask":1,"range_layer_max":0,"range_layer_min":0,"range_z_max":1024,"range_z_min":-1024,"shadow_color":[0.0,0.0,0.0,0.0],"shadow_enabled":false,"shadow_filter":"none","shadow_filter_smooth":0.0,"shadow_item_cull_mask":1},"doc":"Light from one direction over everything, such as the sun. It shines down the screen, turned by the entity's Transform2D rotation. Masks, ranges and shadows work as PointLight2D's.","name":"SunLight2D"},{"defaults":{"closed":true,"cull_mode":"disabled","occluder_light_mask":1,"polygon":[]},"doc":"A polygon that casts shadows from lights with shadow_enabled, placed by the entity's Transform2D.","name":"Occluder2D"},{"defaults":{"color":[1.0,1.0,1.0,1.0]},"doc":"Tints everything lit in its canvas: the light the world, or the ScreenLayer it is in, has where no light reaches. One per canvas.","name":"AmbientTint2D"},{"defaults":{"a":[0.0,0.0],"b":[0.0,10.0],"disabled":false,"height":30.0,"one_way_collision":false,"one_way_collision_margin":1.0,"points":[],"position":[0.0,0.0],"radius":10.0,"rotation":0.0,"shape":"rectangle","size":[20.0,20.0]},"doc":"A shape of the entity's physics body or area, moved by position and rotation and scaled by its Transform2D. On an entity with no body or area, a shape of its parent's.","name":"Collider2D"},{"defaults":{"build_mode":"solids","disabled":false,"one_way_collision":false,"one_way_collision_margin":1.0,"polygon":[]},"doc":"A polygon shape of the entity's physics body or area (its parent's, on an entity with neither): any simple polygon, filled or only its edges.","name":"PolygonCollider2D"},{"defaults":{"bounce":0.0,"collision_layer":1,"collision_mask":1,"constant_angular_velocity":0.0,"constant_linear_velocity":[0.0,0.0],"friction":1.0},"doc":"A physics body that doesn't move on its own, such as a wall. Changing its Transform2D moves it at once.","name":"StaticBody2D"},{"defaults":{"bounce":0.0,"collision_layer":1,"collision_mask":1,"constant_angular_velocity":0.0,"constant_linear_velocity":[0.0,0.0],"friction":1.0,"sync_to_physics":true},"doc":"A physics body that goes where its Transform2D says, such as a moving platform, pushing bodies in its way.","name":"MovingBody2D"},{"defaults":{"angular_damp":0.0,"angular_damp_mode":"combine","angular_velocity":0.0,"bounce":0.0,"can_sleep":true,"collision_layer":1,"collision_mask":1,"constant_force":[0.0,0.0],"constant_torque":0.0,"contact_monitor":false,"continuous_cd":"disabled","freeze":false,"freeze_mode":"static","friction":1.0,"gravity_scale":1.0,"inertia":0.0,"linear_damp":0.0,"linear_damp_mode":"combine","linear_velocity":[0.0,0.0],"lock_rotation":false,"mass":1.0,"sleeping":false},"doc":"A physics body moved by gravity, collisions, forces and joints. The physics step writes its Transform2D, velocities and sleeping.","name":"RigidBody2D"},{"defaults":{"collision_layer":1,"collision_mask":1,"floor_block_on_wall":true,"floor_constant_speed":false,"floor_max_angle":0.785398,"floor_normal":[0.0,0.0],"floor_snap_length":1.0,"floor_stop_on_slope":true,"max_slides":4,"motion_mode":"grounded","on_ceiling":false,"on_floor":false,"on_wall":false,"platform_floor_layers":4294967295,"platform_on_leave":"add_velocity","platform_velocity":[0.0,0.0],"platform_wall_layers":0,"safe_margin":0.08,"slide_on_ceiling":true,"up_direction":[0.0,-1.0],"velocity":[0.0,0.0],"wall_min_slide_angle":0.261799,"wall_normal":[0.0,0.0]},"doc":"A physics body moved by setting its velocity: each tick it slides along what it hits, as Godot's move_and_slide, and reports floors, walls and ceilings.","name":"CharacterMover2D"},{"defaults":{"angular_damp":1.0,"angular_damp_space_override":"disabled","collision_layer":1,"collision_mask":1,"gravity":980.0,"gravity_direction":[0.0,1.0],"gravity_point":false,"gravity_point_center":[0.0,1.0],"gravity_point_unit_distance":0.0,"gravity_space_override":"disabled","linear_damp":0.1,"linear_damp_space_override":"disabled","monitorable":true,"monitoring":true,"priority":0},"doc":"A region that emits body_entered, body_exited, area_entered and area_exited events, and can change the gravity and damping of rigid bodies in it. It goes where its Transform2D says.","name":"Zone2D"},{"defaults":{"angular_limit_enabled":false,"angular_limit_lower":0.0,"angular_limit_upper":0.0,"disable_collision":true,"motor_enabled":false,"motor_target_velocity":0.0,"node_a":null,"node_b":null},"doc":"Pins two bodies together at the entity's Transform2D, letting them turn.","name":"PinJoint2D"},{"defaults":{"damping":1.0,"disable_collision":true,"length":50.0,"node_a":null,"node_b":null,"rest_length":0.0,"stiffness":20.0},"doc":"A spring from node_a at the entity's Transform2D to node_b, length pixels along the entity's y axis.","name":"SpringJoint2D"},{"defaults":{"disable_collision":true,"initial_offset":25.0,"length":50.0,"node_a":null,"node_b":null},"doc":"Keeps node_b on a groove of node_a's, from the entity's Transform2D length pixels along its y axis; node_b slides along it and turns freely.","name":"TrackJoint2D"},{"defaults":{"amount":8,"angle_curve":[],"angle_max":0.0,"angle_min":0.0,"angular_velocity_curve":[],"angular_velocity_max":0.0,"angular_velocity_min":0.0,"anim_loop":false,"anim_offset_curve":[],"anim_offset_max":0.0,"anim_offset_min":0.0,"anim_speed_curve":[],"anim_speed_max":0.0,"anim_speed_min":0.0,"color":[1.0,1.0,1.0,1.0],"color_initial_ramp":[],"color_ramp":[],"damping_curve":[],"damping_max":0.0,"damping_min":0.0,"direction":[1.0,0.0],"draw_order":"index","emission_colors":[],"emission_normals":[],"emission_points":[],"emission_rect_extents":[1.0,1.0],"emission_ring_inner_radius":0.0,"emission_ring_radius":1.0,"emission_shape":"point","emission_sphere_radius":1.0,"emitting":true,"explosiveness":0.0,"gravity":[0.0,980.0],"hframes":1,"hue_variation_curve":[],"hue_variation_max":0.0,"hue_variation_min":0.0,"initial_velocity_max":0.0,"initial_velocity_min":0.0,"lifetime":1.0,"lifetime_randomness":0.0,"light_mask":1,"linear_accel_curve":[],"linear_accel_max":0.0,"linear_accel_min":0.0,"local_coords":false,"material":"","material_params":{},"one_shot":false,"orbit_velocity_curve":[],"orbit_velocity_max":0.0,"orbit_velocity_min":0.0,"particle_flag_align_y":false,"preprocess":0.0,"radial_accel_curve":[],"radial_accel_max":0.0,"radial_accel_min":0.0,"randomness":0.0,"scale_amount_curve":[],"scale_amount_max":1.0,"scale_amount_min":1.0,"seed":0,"speed_scale":1.0,"spread":45.0,"tangential_accel_curve":[],"tangential_accel_max":0.0,"tangential_accel_min":0.0,"texture":"","texture_filter":"inherit","vframes":1,"visible":true,"z_as_relative":true,"z_index":0},"doc":"Emits particles from the entity's Transform2D, moves and draws them, as Godot's CPUParticles2D. Each takes a random value between each _min and _max when emitted; a _curve multiplies it as it ages. Emits finished when a one_shot's last particle dies.","name":"Emitter2D"},{"defaults":{"anchor_bottom":0.0,"anchor_left":0.0,"anchor_right":0.0,"anchor_top":0.0,"children":[],"clip_contents":false,"custom_minimum_size":[0.0,0.0],"focus_mode":"","focus_neighbor_bottom":null,"focus_neighbor_left":null,"focus_neighbor_right":null,"focus_neighbor_top":null,"focus_next":null,"focus_previous":null,"grow_horizontal":"end","grow_vertical":"end","layout_direction":"inherited","modulate":[1.0,1.0,1.0,1.0],"mouse_filter":"","offset_bottom":0.0,"offset_left":0.0,"offset_right":0.0,"offset_top":0.0,"pivot_offset":[0.0,0.0],"rotation":0.0,"scale":[1.0,1.0],"self_modulate":[1.0,1.0,1.0,1.0],"size_flags_horizontal":"fill","size_flags_stretch_ratio":1.0,"size_flags_vertical":"fill","texture_filter":"inherit","theme":"","theme_override_colors":{},"theme_override_constants":{},"theme_override_font_sizes":{},"theme_override_fonts":{},"theme_override_icons":{},"theme_override_styles":{},"theme_type_variation":"","tooltip_text":"","visible":true,"z_as_relative":true,"z_index":0},"doc":"A UI element's rect, as Godot's Control: placed in its parent's rect by anchors and offsets, or in the viewport when no Control lists it in children. Label, ColorFill and the other UI components draw in it; they lay out with these defaults when the entity has no Widget. A container component places its children by size flags instead of their anchors and offsets. Controls draw above the world, or in the ScreenLayer that holds them, parents before children.","name":"Widget"},{"defaults":{"autowrap_mode":"off","clip_text":false,"ellipsis_char":"…","horizontal_alignment":"left","language":"","lines_skipped":0,"max_lines_visible":-1,"text":"","text_direction":"auto","text_overrun_behavior":"no_trimming","uppercase":false,"vertical_alignment":"top","visible_characters":-1,"visible_characters_behavior":"chars_before_shaping"},"doc":"Text in the control's rect, as Godot's Label. Theme items: font, font_size, font_color, font_outline_color, outline_size, font_shadow_color, shadow_offset_x, shadow_offset_y, shadow_outline_size, line_spacing and paragraph_spacing.","name":"Label"},{"defaults":{"color":[1.0,1.0,1.0,1.0]},"doc":"Fills the control's rect with one color, as Godot's ColorRect.","name":"ColorFill"},{"defaults":{},"doc":"Draws the theme's panel style box in the control's rect, as Godot's Panel.","name":"Panel"},{"defaults":{"expand_mode":"keep_size","flip_h":false,"flip_v":false,"stretch_mode":"scale","texture":""},"doc":"Draws a texture in the control's rect, as Godot's TextureRect.","name":"Picture"},{"defaults":{"axis_stretch_horizontal":"stretch","axis_stretch_vertical":"stretch","draw_center":true,"patch_margin_bottom":0,"patch_margin_left":0,"patch_margin_right":0,"patch_margin_top":0,"region_rect":[0.0,0.0,0.0,0.0],"texture":""},"doc":"Draws a texture cut into nine parts in the control's rect, as Godot's NinePatchRect: the corners keep their size, the sides stretch along and the middle both ways. Its minimum size is its margins.","name":"NineSlice"},{"defaults":{"allow_greater":false,"allow_lesser":false,"fill_mode":"begin_to_end","max_value":100.0,"min_value":0.0,"show_percentage":true,"step":0.01,"value":0.0},"doc":"A bar filled to show value between min_value and max_value, with the percentage on it, as Godot's ProgressBar. Theme items: background, fill, font, font_size, font_color, font_outline_color and outline_size.","name":"ProgressBar"},{"defaults":{"alignment":"begin","vertical":false},"doc":"Lays out its children in a row, or a column when vertical, as Godot's HBoxContainer and VBoxContainer: each at its minimum size along it, plus a share of the space left for those that expand. Theme constant: separation.","name":"StackBox"},{"defaults":{"columns":1},"doc":"Lays out its children in a grid, as Godot's GridContainer: left to right, a new row every columns children. Theme constants: h_separation and v_separation.","name":"GridBox"},{"defaults":{},"doc":"Fits its children in its rect less margins, as Godot's MarginContainer. Theme constants: margin_left, margin_top, margin_right and margin_bottom.","name":"MarginBox"},{"defaults":{"use_top_left":false},"doc":"Keeps its children at their minimum sizes in its center, as Godot's CenterContainer.","name":"CenterBox"},{"defaults":{"alignment":"begin","last_wrap_alignment":"inherit","reverse_fill":false,"vertical":false},"doc":"Lays out its children in rows that wrap to its width, or columns that wrap to its height when vertical, as Godot's HFlowContainer and VFlowContainer. Theme constants: h_separation and v_separation.","name":"FlowBox"},{"defaults":{},"doc":"Draws the theme's panel style box and fits its children inside the style's margins, as Godot's PanelContainer.","name":"PanelBox"}],"engine":{"name":"SlashEngine","version":"0.1.0"},"scene":{"entities":0,"path":"","tick":0},"systems":["input","gui","animation_player","animation_tree","physics2d","animated_sprite_2d","camera_2d","cpu_particles_2d","audio"]}
```

`scene` describes the open scene: how many entities it has, its path (empty for an unsaved one)
and the current tick. In a running game, which has [`play`](#play) and [`pause`](#pause), it also
says whether the game is `playing`.

`gameplay` describes the game's own C++ code (see [`gameplay.build`](#gameplaybuild)) when some
is loaded or failed to load: the `library` it came from, whether it is `loaded`, the
`components` and `systems` it added, and the `error` of the last load that failed.

```json
{"components":["Wallet"],"library":".slash/gameplay/game.so","loaded":true,"systems":["earn"]}
```

`plugins` lists the project's [plugins](project-format.md#plugins) that loaded, with the
components and systems each added:

```json
[{"components":["Orbit"],"name":"orbit","systems":["orbit"]}]
```

`systems` lists the systems in the order they run. With `"full": true`, each is an object:

```json
{"name":"movement","doc":"Moves things by their velocity.","priority":0}
```

A [threaded system](../concepts.md#world-entities-and-components) also has `"threaded": true`,
its `stage` and the `reads` and `writes` it declared. Systems with the same stage run at the same
time:

```json
{"name":"cpu_particles_2d","doc":"Emits, moves and ages each Emitter2D's particles.","priority":1100,"reads":["Transform2D"],"stage":8,"threaded":true,"writes":["Emitter2D"]}
```

### schema.get

Returns a JSON Schema: for scene, prefab, [`.frames.json`](scene-format.md#sprite-frames),
[`.material.json`](scene-format.md#materials), [`.anim.json`](scene-format.md#animations),
[`.animtree.json`](scene-format.md#animation-trees),
[`.particles.json`](scene-format.md#process-materials),
[`.tileset.json`](scene-format.md#tile-sets), [`.font.json`](scene-format.md#fonts),
[`.theme.json`](scene-format.md#themes), [`.audio.json`](scene-format.md#audio-streams),
[`.bus_layout.json`](scene-format.md#bus-layouts), [`.replay.json`](scene-format.md#replays),
[`.test.json`](scene-format.md#tests),
[`.navmesh.json` or `.navmesh2d.json`](scene-format.md#navigation-meshes-and-polygons),
[`.npc.json`](scene-format.md#npcs), [`.quest.json`](scene-format.md#quests),
[`.dialogue.json`](scene-format.md#dialogue), [`.abilities.json`](scene-format.md#abilities),
[`.blocks.json`](scene-format.md#mesh-libraries), [`.model.json`](scene-format.md#model-recipes),
[`.standard_material.json`](scene-format.md#material-files),
[`.texture.json`](scene-format.md#procedural-textures),
[`.scatter.json`](scene-format.md#scatter-rules),
[`.physics_material.json`](scene-format.md#physics-materials-and-fields) or storyboard files,
one component or one command.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `kind` | `"scene"`, `"prefab"`, `"frames"`, `"material"`, `"animation"`, `"animtree"`, `"particles"`, `"tileset"`, `"font"`, `"theme"`, `"audio"`, `"bus_layout"`, `"replay"`, `"test"`, `"navmesh"`, `"navmesh2d"`, `"npc"`, `"quest"`, `"dialogue"`, `"blocks"`, `"lightmap"`, `"voxel_light"`, `"model"`, `"standard_material"`, `"texture"`, `"scatter"`, `"pcg"`, `"physics_material"`, `"ragdoll"`, `"foliage"`, `"groom"`, `"character"`, `"face"`, `"creature"`, `"vehicle"`, `"abilities"`, `"storyboard"`, `"component"` or `"command"` | required | Which schema |
| `name` | string | | Component or command name, for `component` and `command` |

Needs: `read`.

```json
{"kind": "command", "name": "step"}
```

```json
{"additionalProperties":false,"properties":{"tick_seconds":{"default":0.016666666666666666,"description":"Seconds per tick.","exclusiveMinimum":0,"maximum":1,"type":"number"},"ticks":{"default":1,"description":"Ticks to run.","maximum":100000,"minimum":1,"type":"integer"}},"type":"object"}
```

### project.map

Where things are in the project, so an agent finds code and content without reading every file.
It is made from the files on every call, so it can't go stale. Scenes and prefabs list their
entities' components (with those their prefabs give), the prefabs they extend, other project
files they name and the storyboard entries they stand for (their `StoryRef` IDs and entries
whose `links` name them). The game's C++ sources (project.json's `gameplay.sources`) are read as
text, not compiled: each lists its types and functions by line, the components it names, the
systems it adds with `add_system`, the events it emits with `emit` or compares an event's `kind`
with, the input actions it reads, the project files it names and includes, and the entries
linked to it. Across them, `components`, `systems`, `events` and `actions` say where each is
declared and used. Files in `build/` and in folders starting with `.` are left out; the open
scene is read as it is now.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `find` | string | | Only names containing this, ignoring case, and the files that name them or whose paths contain it; a file kept by a name lists only the names that match |
| `paths` | array of paths | | Only files in these files or folders, or that extend, use or include something in them, and what those name |
| `sections` | array | all | Only these parts: `scenes`, `prefabs`, `sources`, `components`, `systems`, `events`, `actions` |

Needs: `read`. A path that is not in the project fails with `-32001` and the closest one.

```json
{"find": "coin_collected"}
```

```json
{"events":{"coin_collected":{"emitted":["src/coins.cpp:37"],"read":["src/runner.cpp:13"]}},"project":{"main_scene":"scenes/level.scene.json","name":"Coin Run","sources":["src"]},"sources":{"src/coins.cpp":{"events":["coin_collected"],"lines":52},"src/runner.cpp":{"events":["coin_collected"],"lines":19}}}
```

What a change to a header touches, and the systems in those files; with no params, the whole
map ([examples/project-map](../../examples/project-map/) has one):

```json
{"paths": ["src/runner.hpp"], "sections": ["sources", "systems"]}
```

```json
{"project":{"main_scene":"scenes/level.scene.json","name":"Coin Run","sources":["src"]},"sources":{"src/coins.cpp":{"components":["Coin","Wallet"],"events":["area_entered","coin_collected"],"functions":{"collect":26},"includes":["src/runner.hpp"],"lines":52,"systems":["collect","move_runner"],"types":{"Coin":12,"Wallet":18},"uses":["prefabs/coin.prefab.json"]},"src/runner.cpp":{"actions":["jump"],"events":["cheered","coin_collected","jumped"],"functions":{"move_runner":8},"includes":["src/runner.hpp"],"lines":19,"story":["character/runner"]},"src/runner.hpp":{"functions":{"move_runner":8},"lines":10}},"systems":[{"components":["Coin","Wallet"],"loaded":false,"name":"collect","priority":960,"source":"src/coins.cpp:26"},{"loaded":false,"name":"move_runner","source":"src/runner.cpp:8"}]}
```

Without a filter, `systems` lists every system in the order it runs, with its priority; the
game's own add where their function is defined, the components its body names, and their `doc`.
`"loaded": false` marks one the sources add that isn't running, because the code isn't built or
failed to load. `actions` lists those project.json defines even when no code reads them. A
component's `declared` is its `SLASH_COMPONENT` line. Lists that would be empty are left out.

Because the sources are read as text, a macro that declares something is read as it looks, and
code in a branch the preprocessor drops is read too. Names that are built at run time, such as
an event kind put together from parts, don't appear.

## Scene

### scene.get

Returns the whole open scene in scene-file form, with default fields left out. Prefer
`world.query` or `entity.get` for parts of it.

No params. Needs: `read`.

```json
{"path":"basic.scene.json","scene":{"entities":{"camera":{"components":{"Transform3D":{"position":[0.0,2.0,-5.0]}}},"player":{"components":{"Transform2D":{"position":[64.0,32.0],"rotation":0.5}}},"spawn_point":{}},"format":1}}
```

### scene.new

Replaces the open scene with an empty one and clears undo history.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | Where `scene.save` will write it, e.g. `"scenes/level2.scene.json"`. Nothing is written yet |

Needs: `edit`. Takes `dry_run`.

```json
{"path": "scenes/two.scene.json"}
```

```json
{"path":"scenes/two.scene.json"}
```

### scene.open

Loads a `.scene.json` file in place of the open scene and clears undo history. An invalid file
changes nothing and every error is listed. Prefabs its entities extend are read from the project
folder.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | Scene file, e.g. `"scenes/main.scene.json"` |

Needs: `edit`, `filesystem`. Takes `dry_run`.

```json
{"path": "basic.scene.json"}
```

```json
{"entities":3,"path":"basic.scene.json"}
```

### scene.save

Writes the open scene to a `.scene.json` file in canonical form, creating folders as needed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | the scene's current file | File to write |
| `root` | string | the scene's root | The entity an instance of this scene becomes when another scene's entity extends it ([instanced scenes](scene-format.md#instanced-scenes)); `""` for none. Kept for later saves |

Needs: `read`, `filesystem`.

```json
{"path": "out/level.scene.json"}
```

```json
{"entities":3,"path":"out/level.scene.json"}
```

```json
{"path": "scenes/player.scene.json", "root": "player"}
```

```json
{"entities":4,"path":"scenes/player.scene.json","root":"player"}
```

A `root` no entity has fails with `-32001`, and one an instanced scene brings with `-32002`.

A path outside the project folder fails with `-32003`:

```json
{"code":-32003,"data":{"path":"/path"},"message":"/path: path \"../x.scene.json\" leaves the project folder"}
```

## Entities

### entity.create

Creates an entity, optionally from a prefab and with components. Returns its ID.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | generated | Stable ID: 1 to 64 letters, digits, `_` or `-` |
| `extends` | string | | A `.prefab.json` file to start from, e.g. `"prefabs/enemy.prefab.json"`, or a `.scene.json` file with a `root` |
| `components` | object | | Components keyed by type name. Fields left out keep their defaults, or the prefab's |

Needs: `edit`. Takes `dry_run`.

```json
{"id": "enemy_01", "components": {"Transform2D": {"position": [200, 40]}}}
```

```json
{"id":"enemy_01"}
```

Left out, the ID is generated (`entity_1`, `entity_2` and so on). An ID already in use is an
error. With `extends`, the entity gets the prefab's components and stays linked to it, so saving
the scene writes only the fields that differ from the prefab ([prefabs](scene-format.md#prefabs)).
Each command reads prefab files afresh, so an edited prefab shows up in the next instance.

With a scene, the entity becomes the scene's root and the scene's other entities come too, as
`<id>/<their id>` ([instanced scenes](scene-format.md#instanced-scenes)); `entity.get` and
`component.set` take those IDs. A scene with no `root` fails with `-32002`:

```json
{"code":-32002,"data":{"path":"/extends"},"message":"/extends: scene \"scenes/level.scene.json\" has no \"root\": name the entity an instance of it becomes (scene.save takes \"root\")"}
```

### entity.destroy

Destroys an entity and its components, and the entities in its `Transform2D`, `Widget` or
`ScreenLayer` `children`, theirs too, and those its instanced
scene brought.
They are listed as `descendants`, and leave the `children` lists of the parents that stay.
Destroying one entity an instanced scene brought saves as `null` for it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | Entity ID |

Needs: `edit`. Takes `dry_run`.

```json
{"id": "camera"}
```

```json
{"destroyed":"camera"}
```

```json
{"descendants":["mast","cannon","flag"],"destroyed":"boat"}
```

### entity.get

Returns an entity's components, and the prefab it extends, if any, as `extends`. For an entity
in another's `Transform2D` `children`, it adds that `parent` and the `global` transform its
parents put it at ([parent transforms](scene-format.md#parent-transforms)), rounded to four
decimals.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | Entity ID |
| `components` | array of strings | all | Only these components |
| `omit_defaults` | boolean | `false` | Leave out fields equal to their defaults |

Needs: `read`.

```json
{"id": "player", "omit_defaults": true}
```

```json
{"components":{"Transform2D":{"position":[64.0,32.0],"rotation":0.5}},"id":"player"}
```

```json
{"components":{"Transform2D":{"position":[6.0,-9.0]}},"global":{"position":[122,93],"rotation":0,"scale":[1,1]},"id":"flag","parent":"mast"}
```

An unknown ID fails with `-32001` (not found):

```json
{"code":-32001,"data":{"path":"/id"},"message":"/id: no entity has the id \"nobody\""}
```

### entity.place

Places 3D entities with constraints instead of exact coordinates, as agents assemble a level of
library assets: at a point or along a path, dropped onto what is below, and moved aside from what is
in the way. Each entity is dropped onto the floor: a ray from a meter above the bottom of its
bounds, straight down at most 500 meters, puts the bottom of its bounds on the first surface it
meets, which can be another prop. Then, when its bounds overlap anything but what it stands on, it
is moved to the nearest spot that is free, trying rings of spots around where it was asked to go,
each half its size further out (16 rings), dropping it again at each. Surfaces and what is in the
way are what a [navigation bake](#navigationbake) reads: meshes, CSG roots, grid maps, terrains and
static and animatable bodies' shapes, kept apart by their bounding boxes. Entities are placed in
order, each kept apart from those before it; an entity's children move with it. Each one's
`Transform3D` position (and, with `rotate`, rotation) is set in its parent's space.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `entities` | array | required | Entity IDs, or `{"id", "at"}` with `at` the point in the world its origin goes to before it is dropped (default where it is); up to 256 |
| `along` | object | none | Spread the entities along a `Spline3D`'s curve instead: `path` (an entity ID), `from` (meters along it to the first, default 0), `spacing` (meters between each; default spread evenly from end to end, or around a closed path) and `rotate` (turn each about y so its -z faces along the path, default `false`) |
| `ground` | boolean | `true` | Drop each onto what is below it |
| `on` | array of strings | anything | Entities that may be stood on, with those under them; everything else is only in the way |
| `apart` | boolean | `true` | Move each aside until its bounds overlap nothing but what it stands on |
| `margin` | number | `0` | Meters kept clear across the ground between bounds |

Needs: `edit`. Takes `dry_run`.

Each placed entity comes back with its `position` in the world, what it stands `on`, how far it
was `moved` aside and, with `rotate`, its `rotation`. `problems` lists entities that had nothing
below them within 500 meters, found no free spot (they stay where they were asked to go) or
would be past the end of an open path (they stay where they were). From
[examples/scene-assembly](../../examples/scene-assembly/README.md):

```json
{"entities": [{"id": "crate_a", "at": [0, 3, 0]}, {"id": "crate_b", "at": [0, 3, 0]}]}
```

```json
{"placed":[{"id":"crate_a","on":"ground","position":[0,0.4,0]},{"id":"crate_b","moved":0.8,"on":"ground","position":[0.8,0.4,0]}]}
```

```json
{"entities": ["post_1", "post_2", "post_3", "post_4", "post_5"],
 "along": {"path": "fence", "rotate": true}, "margin": 0.2}
```

```json
{"placed":[{"id":"post_1","on":"ground","position":[-6,0.6,4],"rotation":[0,0,0]},...,{"id":"post_5","on":"ground","position":[0,0.6,-4],"rotation":[0,-1.5708,0]}]}
```

```json
{"placed":[{"id":"kite","position":[30,2,0]}],"problems":[{"id":"kite","message":"nothing is below it to stand on within 500 m"}]}
```

An entity listed under another being placed fails with `-32602`, since that one moves it:

```json
{"code":-32602,"data":{"path":"/entities/1"},"message":"/entities/1: \"crate\" is under \"cart\", which moves it; place one of them"}
```

## Prefabs

### prefab.save

Writes an entity to a `.prefab.json` file that entities can extend, creating folders as needed.
An entity that extends a prefab is saved as `extends` plus what differs from it. The entity
itself is not linked to the new file; `entity.create` with `extends` makes instances. A prefab
holds one entity, so an instance of a scene, or an entity one brought, fails with `-32002`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | Entity ID |
| `path` | string | required | File relative to the project folder, e.g. `"prefabs/enemy.prefab.json"` |

Needs: `read`, `filesystem`.

```json
{"id": "player", "path": "prefabs/player.prefab.json"}
```

```json
{"components":["Transform2D"],"path":"prefabs/player.prefab.json"}
```

Saving an entity to the prefab it extends fails, since the prefab would extend itself.

## Assets

### asset.list

Lists loaded assets and the prefab files entities extend. `version` is 1 when a file is first
loaded and one more each time it reloads; `refs` counts the handles to an asset, or the entities
that extend a prefab; `bytes` is what a loaded asset holds in memory: a texture's decoded
pixels, a `.wav` file's samples, a JSON file's parsed values, and the file's size for types that
don't count their own. Prefab files, which entities keep parsed, have none. Files reload on their
own when they change (see [hot reload](../concepts.md#assets)), so this command is for checking
what is loaded and whether an edit was picked up.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `type` | string | all | Only assets of this type: `prefab`, `json`, `text` or one a game added |

Needs: `read`.

```json
{}
```

```json
{"assets":[{"bytes":120,"path":"data/tuning.json","refs":1,"type":"json","version":2},{"path":"prefabs/enemy.prefab.json","refs":3,"type":"prefab","version":1}]}
```


### aseprite.info

Says what an [Aseprite file](assets.md#aseprite-files) in the project holds, so an agent can name
its parts without opening Aseprite: the canvas `width`, `height` and `color_depth`, the number of
`frames` and their `durations_ms`, the `sheet`'s columns and rows, the `layers` (`group`,
`visible: false`, `parent` and `opacity` where they apply), `tags` (`from`, `to`, `direction`,
`repeat`), `slices` (`rect` of the first key, nine-patch `center`, `pivot`, and `keys` when more
than one), `notes` on what is read as something simpler, and the paths to name: `textures` (the
file, each layer's, each slice's) and the `animations` `Flipbook2D` plays from it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The `.aseprite` or `.ase` file |

Needs: `read`.

## Sprite sheets

One animation's frames, packed into an atlas `.png` of equal cells and named in a `.frames.json`
for [`Flipbook2D`](scene-format.md#sprite-frames), and measured for how well each frame follows the
last. In `slash_library_commands` (`engine/library/src/sprites.cpp`); the image work is
`slash/canvas/sprite_sheet.hpp`.

### sprite.sheet

Makes the frames from one of three sources, packs them into `path` (each frame centered across
its cell and standing on its bottom, as a character's feet do; cells as big as the biggest
frame, in columns as square as they can be), and adds the animation to `frames_file`, keeping
its other animations:

- `frames`: texture paths, one per frame.
- `sheet`: a sheet sliced by `columns` and `rows` or by `cell_width` and `cell_height`, left to
  right then down, its empty cells left out.
- `generate`: frames made with the [asset library](asset-library.md)'s generators. Each frame is
  an `asset.refine` of the frame before it (the first of `reference`), with that frame's prompt,
  then held to the reference: every pixel takes the nearest of its `colors` most used colors at
  full alpha or none, and the edge is redrawn in its outline color when most of its edge has
  one. Each frame stays in the library as a version of the last, to refine again.

The reply gives the atlas's `columns`, `rows` and `cell`, the `generated` frames' library IDs,
the reference's `palette` size and `outline`, and the frames' [`sprite.check`](#spritecheck)
(drift measured from the reference's palette when generated).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The atlas to write, a `.png` |
| `animation` | string | required | The animation's name |
| `frames_file` | string | `path` with `.frames.json` | The `.frames.json` to add it to |
| `fps` | number | `8` | Frames per second |
| `loop` | boolean | `true` | Whether it loops |
| `columns` | integer | as square as it can be | Atlas columns |
| `frames` | array of strings | | Each frame's texture, up to 64 |
| `sheet` | object | | `path`, `columns` and `rows` or `cell_width` and `cell_height`, `count` (frames kept), `skip_empty` (default `true`) |
| `generate` | object | | `reference` (a library image's ID), `prompts` (one per frame) or `prompt` and `count` (default 4), `generator`, `colors` (default 32), `outline` (default `true`) |

Give one of `frames`, `sheet` and `generate`. Needs: `read`, `filesystem`; `generate` also
`network`, as `asset.refine` does.

```json
{"path": "sprites/slime.png", "animation": "hop", "fps": 6,
 "generate": {"reference": "5c4bbb724af1", "prompts": ["squash down", "mirror", "stretch up", "darker"]}}
```

```json
{"animation":"hop","cell":[16,16],"check":{"colors":19,"consistent":true,"issues":[],"max_jump":0.0,"max_palette_drift":0.0,"max_size_change":0.0,"mean_iou":1.0,"min_iou":1.0},"columns":2,"frames":4,"frames_file":"sprites/slime.frames.json","generated":["dd4a82d38eca","aab602f2b0ff","a211896073a6","fc5f385d210d"],"outline":"#0f2d12","palette":19,"path":"sprites/slime.png","rows":2}
```

### sprite.check

Measures each animation of a `.frames.json` or Aseprite file, every frame against the one before
it (and the first against the last when it loops), each placed in a cell as `sprite.sheet`
places it: the silhouettes' overlap (`min_iou`, `mean_iou`: intersection over union of the
pixels at half alpha or more), how far the shape's center moves (`max_jump`, pixels), how much
its width or height changes (`max_size_change`), the `colors` in all frames and the share of a
frame's pixels in colors the first frame, or the `reference`'s palette, lacks
(`max_palette_drift`). Each frame past a limit is an issue with its `frame`, `kind`, `value` and
`message`: `empty`, `silhouette` (overlap under 0.5), `jump` (over 15% of the cell's bigger
side), `size` (over 25%) and `palette` (over 10%). `consistent` is true when there are none.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | A `.frames.json` or Aseprite file |
| `animation` | string | every one | Only this animation |
| `reference` | string | | A library image whose palette drift is measured from |
| `colors` | integer | `32` | With `reference`: its most used colors kept |

Needs: `read`.

```json
{"path": "sprites/slime.frames.json", "animation": "hop", "reference": "5c4bbb724af1"}
```

```json
{"animations":{"hop":{"cell":[16,16],"colors":19,"consistent":true,"frames":4,"issues":[],"max_jump":0.0,"max_palette_drift":0.0,"max_size_change":0.0,"mean_iou":1.0,"min_iou":1.0}},"path":"sprites/slime.frames.json"}
```

Without `reference`, the same frames drift from the first one's colors, which use only some of
the palette: `{"frame":3,"kind":"palette","message":"frame 3 has 47% of its pixels in colors frame 0 lacks","value":0.469}`.

## Materials

### material.eval

Returns the colors a [material](scene-format.md#materials) draws at texture coordinates, before
blending, from 0 to 1 and computed on the CPU as the GPU computes them: a check that needs no
screenshot. Given an entity, it uses its `Sprite2D`'s material, texture, `material_params` and
`modulate`; the other params try other values. A sprite with no material gives its texture times
its modulate. A [spatial material](scene-format.md#spatial-shaders) colors meshes, which the 3D
lights shade, so it is refused; `frame.capture` shows those.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity with a `Sprite2D`. Give `id` or `path` |
| `path` | string | | A `.material.json` file |
| `uv` | array of `[u, v]` | required | The texture coordinates, 1 to 64 of them |
| `texture` | string | the entity's, or none | The sprite's texture path; none samples white |
| `params` | object | | Param values by name, over the entity's `material_params` |
| `color` | `[r, g, b, a]` | the entity's `modulate`, or white | What the `color` input reads |
| `frag_coord` | `[x, y]` | `[0, 0]` | What `fragcoord` reads, in pixels |
| `time` | number | `0` | What `time` reads, in seconds |

Needs: `read`.

```json
{"id": "hero", "uv": [[0.5, 0.5]], "params": {"flash": 0.5}}
```

```json
{"colors":[[1.0,0.625,0.5,1.0]]}
```

Colors are rounded to three decimals. A param the material doesn't have fails with the closest
name, and a value of the wrong type or outside the param's range says what it expected; the
error's `path` is `/params/<name>` for a param given here and `/id` for one of the entity's.

A material with a [shader](scene-format.md#shaders) runs its `fragment()` on the CPU, with
derivatives of 0 and no `vertex()`; a discarded pixel is `[0, 0, 0, 0]`. A shader that doesn't
compile fails with its file and line. `color`, `frag_coord` and `time` are what `COLOR` (times
the texture), `FRAGCOORD` and `TIME` read.

## Textures

### texture.generate

Makes a texture and measures it, so an agent can tune a
[procedural texture](scene-format.md#procedural-textures) without looking at it: a `.texture.json`
file (or any texture file) by `path`, or settings given inline as `texture` to try them before
writing a file. Returns its size, each channel's `[min, mean, max]` from 0 to 255, and `wrap`: the
mean difference of neighboring pixels inside the texture and across its edges when it repeats,
each channel counted. A texture tiles without seams when `x` and `y` are near `inside`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A texture file: `.texture.json`, `.png`, `.jpg`, `.jpeg`, `.bmp` or `.ktx2`, or a texture gameplay code [made](scene-format.md#made-textures-and-meshes) (`made:<name>`) |
| `texture` | object | | A `.texture.json` document, made without a file |
| `pixels` | array of `[x, y]` | | Up to 256 pixels to return as `[r, g, b, a]` bytes, from the top left |
| `out` | string | | A `.png` file to write the texture to |
| `output` | string | | A [texture graph](scene-format.md#texture-graphs)'s output to make (default: the one `path` names after `::`, else the first) |
| `parameters` | object | | Values for a graph's parameters, for this call only |

Give `path` or `texture`, not both. Needs: `read`, and `filesystem` for `out`; a dry run writes
nothing. From [examples/procedural-textures](../../examples/procedural-textures/):

```json
{"path": "textures/water.texture.json"}
```

```json
{"channels":{"a":[255,255,255],"b":[114,151.04,220],"g":[51,91.62,168],"r":[12,32.79,71]},"height":64,"width":64,"wrap":{"inside":5.51,"x":5.63,"y":4.86}}
```

The same noise without `seamless` jumps at its edges, `"wrap":{"inside":13.99,"x":43.44,"y":37.04}`.
Inline settings' errors are at their JSON Pointer under `/texture`, a file's at `/path`, and a
pixel outside the texture at its place in `/pixels`.

A graph's reply adds `outputs`, the names of every output. A graph bakes on the session's render
device, in compute where it can, and the CPU twin gives the same pixels. An unknown output fails
at `/output` with the outputs there are, and an unknown parameter at `/parameters`. From
[examples/texture-graphs](../../examples/texture-graphs/):

```json
{"path": "textures/wall.texture.json", "output": "normal", "out": "build/wall_normal.png"}
```

### texture.inspect

Describes a [texture graph](scene-format.md#texture-graphs) as text, so an agent sees how it is
built without reading every node: its size and `tiling`, the files it `extends`, each parameter's
`value` (with its `expression`, if any) and the nodes that read it (`read_by`), each node's `op`,
the nodes it `reads` and the parameters it uses, each output with every node it `needs` in the
order they bake, the nodes no output needs (`unused`) and its `expect`. Bakes nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.texture.json` graph file |
| `texture` | object | | A graph document, described without a file |

Give `path` or `texture`, not both. Needs: `read`. From
[examples/texture-graph-tools](../../examples/texture-graph-tools/):

```json
{"path": "textures/wall.texture.json"}
```

```json
{"height":32,"nodes":{"bricks":{"op":"bricks","parameters":["across","mortar","rows"]},"color":{"op":"gradient_map","reads":["soft"]},...},"outputs":[{"as":"color","name":"albedo","needs":["bricks","grain","height","soft","color"],"node":"color"},...],"parameters":{"across":{"expression":"=rows / 2","read_by":["bricks"],"value":2.0},...},"path":"textures/wall.texture.json","tiling":true,"width":64}
```

### texture.edit

Changes a texture graph file by a JSON Merge Patch (RFC 7396: objects merge, `null` removes,
anything else, arrays included, replaces) and returns what changed as JSON Pointers and each
output measured, with no pixels. Each measure is from 0 to 1: `value` (the mean luminance), `r`,
`g`, `b` and `a` (each channel's mean), `low` and `high` (the darkest and brightest luminance),
`contrast` (the luminance's standard deviation) and `tiles` (whether the step across its edges
is no larger than the largest step between neighboring columns or rows inside it). A file that
doesn't exist is made, with `format` and `"type": "graph"` filled in. The result must be a graph
that checks and bakes, or nothing is written; errors are at their JSON Pointer under `/patch`.
Undo puts the file back, and `dry_run` returns the same reply and writes nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.texture.json` graph file |
| `patch` | object | | The merge patch |
| `measure` | boolean | `true` | Whether to bake and measure the outputs |

Needs: `edit` and `filesystem`. From
[examples/texture-graph-tools](../../examples/texture-graph-tools/):

```json
{"path": "textures/wall.texture.json", "patch": {"parameters": {"mortar": 0.12}, "expect": {"albedo.value": [0.3, 0.45], "albedo.tiles": true, "height.contrast": [0.15, 1]}}}
```

```json
{"changed":["/expect","/parameters/mortar"],"outputs":{"albedo":{"a":1,"b":0.214,"contrast":0.014,"g":0.257,"high":0.31,"low":0.253,"r":0.358,"tiles":true,"value":0.276},...},"path":"textures/wall.texture.json"}
```

A misspelled input fails with the closest node, as
`/patch/nodes/soft/input: the graph it makes, at /nodes/soft/input: "heigth" isn't a node (did you mean "height"?)`.

### texture.check

Checks texture graphs and [layer stacks](scene-format.md#layer-stacks): each one validates and
bakes, keeps the ranges in its `expect`, and a graph's first output, the texture its bare path
names, keeps the storyboard's [palettes and budgets](storyboard-format.md) that cover it. A
stack's `expect` also takes `"mask.<layer>"`, the share of the texture a layer's mask covers. `expect` keys are
`"<output>.<measure>"`, each a `[min, max]` range or, for `tiles`, `true` or `false`; an unknown
output or measure is an error with the closest name. With no `paths` it checks every graph and stack in
the project outside `build/`. [`test.run`](#testrun) and `slash-cli project validate` run it with the
project's other checks.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `paths` | array of strings | | The graph files to check |

Needs: `read`. Returns `checked`, the number of graphs, and `errors`, each with its `file`,
JSON `path` and `message`:

```json
{"checked":1,"errors":[{"file":"textures/wall.texture.json","message":"\"albedo\"'s value is 0.276, outside [0.3, 0.45]","path":"/expect/albedo.value"},{"file":"textures/wall.texture.json","message":"is 64x32 pixels; budget/walls allows 32 on a side","path":""}]}
```

### paint.edit

Changes a [layer stack](scene-format.md#layer-stacks) (`.paint.json`), or makes one: its fields
by JSON Merge Patch and its layers by name, so an agent adds, changes, moves or removes one layer
without rewriting the list. The result must validate and bake, or nothing is written; it returns
the changed JSON Pointers, the layers in order and, when the stack paints a model or a sprite,
each texture's measures (as [`texture.edit`](#textureedit)'s, over the painted texels) and each
mask's coverage (`masks`, from 0 to 1). Undo puts the file back, and `dry_run` writes nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.paint.json` file |
| `patch` | object | | A merge patch over the stack's fields other than `layers` |
| `layers` | object | | Layers by name: a merge patch over each, a new name adding a layer on top, or `null` removing one. In a patch, `above` or `below` a layer's name moves it there, and `add_strokes` and `add_decals` append to its lists |
| `measure` | boolean | `true` | Whether to bake and measure |

Needs: `edit` and `filesystem`. From [examples/layer-stacks](../../examples/layer-stacks/):

```json
{"path": "props/crate.paint.json", "layers": {"moss": {"fill": {"albedo": [0.25, 0.34, 0.12], "roughness": 0.95, "height": 0.6}, "mask": {"map": "ao", "below": 0.8, "softness": 0.2, "breakup": {"amount": 0.2, "scale": 10}}, "below": "dust"}}}
```

```json
{"changed":["/layers/moss"],"layers":["wood","grain","iron","worn","dirt","moss","dust"],"masks":{"dirt":0.039,"dust":0.167,"grain":0.356,"iron":0.364,"moss":0.091,"worn":0.194},"outputs":{"albedo":{"a":1,"b":0.291,"contrast":0.141,"g":0.364,"high":0.621,"low":0.219,"r":0.431,"value":0.373},"height":{...},"normal":{...},"orm":{...}},"path":"props/crate.paint.json","texel_density":136.533}
```

A mask reading a map the stack doesn't have (`height` with no `high` model, `alpha` on a model)
fails at its pointer, and a misspelled layer in `above` or `below` names the closest.

### paint.bake

Bakes a layer stack into PNG files beside it, `<stack>_<output>.png` (`albedo`, `orm`, `normal`,
and `height` and `emission` where a layer paints them), and, for a model, writes a
[`.standard_material.json`](scene-format.md#material-files) that draws them (the stack's `material`,
or `<stack>.standard_material.json`). The mesh maps its masks read bake first, as
[`model.bake_maps`](#modelbake_maps) bakes them and into the same cached folder. Returns the
`textures`, the `material`, each texture's measures, each mask's coverage and, for a model, its
`texel_density` (texels per unit of the model). When nothing would change it writes nothing and
returns `"unchanged": true`.

With a [`damage`](scene-format.md#layer-stacks) block, it also bakes the stack once per damage
state, with the state's value of the parameter, as `<stack>_d<n>_<output>.png` (and a material for
a model), and writes them into the profile's `states` (`material` on a model, `mesh` on a sprite),
keeping what else each state holds; `damage` in the reply lists each look and its measures.

With `variant`, it bakes the stack's [`variants`](scene-format.md#layer-stacks) instead: one by
number, or `"all"`, each as `<stack>_v<n>_<output>.png` with its own material, and returns them in
`variants`, each with the `parameters` it drew.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.paint.json` file that paints a model or sprite |
| `parameters` | object | | Values for the stack's parameters, for this bake |
| `variant` | integer or `"all"` | | A variant to bake, from 1, or all of them |

Needs: `edit` and `filesystem`. From [examples/layer-stacks](../../examples/layer-stacks/):

```json
{"path": "props/crate.paint.json"}
```

```json
{"masks":{"dirt":0.039,"dust":0.167,"grain":0.356,"iron":0.364,"worn":0.194},"material":"props/crate.standard_material.json","outputs":{"albedo":{"a":1,"b":0.294,"contrast":0.147,"g":0.356,"high":0.621,"low":0.166,"r":0.436,"value":0.368},...},"path":"props/crate.paint.json","size":[256,256],"texel_density":136.533,"textures":{"albedo":"props/crate_albedo.png","normal":"props/crate_normal.png","orm":"props/crate_orm.png"}}
```

### texture.from_blender

Turns a Blender material's shader nodes into a [texture graph](scene-format.md#texture-graphs):
the nodes its Principled BSDF (or Diffuse BSDF) reads are followed back and written as the graph's
ops, Blender's scene-linear colors as sRGB, and the graph's outputs are `albedo`, `roughness`,
`metallic`, `normal` (where the BSDF's normal is linked) and `emission` (where it glows), so it
fills a material or a [layer stack](scene-format.md#layer-stacks)'s `graph` layer. The engine
never reads a `.blend` file: with `blend` it runs the artist's own Blender in the background
(found as [Blender models](scene-format.md#blender-models) find it), whose script writes every
material's node tree as JSON; `nodes` reads such a file instead, so it runs without Blender. The
graph is written by [`texture.edit`](#textureedit), which checks and measures it, as one undo step.

| Blender node | Graph op |
| --- | --- |
| Noise Texture, Voronoi Texture | `noise` (Perlin fBm with Detail as octaves; cellular) over `Scale` |
| Wave, Checker, Brick, Gradient, Image Texture | `waves`, `checker`, `bricks`, `gradient`, `image` |
| Color Ramp | `gradient_map` |
| Mix, Mix Color | `blend`, by its blend type |
| Math | `math` (add, subtract, multiply, divide, minimum, maximum, power, absolute, fraction) |
| Invert, Hue/Saturation/Value, RGB to BW, Gamma, Clamp, Map Range | `invert`, `hsv`, `grayscale`, `levels`, `clamp`, `remap` |
| Separate Color, Combine Color | `swizzle`, `merge` |
| Bump, Normal Map | `normal_from_height`, the map itself |
| RGB, Value, unlinked inputs | `constant` |

Texture coordinates and mappings are left out (each texture spans the graph once), and a node
with no graph op reads gray; each is named in `warnings`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `out` | string | | The `.texture.json` file to write |
| `blend` | string | | A `.blend` file in the project; runs Blender (needs `build`) |
| `nodes` | string | | Instead of `blend`: the JSON Blender's node script writes |
| `material` | string | the only one | The material, by name |
| `size` | integer | `1024` | The graph's width and height |
| `measure` | boolean | `true` | Bake and measure the outputs, as `texture.edit` does |

Needs: `edit` and `filesystem`, and `build` for `blend`. Returns what `texture.edit` returns, the
`material`, the `materials` the file holds, the graph's `nodes` and any `warnings`. From
[examples/blender-shader-nodes](../../examples/blender-shader-nodes/):

```json
{"nodes": "materials/barrel.nodes.json", "material": "Rusty", "out": "textures/rusty.texture.json", "size": 128}
```

### paint.draft

Has a model from `providers.json` write a [layer stack](scene-format.md#layer-stacks) from a
`brief`, or revise the stack at `path` when it exists. The model is told the brief, what the stack
paints (a model's part and material names and bounds, as [`model.inspect`](#modelinspect) gives
them, or that it paints a sprite), the smart materials it may `extends`, the storyboard entries in
`story` whole, the stack it revises and the stack's schema. Each draft is checked as
[`paint.edit`](#paintedit) checks a stack, against the schema and then compiled against what it
paints (part names, named points, the maps it reads); the problems go back to the model, which
tries again, up to `attempts` drafts. Only a draft with no problems is written, by `paint.edit`, as
one undo step, and the reply is `paint.edit`'s (its layers and measures) with the `attempts`, the
`model` and its `usage`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The `.paint.json` file to write; one that exists is revised |
| `brief` | string | | The look: what it is, its materials, its age and wear |
| `model` | string | the stack's | The model it paints |
| `sprite` | string | the stack's | The sprite it paints instead |
| `story` | array | `[]` | Storyboard entry IDs about it (at most 16), sent whole |
| `attempts` | integer | `2` | Drafts the model may make (1 to 4) |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `max_tokens` | integer | | The most tokens the model may reply with |

Needs: `read`, `edit`, `filesystem` and `network` (a session without `network` answers only from
a replay file).

```json
{"path": "props/stall.paint.json", "brief": "A fish stall's counter, sea-blue paint flaking off weathered pine, salt stains low down.", "model": "props/stall.obj", "story": ["place/harbor"]}
```

### paint.preview

Bakes a layer stack in memory and draws it: a model lit on a gray stage from `views` cameras
round it at three quarters, a sprite over gray. Returns what [`paint.bake`](#paintbake) returns
but the files, and each view's measures in `views`; with `out`, the views side by side as a PNG.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.paint.json` file |
| `parameters` | object | | Values for the stack's parameters, for this preview |
| `views` | integer | `4` | Views round a model, 1 to 8 |
| `size` | `[w, h]` | `[160, 160]` | Each view's size in pixels, 16 to 1024 |
| `out` | string | | A `.png` file to write the views to |

Needs: `read`, and `filesystem` for `out`.

## Scatter

### scatter.run

Places what [scatter rules](scene-format.md#scatter-rules) ask for over the ground, as Unreal's PCG
graphs do: trees over a terrain, rocks between them,
flowers on a tile map's grass. Each layer's places go under the `into` entity, which is made if it
is missing: a `"multimesh"` layer as one [`ModelInstances3D`](scene-format.md#multimeshinstance3d)
`<into>_<layer>`, an `"entities"` layer as entities `<into>_<layer>_<n>` that extend its prefab or
draw its mesh. Running again replaces everything `into` held, so rules can be tuned and run until
they look right; the run is one undo step.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.scatter.json` file |
| `rules` | object | | A `.scatter.json` document, to try rules without a file |
| `into` | string | required | ID of the parent the places go under, with a `Transform3D` (or `Transform2D` in 2D); made if missing |

Give `path` or `rules`, not both. The 3D ground is what navigation bakes read under each layer's
`on` entities (meshes, CSG, terrains, grid maps, static bodies' shapes), placed in the world;
what `into` held before isn't ground. In 2D it is the cells of the `on` `TileLayer2D`s. Places are
written in `into`'s space. Returns each layer's count placed; a layer that placed fewer than it
wanted adds `wanted` and `rejected`, how many tries each rule threw away (`outside`, `slope`,
`height`, `noise`, `spacing`), or `problem` when it had no ground at all. Needs: `edit`. From
[examples/scatter-rules](../../examples/scatter-rules/):

```json
{"path": "forest.scatter.json", "into": "forest"}
```

```json
{"into":"forest","layers":[{"name":"trees","placed":78},{"name":"rocks","placed":10}]}
```

Asking for more than fits:

```json
{"into":"forest","layers":[{"name":"trees","placed":52,"rejected":{"slope":579,"spacing":5369},"wanted":200}]}
```

Errors in inline rules are at their JSON Pointer under `/rules`, a file's at `/path`, and an `on`
ID that isn't there names the closest one.

## Procedural graphs

### pcg.run

Follows a [procedural graph](scene-format.md#procedural-graphs), a `.pcg.json` list of nodes,
as Unreal's PCG graphs do: samplers make points (over the ground, on a grid, along a path, at
entities), modifiers thin, keep and move them, and spawners place things at them under the
`into` entity, which is made if it is missing: prefabs and components through `entity.create`,
one `ModelInstances3D`, a `Foliage3D` or `Foliage2D` group, a `Spline3D` or `Spline2D` route, or
any edit command called once a point with its params' `$` names filled in, so creatures,
characters, vehicles, lights, water and effects all come from graphs. Running again replaces
everything `into` held, and the run is one undo step. Every random choice is hashed from the
seed, the node and the point, so a graph places the same things everywhere.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.pcg.json` file |
| `graph` | object | | A `.pcg.json` document, to try a graph without a file |
| `into` | string | required | ID of the parent everything goes under; made if missing |
| `seed` | integer | the graph's | Run with this seed instead |

Give `path` or `graph`, not both. The ground is what [`scatter.run`](#scatterrun) reads, and
what `into` held before isn't ground. The graph's `budget` is checked before anything is
placed. Returns each node's point count and how many things each spawner `made`. Needs:
`edit`. From [examples/procedural-worlds](../../examples/procedural-worlds/):

```json
{"path": "valley.pcg.json", "into": "life"}
```

```json
{"into":"life","made":19,"nodes":[{"name":"ground","points":480},{"name":"meadow","points":365},{"made":1,"name":"grass","points":365},{"name":"rocky","points":20},{"name":"rocks","points":20},{"made":1,"name":"boulders","points":20},{"name":"open","points":294},{"name":"herd","points":28},{"made":9,"name":"deer","points":9},{"name":"posts","points":7},{"made":7,"name":"lamps","points":7},{"made":1,"name":"patrol","points":28}]}
```

Errors in an inline graph are at their JSON Pointer under `/graph`, a file's at `/path`; a
command node naming a command that isn't an edit, or isn't there, names the closest one.

### pcg.preview

Runs a graph's nodes without placing anything and returns each node's `op`, point count,
`bounds` (`[min x, min z, max x, max z]`, or x and y in 2D), its first `sample` points and what
its spawner would make. With `image`, it also draws every node's points from above into a PNG,
each node in the color its `legend` entry gives.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path`, `graph`, `seed` | | | As `pcg.run` |
| `into` | string | | Leave what a run placed under this entity out of the ground |
| `sample` | integer | 3 | Points listed per node |
| `image` | string | | A PNG file to write |
| `size` | integer | 256 | The PNG's width and height, 16 to 2048 |

Needs: `read`, plus `filesystem` to write the image.

```json
{"path": "valley.pcg.json", "sample": 1, "image": "previews/valley.png", "size": 128}
```

### pcg.check

Holds a graph to its `budget` and each node's `expect` without placing anything: point counts
(`min`, `max`), points per square meter or pixel (`density`, over the node's bounds or its
`area`), and with `reachable`, that a navigation path from `reach_from` ends within
`reach_tolerance` of every point. Returns `passed`, each node's points and what its spawner
would make, and `problems`: `over_budget`, `over_entity_budget`, `too_few`, `too_many`,
`density`, `unreachable` (with the first points missed) and `empty`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path`, `graph`, `seed`, `into` | | | As `pcg.preview` |
| `reach_from` | string or array | | An entity ID, or `[x, y, z]` (`[x, y]` in 2D), paths are walked from |
| `reach_tolerance` | number | 0.5 m, 16 px | How near a path must end to a point |

Needs: `read`.

```json
{"path": "valley.pcg.json", "reach_from": "farm"}
```

```json
{"makes":19,"nodes":[{"name":"ground","points":480},{"name":"meadow","points":365},{"makes":1,"name":"grass","points":365},{"name":"rocky","points":20},{"name":"rocks","points":20},{"makes":1,"name":"boulders","points":20},{"name":"open","points":294},{"name":"herd","points":28},{"makes":9,"name":"deer","points":9},{"name":"posts","points":7},{"makes":7,"name":"lamps","points":7},{"makes":1,"name":"patrol","points":28}],"passed":true}
```

## Foliage

Painting and tending [foliage](scene-format.md#foliage) as Unreal's Foliage tool does, in 3D
and 2D. A brush is `entity` (the `Foliage3D` or `Foliage2D` entity), `at` (its middle in world
space: `[x, y, z]`, or `[x, y]` in 2D) and `radius` (default 1 meter, 32 pixels). From
[examples/foliage](../../examples/foliage/).

### foliage.paint

Paints instances of a type within the brush onto the ground, by the type's `density` (times
`strength`), `spacing` (from instances of the same type and those of types that block), `slope`,
`height` and `scale`. The 3D ground is what navigation bakes read (meshes, CSG, terrains, grid
maps, static bodies' shapes) under the `on` entities, or everything solid, or the plane at y 0
when there is nothing; the 2D ground is the `on` tile maps' cells, or the brush's area. The
entity is made with a `Foliage3D` or `Foliage2D` if missing, and a type gets a group of its own
the first time. Places are seeded by `seed`, or by `at`, so the same stroke places the same.
Returns `added`, the group's `count` and, when tries were turned away, `rejected` (`slope`,
`height`, `spacing`); a type of the other space is refused at `/type`. Needs: `edit`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `entity`, `at`, `radius` | | required, required, 1 m or 32 px | The brush |
| `type` | string | required | The `.foliage.json` file |
| `strength` | number | `1` | Share of the type's density, 0 to 1 |
| `on` | array | | IDs of what to paint on |
| `seed` | integer | from `at` | Seed for where instances go |

```json
{"entity": "meadow3d", "type": "grass.foliage.json", "at": [0, 0, 0], "radius": 1.5, "seed": 7}
```

```json
{"added":39,"count":39,"rejected":{"spacing":9}}
```

### foliage.erase

Removes the instances within the brush, of `type` only when given, at most `count` of them
nearest first. Returns `removed`; one undo step. Needs: `edit`.

### foliage.get

Returns the entity's `groups`, each with its `type`, `kind`, `count` and, where they apply,
`blocks`, `climbable`, `harvest` (the item) and `problem`, and `pushed`, how many instances
characters hold bent now. With `at`, adds `within` (how many lie within `radius`) and `near`,
the nearest `limit` (default 20) as `group`, `index` and world `position`. Needs: `read`.

```json
{"entity": "meadow3d", "at": [1.5, 0, -1.5], "radius": 1.2, "type": "boulder.foliage.json"}
```

```json
{"groups":[{"count":77,"kind":"grass","type":"grass.foliage.json"},{"blocks":true,"count":4,"harvest":"stone","kind":"rock","type":"boulder.foliage.json"}],"near":[{"group":1,"index":1,"position":[1.584,0.0,-1.46]},{"group":1,"index":3,"position":[0.538,0.0,-1.665]},{"group":1,"index":0,"position":[2.402,0.0,-1.873]},{"group":1,"index":2,"position":[2.464,0.0,-0.977]}],"within":4}
```

### foliage.harvest

Harvests the nearest instance within the brush whose type has a `harvest` item: removes it,
emits a `foliage_harvested` event with the same data, and returns its `type`, `item`, `amount`
and world `position`. Nothing to harvest there is `-32001` at `/at`. Needs: `edit`.

```json
{"amount":3,"item":"stone","position":[1.584,0.0,-1.46],"type":"boulder.foliage.json"}
```

### foliage.sway

Measures how a [foliage type](scene-format.md#foliage) sways in a steady `wind` (meters a
second in 3D, pixels a second in 2D; default `3` or `300`), over `count` instances (`16`) in a
row downwind `spacing` apart (`0.5` meters or `32` pixels) for `seconds` (`4`), as the renderers
lean them: `along` and, in 3D, `across` the wind (radians, least and most), the `mean` lean,
how much `neighbors` differ on average (`0` sways as one), the share of the time `capped` at
`wind.max` and the sway's `period`. Without changes it returns them as `sway`. `set` is a JSON
Merge Patch over the `.foliage.json` file and `lean` sets `wind.bend` so the mean lean along
this wind is that many radians; either writes the file (with undo) and returns the sway
`before` and `after` and the `wind_settings`. A patch that leaves the file invalid is `-32602`
at `/set` and the bad value's pointer. Needs: `read`, `edit`, `filesystem`.

```json
{"type": "plants/grass.foliage.json", "lean": 0.25,
 "set": {"wind": {"sway": 0.4, "wave_length": 4, "flutter": 0.3, "phase_spread": 0.2}}}
```

## Hair

Reading [hair and fur](scene-format.md#hair-and-fur) as it grew and where physics put it.
[examples/hair-and-fur](../../examples/hair-and-fur/).

### hair.get

Returns a `Hair3D`'s or `Hair2D`'s `groom` and `render`, how many `guides` and drawn
`strands` grew, the `points` along each guide (and in 3D the `area` grown on), whether physics
has `simulated` it yet, the guides' world `bounds`, each guide's tip (`tips`) and `tip_moved`,
the `max` and `mean` distance of the tips from the groomed shape (what gravity, wind and motion
did). `points: true` adds `guide_points`, each guide's points root first. A groom that can't
grow is `-32002` at `/entity` with why. Needs: `read`.

```json
{"entity": "doll"}
```

```json
{"bounds":{"max":[103.884,45.857],"min":[70.0,20.0]},"groom":"mane.groom.json","guides":6,"points":6,"render":"strands","simulated":true,"strands":36,"tip_moved":{"max":3.417,"mean":3.417},"tips":[[103.884,45.857],[99.884,45.857],[95.884,45.857],[91.884,45.857],[87.884,45.857],[83.884,45.857]]}
```

## Characters

Making, checking and placing [characters](scene-format.md#characters).
[examples/character-design](../../examples/character-design/).

### character.generate

Writes a new `.character.json` recipe for a `name` (a `role` of `player` or `npc`, default
`npc`; a `faction`'s ID) that the storyboard's [`character_rules`](scene-format.md#characters)
covering `out` allow: its colors from their palette, its height within theirs (else the role's),
its outfit one of a set of templates. It makes `candidates` recipes (default 24, at most 64)
from `seed` and keeps the one whose outline and colors are least like the project's other
characters, writing it to `out` (default `characters/<name>.character.json`) with undo. Returns
`out`, its `height`, its `clothing` and its `nearest` other character with how far apart their
`silhouette` and `color` are; a `warning` says none was as far apart as the rules ask. The same
name, seed and project make the same file, which records the call's `seed` (0 when it gave none)
as its `seed`, for the record: building ignores it. Needs: `read`, `edit`, `filesystem`.

A `brief` (at most 512 characters) says the character in words, as
[`face.generate`](#facegenerate)'s does the face. Height words (`tall`, `short`, `towering`,
`petite`) and build words (`thin`, `stocky`, `heavy`, `muscular`) lean the candidates to that
fraction of the allowed height or build range (the later word wins); a height or build word
before a face feature or a mark noun, past any colors between (`short nose`, `short grey hair`,
`a small scar`), is about the face, and is still listed as understood; only feature and mark
nouns (`scar`, `freckles`, `mole`, `tattoo`, ...) do this, so a mark's adjective (`a tall scarred
veteran`, `a thin freckled girl`) leaves the height or build to lean the body. Garment words (`coat`,
`cloak`, `boots`, `hat`, ...) put that garment on in place of the one that covers the same
place, or besides it when the outfit has none; a color word right before one, with only filler
or other colors between (`red coat`, `a dark blue cloak`), colors it, and the garment is worn at
its full length, so its color shows. The other color words color the other garments in the order
they are worn. When the brief colors a garment, `character.generate` prefers candidates whose
main color is that color (the first colored garment's) over those whose isn't; how far they are
from the other characters ranks them within each group. Every other word is read by
`face.generate`'s reader into the recipe's face (`old`, `stern`, `a scar`, `clean-shaven`): the
face is made as `face.generate` makes one, drawn from the name and seed and the same for every
candidate, within the storyboard's `face_rules` that cover the recipe's file (the style, the
marks they allow and the ranges of the controls), and what the brief names (a beard, `none`
included) is written over the candidate's own. The candidates' other random choices are made as
they are without a brief, so the same seed makes the same candidates but for what the brief
says. The reply adds `understood`, the words read (once each, filler left out, in the brief's
order), and `ignored`, the words nothing read.

```json
{"name": "Mira Vale", "seed": 1}
```

```json
{"name": "Old Brann", "seed": 2, "brief": "a tall, stern old soldier with a scar, in a red coat and boots"}
```

### character.draft

Has a model from `providers.json` draft a look-only JSON Merge Patch for a `.character.json`
`recipe` from a `brief`, told the recipe JSON and any storyboard entries named in `story`. Only
these look fields may appear in the patch: `body.skin`, `hair.color`, `face.eyes`, `face.lips`,
`face.brows.color`, `face.marks`, and `clothing` (an array of the exact same length as the base
recipe where only `color` and `material` may change; every other field such as `kind`, `length`,
`loose` and `cloth` must match the base recipe). Any other field is rejected with its JSON Pointer
(for example `/height` or `/clothing/0/length`). Each draft is merged onto the recipe, parsed with
`world::parse_character`, and checked by `character.check` in a scratch session; problems and their
JSON Pointers are sent back to the model up to `attempts` times. Only a passing draft is staged to
`recipe` with undo. Returns `{recipe, patch, attempts, model, usage}` (plus `replayed: true` when
replayed).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | The `.character.json` recipe to edit |
| `brief` | string | | What the character's look changes should be |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `attempts` | integer | `2` | Drafts the model may make (1 to 4) |
| `story` | array | `[]` | Storyboard entry IDs about it (at most 16), sent whole |

Needs: `read`, `edit`, `filesystem` and `network` (a session without `network` answers only from a
replay file).

```json
{"recipe": "characters/mira_vale.character.json", "brief": "a red silk coat and a cheek scar", "attempts": 2}
```

### character.sheet

Draws a `.character.json` `recipe`'s model sheet into one PNG, `<out>/<slug(name)>.sheet.png`,
then its sprite sheet, its model as a `.glb`, a scene of it and prefabs of it, and stages them with
undo (the same bytes for the same recipe and project; a dry run draws and builds everything,
writes nothing and still lists the files, and one `undo` takes back every file a call wrote). It
draws and builds the recipe, and the files it names, as the session reads them, so in a `batch`
every row (the 3D views and the 2D cut-out alike), the sprites and the `.glb` are of what an
earlier `character.generate` staged. `name` is set in the title row and slugged for the file (each run of
characters but letters and digits, a non-ASCII byte included, is one `_`); it defaults to the
recipe's file name without its folder and `.character.json`, so `hero.old.character.json` is
named "hero.old" and writes `hero_old.sheet.png` (the dot is one of the characters slugged to
`_`, so it never takes the place of `hero.character.json`'s `hero.sheet.png`). `out` is a folder, default the recipe's. `size` is
`[width, height]`, each 256 to 4096 (default `[2048, 1536]`), and `background` a color, `[r, g, b]`
or `[r, g, b, a]` from 0 to 1 (default `[0.95, 0.94, 0.91, 1]`). `export` lists what to write, by
default all four, in this order:

| Output | Files | What they hold |
| --- | --- | --- |
| `"sheet"` | `<slug>.sheet.png` | The model sheet below. |
| `"sprites"` | `<slug>.png`, `<slug>.frames.json` | The sprite sheet below. A `sprites` param adds them to an `export` that leaves them out. |
| `"glb"` | `<slug>.glb` | The model as `model.export` writes it: skins, the character's own animations (`idle-loop`, `walk-loop`, its hand poses) and blend shapes, some 8 to 10 MB. |
| `"prefabs"` | `<slug>.scene.json`, `<slug>_2d.prefab.json`, `<slug>_sprites.prefab.json` | A scene holding the character as `character.place` puts it in 3D (ID the slug, cut to 53 characters so its children's IDs fit in 64, at the origin, and the scene's `root`), which another scene's entity `"extends"` to instance it, its twist bones' child included; a prefab of its 2D cut-out (`Transform2D` and a `Character2D` naming the recipe); and, only when the sprites are written, a prefab of the sprites (`Transform2D`, a `Flipbook2D` playing the first animation drawn, the first of `animations` facing the viewer with 4 or 8 directions, so `idle` by default or `idle_s`, and a `Sprite2D`). |

The two 2D prefabs show the character at one size, standing on the entity's origin: the cut-out's
`pixels_per_meter` is the sprites' (given, or the default for the given or default `cell`, written
sprites or not), and the sprite prefab's `Sprite2D.offset` puts the frames' ground line on the
origin, `(0, -(cell / 2 - round(0.05 * cell)))` from the side or three quarters and none from the
top, with `filter` `"nearest"` for `pixel_art`. A full call writes some 10 MB and draws every row
and 16 sprite frames; list less in `export`, such as `["sheet"]`, to write less. A `.glb` whose
`out` is outside the project fails at `out` before anything is drawn. Every cell is drawn with a clear background and shows the
sheet's own.

`views` picks the rows (default all, in this order); a row left out gives its space to the rest:

| View | Row | Draws |
| --- | --- | --- |
| `title` | 6% | The name, role, faction (when set), height in meters and, when the recipe records one, its seed. |
| `turnaround` | 46% | The full body from the front, three quarters, the side and the back, in 3D, beside a ruler marked every 0.5 m (labels on whole meters). All four share one scale, set by how far the model reaches (props and capes included), so a long sword makes the figures smaller. |
| `cutout` | 30%, shared | The 2D cut-out facing right, then left. |
| `expressions` | 30%, shared | Neutral, smile, anger, surprise and blink: each a 3D head close-up above the cut-out's head, moved by the ARKit shapes that expression names. |
| `palette` | 18%, shared | The recipe's main colors, largest share first, as swatches with their share and hex code; a swatch has a red corner when a `character_rules` palette covering the recipe lacks the color. |
| `callouts` | 18%, shared | The outfit by layer (the recipe's order, inner to outer) with each garment's material, and the props by point (a character with no props has no props column, and the outfit takes the row). The text is sized from the height its stamps measure, down to 9 pixels; lines that still don't fit end with a line `+N more` rather than being dropped. |

`sprites` draws the character's animations frame by frame into a sprite sheet beside the
model sheet: `<out>/<slug(name)>.png`, an atlas of equal cells, and `<out>/<slug(name)>.frames.json`
naming them (one animation per name, the atlas's `hframes` and `vframes`, `fps` and `loop` true),
which a `Flipbook2D` plays as it is. Its fields, all optional:

| Field | Default | What it sets |
| --- | --- | --- |
| `animations` | `["idle", "walk"]` | The animations to draw, in order: the loops every character plays, a model's own clips (its hand poses and `jaw_open` too) or an `animation_library`'s. |
| `from` | `"cutout"` | `"cutout"` draws the 2D cut-out facing right, `"model"` the 3D model through an orthographic camera, so a meter is the same number of pixels in every frame. |
| `animation_library` | none | A `.anim.json` file whose animations to draw. With the cut-out, its tracks name the cut-out's bones (`upper_leg_front`, `chest`) as targets; with the model, it plays on the model as an `Animator`'s library, and its tracks on the character's own rotation replace the facing. |
| `view` | `"side"` | Model only: `"side"` (level), `"three_quarter"` (pitched 30 degrees down) or `"top"` (straight down). |
| `directions` | 1 | Model only: 1 (facing right), 4 or 8. With 4, each animation is drawn four ways, named with `_s` (toward the viewer), `_e` (right), `_n` and `_w`; with 8, then `_se`, `_ne`, `_nw` and `_sw` too (`walk_s`, `walk_ne`). |
| `frames` | 8 | Frames an animation, 2 to 32, sampled at `i * length / frames`, so a loop's last frame leads back into its first. |
| `fps` | 8 | Frames a second the `.frames.json` plays. |
| `cell` | 128 | A frame's width and height in pixels, 32 to 512. |
| `pixels_per_meter` | the figure fills 90% of a cell | The scale, the same for every animation. The default measures the figure with what it wears on its head (the rest cut-out's highest point: a hat, hood, helmet or hair), and never less than the top of its head. |
| `pixel_art` | none (smooth frames) | `{"colors": 2 to 64 (default 32), "outline": true}`: every frame of the sheet is held to one palette taken from all of them, with no half-transparent pixels, and each figure's edge is drawn in the palette's darkest color. |

The atlas lays the frames out left to right and down, `frames` to a row (fewer where a row would
pass 8192 pixels), an animation's facings in the order above and the animations in the order of
`animations`; a sheet that would be over 8192 pixels tall fails at `/sprites/cell` before anything
is drawn. Within one animation every frame
has one scale and one horizontal place, the middle of all its frames' extent, so the figure
doesn't slide in its cell. From the side or three quarters each frame stands its lowest opaque
pixel on one ground line, 5% of the cell above its bottom, so the feet stay planted as the body
bobs; from the top, every frame keeps one place, centered on them all. Cells are clear (alpha 0)
around the figure. A figure wider than its cell, or taller than the cell less that 5%, is cut at
the cell's edge. The whole sheet is drawn on one stage: the model (or cut-out) is built once, each
facing turns the figure under a camera and lights that stay put, so every facing is lit alike
from the viewer's side.

The reply adds `sprites` (`animations`, the names in the `.frames.json`; `frames`, `cell`,
`columns` and `rows`, and `clipped`, the animations with a frame cut at its cell's edge, left out
when none is), `glb` (`triangles`, the `animations` the file holds, and `left_out`, `["hair"]`
for a recipe whose groom a `Hair3D` grows, left out when nothing is), and when `ai.images` is
enabled, `ai` (`{refined, retried, kept_render}`) plus `warnings` when any view or frame fell back
to its render; `files` lists the files in the order of the table above.

`ai` refines rendered 2D sheet views and sprite animation frames through the asset library's image
generators: set `ai.images` to `true` or `{generator, prompt, min_overlap, review}`
(`min_overlap` 0–1, default `0.8`; `review` 0–8 retries, default `2`). Without the asset library's
commands registered, `ai` fails at `/ai` with `"AI refinement needs the asset library's commands"`
before anything is staged; a `dry_run` skips all asset library calls. Each view is added to the
library and refined (prompt defaulting to the character's name plus the view label), retried with
`seed + 1` whenever its `silhouette_overlap` with its render falls below `min_overlap`, kept as the
render with a warning if all attempts fail, and snapped to the render's palette (up to 32 colors;
`quantize` also hardens soft alpha edges). Frames of one animation refine in order, each from the
previous result while checking overlap and snapping to its own render's palette.

`ai.look` (`true` or `{brief, role, attempts}`) calls [`character.draft`](#characterdraft) on
`recipe` before reading or drawing the sheet, sprites, `.glb` or prefabs, so the outputs reflect
the patched colors, materials and face marks. It uses `ai.look.brief` when given, otherwise the
optional top-level `brief` parameter; if neither is provided (or both are empty), `character.sheet`
fails at `/ai/look` before staging anything. If `character.draft` fails, `character.sheet` fails
immediately and writes nothing.

The `sprites` param is checked before anything is drawn, the sheet included: an animation the
source lacks fails at its place in `/sprites/animations` with the closest name (a model's clips are
checked once its stage has built it); `view` or `directions` with the cut-out fails at its place,
as they are the model's; and a library that can't be read, or whose animation comes `from` a
model that doesn't load, fails at `/sprites/animation_library`.

Returns `sheet` (the file), `width`, `height`, `rows` (the views drawn), `palette` (`hex`, `share`
and `in_palette`, false when any covering rule's palette lacks the color) and `files` (`path`,
`bytes` and `hash`, the first 12 hex digits of the file's SHA-256, plus `asset` when `library` is
true and the file type is stored); without the sheet, only `sprites` and `glb` (each when written)
and `files`.

With `library: true` (default `false`), each supported generated file (`.png`, `.glb`,
`.model.json`, `.standard_material.json`) is also kept in the asset library after staging,
described by `brief` (else `name`) and tagged with `"character"` plus its role (`"sheet"`,
`"sprites"` or `"model"`). Sidecar JSON files (`.frames.json`, `.scene.json`, `_2d.prefab.json`,
`_sprites.prefab.json`) are skipped and carry no `asset` field. A `dry_run` skips all library
writes. Without the asset library's commands registered, `library: true` fails at `/library` before
anything is staged. A misspelt view fails at its place in `views` with the closest name. Needs:
`read`, `edit`, `filesystem`.

```json
{"recipe": "characters/mira_vale.character.json"}
```

```json
{"recipe": "characters/mira_vale.character.json", "name": "Mira", "out": "art/sheets", "export": ["sheet"], "views": ["title", "turnaround", "palette"], "size": [1024, 768]}
```

```json
{"recipe": "characters/mira_vale.character.json", "export": ["sprites"], "sprites": {"from": "model", "view": "three_quarter", "directions": 8, "animations": ["walk"], "frames": 6, "cell": 96, "pixel_art": {"colors": 24}}}
```

### character.check

Checks the project's characters (or `paths`, each against every other): each recipe builds, and
keeps the `character_rules` that cover it. Two characters are too alike when their front or side
outlines are less than `silhouette_difference` apart (default 0.05; 1 less their overlap) or
their main colors less than `color_difference` (default 5; the Oklab difference times 100),
reported once a pair; heights, prop counts and colors off the rules' palette are errors too.
Returns how many `characters` it read and `errors` (`file`, `path`, `message`); `measures: true`
adds `pairs`, how far apart each pair is. `test.run` runs it. Needs: `read`, `filesystem`.

```json
{"measures": true}
```

### character.place

Makes an entity `id` of a recipe in the open scene. `at` of three numbers places it in 3D: a
`Transform3D` turned by `yaw`, a `Model3D` drawing the rigged model, a `Hair3D` on
its scalp for a groom and a `Cloth3D` on its cloth garment, with modifier children: `<id>_twists`,
a `BoneCopy3D` giving each arm's and thigh's twist bones half their limb's roll, and
with `look_at` (an entity's ID), `<id>_look_left` and `<id>_look_right`, a
`BoneLookAt3D` each turning an eye toward it within limits. Two numbers place a 2D cut-out: a
`Transform2D` and a `Character2D` at `pixels_per_meter` (default 100), facing left with
`flip_h` and its eye on `look_at`, whose bones the `character_2d` system keeps as `<id>_<bone>`
children. With `flesh: true`, adds a `Flesh3D` or `Flesh2D`, whose
[muscles](scene-format.md#characters) bulge and jiggle under the skin. Under `parent` when
given. Returns the `id`, its `components`, in 3D its `modifiers`,
and `height`. A recipe that doesn't validate is `-32002` at `/recipe`, a taken `id` at `/id`,
an unknown `look_at` at `/look_at`. Needs: `read`, `edit`.

```json
{"recipe": "characters/hero.character.json", "id": "hero", "at": [0, 0, 0]}
```

### flesh.get

Reads the muscles of the entity `id`'s `Flesh3D` or `Flesh2D` as they stepped last:
`dimensions`, how many `points` and `elements` (tetrahedra or triangles) the flesh has, and
`muscles`, each with its `name`, `kind`, `group`, `activation` (0 to 1), `length` (over its
rest length) and `bulge` (how much thicker its belly is than at rest, 0 at rest). `muscles`
picks muscles by name, kind or group; `bones: true` adds the anatomy's `bones`, each with its
`name`, `kind` and the rig `bone` that moves it. An entity without flesh, or whose flesh hasn't
stepped yet (it steps the tick after it is placed), is `-32602` at `/id`. Needs: `read`.

```json
{"id": "hero", "muscles": ["biceps", "core"]}
```

## Props

Making [prop recipes](scene-format.md#prop-kinds): a model and the material files it names.

### prop.draft

Has a model from `providers.json` draft `.model.json` prop recipe fields (`parts`, `parameters`,
`materials`, `points`) from a `brief`. The model is told the brief, the recipe schema, two built-in
prop kinds as examples, an optional starting `kind` (from `props/kinds/` or built-ins), and any
storyboard entries named in `story`. Each draft is checked with `prop.generate` in a scratch dry
run; validation errors and their JSON Pointers are sent back to the model up to `attempts` times.
Returns `{parts, parameters, materials, points, attempts, model, usage}` (plus `replayed: true`
when replayed).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `brief` | string | | What the prop is like, in words |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `attempts` | integer | `2` | Drafts the model may make (1 to 4) |
| `kind` | string | | Optional built-in or project prop kind to start from |
| `story` | array | `[]` | Storyboard entry IDs about it (at most 16), sent whole |

Needs: `read` and `network` (a session without `network` answers only from a replay file).

```json
{"brief": "a sturdy wooden stool with iron corner brackets", "attempts": 2}
```

### prop.generate

Makes a prop's `.model.json` recipe and a `.standard_material.json` file for each of its
materials, `<out>/<slug(name)>.model.json` and `<out>/<slug(name)>_<material>.standard_material.json`
(`out` defaults to `props`; the slug is the name in lowercase letters and digits, `Old Lantern`
giving `old_lantern`; a name with none fails at `/name`). Give exactly one of:

- `kind`: a built-in [kind](scene-format.md#prop-kinds) (`crate`, `barrel`, `chest`, `sack`,
  `pot`, `table`, `chair`, `stool`, `shelf`, `bed`, `lamp_post`, `lantern`, `sign`,
  `fence_segment`, `rock`, `stump`) or one in the project, `props/kinds/<kind>.model.json`,
  which wins over a built-in one of its name and is found even when a command earlier in the
  same batch saved it. A misspelt kind fails at `/kind` naming the closest.
- `parts`: recipe parts, as the [model recipe](scene-format.md#model-recipes)'s, with
  `parameters`, `materials` and `points` as its. A `collision-convcolonly` box fit to the built
  parts' bounds is added unless a part's name already ends in `-col`, `-colonly`, `-convcol` or
  `-convcolonly`.
- `recipe`: a prop recipe made before. The recipe, its material files and its `.paint.json` are
  source: recipe mode keeps the ones that exist and makes only what is missing from the `prop`
  block it was written with (`kind`, `seed` and `brief`), so a `brief` or `seed` given with it
  fails at `/brief` or `/seed`. To retint from the brief, delete the material file or call with
  `kind` again. A missing or unparseable `prop.kind` fails at `/recipe`. `name` and `out` may be
  left out, and stand for the file's name and folder; if given they must match, or fail at `/name`
  or `/out`.
- `ai.recipe`: with a `brief` and none of `kind`, `parts` or `recipe`, calls
  [`prop.draft`](#propdraft) to draft `parts`, `parameters`, `materials` and `points` from the
  brief and feeds them into the `parts` pipeline. Combining `ai.recipe` with `kind`, `parts` or
  `recipe`, or omitting `brief`, fails at `/ai/recipe`.

A `brief` (`"a tall weathered oak crate with iron bands"`) moves the kind's parameters, parts and
material words, as the [prop kinds](scene-format.md#prop-kinds) page says; with `parts` it reads
the material, color and condition words (a size word is `ignored`), and a color or material word
with no slot after it applies to the first material by name. A material the brief names is written
as `prop_material` makes it; any other of `parts` is written as given (a material given as a path
is kept as that path, and one that `extends` another stays inline in the recipe and gets no file). A brief with none of `kind`, `parts` and `recipe` fails: "a brief alone
needs a kind, parts, or ai.recipe or ai.model". The palette of the storyboard's `palette/` entries
whose links cover the recipe's path moves the colors, and the tightest triangle `budget` entry
covering it, else the recipe's `checks.max_triangles`, is the most it may build. A palette whose
`links` name the prop's folder also checks the baked albedo, normal and ORM maps written beside it,
which rarely keep to a palette, so link the recipe file. `seed` (default 0,
whole numbers from 0) draws what the brief leaves open; the same kind, brief and seed make the
same bytes. The recipe's `prop` block holds `{kind, seed, brief}` (`brief` only when one was
given); a recipe made of parts has `{seed, brief}` when it had a brief and none otherwise.

`save_kind` (`^[a-z0-9_]+$`) also writes `props/kinds/<save_kind>.model.json`: the recipe with its
materials inline (without its `variants`) and a `prop` block with `group: "project"`, the kind's
(else the first material's) `primary`, each material's word as `slots` (`null` when the slot had no
word, so using the kind later keeps its inline material unless a brief names one), `ranges` of
every numeric parameter a quarter either way of its value (whole-number parameters keep whole ends,
never below 1 for values of at least 1; intersected with the source kind's range when it has one),
the source kind's `words` the brief used (including count words by their key, with their `extras`)
and `checks.max_triangles` (the source kind's, else the storyboard's budget, else twice the
triangles, at least 1000). A kind that doesn't parse fails at `/save_kind`.

`export` lists what to write: `recipe` (the recipe and its material files, always included: a list
without it fails at `/export`), `glb`, `prefab`, `sprites` and `prefab_2d` (`prefab_2d` needs
`sprites`, or fails at `/export`); the default is all five.

- **`glb`** writes `<out>/<name>.glb`, the recipe's model as `model.export` writes it. When the
  brief reads a condition word (`weathered`, `old`, `rusty`, `mossy`, `dusty` and the rest of the
  [prop kinds](scene-format.md#prop-kinds)' list) the prop is **painted** and the reply says
  `painted: true`: it also writes `<out>/<name>.paint.json`, a [paint stack](scene-format.md#prop-kinds) with a
  base layer for each material and a weathering layer, built over the recipe; the recipe is
  cleaned up with `replace_uvs` (every surface unwrapped into one atlas, so the paint covers each
  part once) and convex collision, baked with `paint.bake`'s code at 512 pixels into
  `<out>/<name>_<output>.png` textures and `<out>/<name>.standard_material.json`, and written with
  its surfaces drawing that material, so the `.glb` holds the textures. Materials that the recipe
  merges (a table whose legs and top are both oak) have one surface, so the stack's layers that
  mask a material the model lacks are left out. Running `paint.bake` on the `.paint.json` file by
  itself bakes over the recipe's own texture coordinates, which overlap; `prop.generate` with
  `recipe` is the way to bake it again. The baked material is named after the file (`crate`,
  `crate.iron`), not the folder it is in. A later run that reads no condition word leaves an
  earlier `<name>.paint.json` in place, and a `recipe` run after it bakes that file as tuned.
- **`prefab`** writes `<out>/<name>.prefab.json`: one entity with a `Transform3D` and a `Model3D`
  drawing `<out>/<name>.glb` when painted, else the recipe. The recipe's collision part gives it a
  static body in physics3d. Extend it from a scene with `entity.create`'s `extends`. A prop that
  reads a condition word, with an `export` list that has no `glb`, is `painted: true` but writes no
  stack or textures, and its prefab names the recipe.
- **`sprites`** writes `<out>/<name>.<view>.png` for each orthographic view listed in `two_d.views`
  (drawn on the software device over a transparent background, sized to the model's projected bounds
  plus 4%). `two_d` accepts: `views` (1–4 unique entries from `side`, `top`, `three_quarter` pitched
  35° down, and `isometric` pitched 30° down and turned 45°; default `["side"]`), `pixels_per_meter`
  (4–512, default 64), `shading` (`lit` with key and fill lights plus ambient, default; or `flat`
  with one directional light plus ambient, quantized to 16 colors), and `pixel_art` (`colors` 2–64,
  default 16; `outline`, default true; quantizes each view and outlines it in the palette's darkest
  color). Views draw the painted `.glb` when `glb` is exported and the prop is painted, else the
  recipe.
- **`prefab_2d`** writes `<out>/<name>_2d.prefab.json` from the first view in `two_d.views`: one
  entity named after the prop's slug with `Transform2D`, `Sprite2D` (`texture` set to the first
  view's PNG, `offset` putting the model's ground point at the origin, and `filter: "nearest"` when
  `two_d.pixel_art` is set), `StaticBody2D`, and `PolygonCollider2D` traced from the sprite's largest
  opaque outline and moved into the sprite's local space.

`variants` (up to 8 briefs, each a word or phrase such as `"broken"` or `"small"`, not with
`recipe`) writes each as a form of the recipe, `variants.<slug>` (`props/crate.model.json::small`),
the difference its words make over the base: parameters, materials and parts it removes (a form
can't add parts). A variant whose words lean no parameter and set no count is the base's unleaned
parameters drawn again with `seed + 1 + its index`, so plain names give seeded forms. The words
of a variant that add a part (including one with a collision extra, such as `chest`'s and `pot`'s
`no lid`) or name a condition are `ignored` (variants share the base's condition; make an added or
collision-swapped variation a prop of its own); every variant is held to the base's triangle budget,
failing at `/variants/<index>` naming the variant's brief;
a prop made of `parts` has no kind to read a brief for, so every word of its variants is ignored
and its forms are empty. Two variants with the same slug fail at `/variants/<index>`. A painted
prop also writes a `.glb` for each variant, `<out>/<name>.<variant>.glb`, its textures
`<out>/<name>.<variant>_<output>.png`. Variants share the base's condition, not its colours: each
is painted from its own materials (the form's, as the recipe resolves them) under the base's
weathering, with a stack made on every run and the layers that mask a material the
variant's model lacks left out. Only the base's `<name>.paint.json` is a file, and a tuned one covers the
base alone (when that file is the agent's and the recipe's brief reads no condition word, a
variant has nothing to age it by, and its `.glb` is not painted). The recipe's variants are edited
in the recipe: for a painted prop, `recipe` makes the `.glb` of each form it has.

With `recipe`, existing material files and a `<name>.paint.json` that exists are kept as they are
(an agent may have tuned them) and never rewritten; missing material files are made from the
recipe's `prop` block (`kind`, `seed` and `brief`), and without a paint file the stack is made from
the recipe's recorded brief when it reads a condition word (otherwise the prop is not painted). A
bake that fails is reported at
`/brief` with the bake's message (at `/recipe` with `recipe`, naming the `.paint.json` when it is
the agent's); a problem in a variant's form is at `/variants/<index>`, or `/recipe` with `recipe`,
where the forms are the recipe's own to edit. A dry run builds every file, the bakes included, and stages none.
A painted `glb` takes a few seconds in a debug build (a 512 bake each).

Returns `recipe`, `kind` (when it has one), `understood` and `ignored` (the brief's words), `size`
(the model's bounds, `[x, y, z]`), `triangles`, `painted`, `variants` (each `{name, understood,
ignored}`, in the order given), `files`, each `{path, bytes, hash}` (plus `asset` when `library`
is true and the file type is stored), and when `ai.images` or
`ai.model` is enabled, `ai` (`{refined, retried, kept_render}` for `ai.images`, `model_asset` and
optional `reviews` for `ai.model`) plus `warnings` if any view fell back to its render.

With `library: true` (default `false`), each supported generated file (`.png`, `.glb`,
`.model.json`, `.standard_material.json`) is also kept in the asset library after staging,
described by `brief` (else `name` or the slug) and tagged with the prop's `kind` (else `"prop"`)
plus its role (`"recipe"`, `"material"`, `"model"` or `"sprites"`). Sidecar JSON files
(`.prefab.json`, `_2d.prefab.json`, `.paint.json`) are skipped and carry no `asset` field. A
`dry_run` skips all library writes. Without the asset library's commands registered,
`library: true` fails at `/library` before anything is staged.

`ai` supports four optional fields:

- `ai.recipe`: `true` or `{role, attempts}` (`attempts` 1 to 4). With a `brief` and no `kind`,
  `parts` or `recipe`, calls [`prop.draft`](#propdraft) and feeds the drafted `parts`,
  `parameters`, `materials` and `points` into the parts pipeline. Combining `ai.recipe` with
  `kind`, `parts` or `recipe`, or calling it without `brief`, fails at `/ai/recipe`.
- `ai.paint`: `true` or `{role}`. Stages the generated recipe and materials, calls
  [`paint.draft`](#paintdraft) with `{brief, path: "<out>/<name>.paint.json", model: <recipe>}`,
  and treats the prop as painted (baking the painted `.glb` and painting 2D views from it). Only
  the base model uses the drafted paint stack; any `variants` continue to use procedural wear from
  the brief's condition word (or remain unpainted when the brief has no condition word).
- `ai.model`: `true` or `{generator, review}` (`review` 0 to 5, default `1`). Generates the prop's
  `<out>/<name>.glb` with an image-to-model generator, then cleans it up with `model.cleanup` to
  the storyboard's triangle budget for `<out>/<name>.glb`, a ground pivot (`[0.5, 0, 0.5]`), and
  `convex` collision. With `kind`, `parts`, `recipe` or `ai.recipe`, the concept image is the
  recipe's three-quarter view (bounded to ~256 px, refined by `ai.images` when enabled) added to
  the library with `add_image`; the original recipe is kept while `<out>/<name>.glb`, the 3D
  prefab, and 2D views use the cleaned generated model. With a `brief` alone, `draw_image` draws
  the concept from the brief and the `.model.json` written is a minimal wrapper (`format: 1`,
  `parts: [{"name": "mesh", "model": "<out>/<name>.glb"}]`, `ground` and `top` points, and
  `checks.size` at ±1% of the cleaned bounds). Without a geometry source or a `brief`, `ai.model`
  fails at `/ai/model`; it requires `glb` in `export`. It rejects `ai.paint` (at `/ai/paint`),
  `variants` (at `/variants`), and `save_kind` when brief-only (at `/save_kind`). Without the
  asset library's commands registered, `ai.model` fails at `/ai` with
  `"AI refinement needs the asset library's commands"` before anything is staged; a `dry_run` skips
  all asset library calls.
- `ai.images`: `true` or `{generator, prompt, min_overlap, review}` (`min_overlap` 0–1, default
  `0.8`; `review` 0–8 retries, default `2`). Refines rendered 2D prop views (before pixel-art
  quantization, PNG encoding, and `prefab_2d` collider tracing) through the asset library's image
  generators; snapping each accepted tile to its render's palette via `quantize` also hardens soft
  alpha edges. Without the asset library's commands registered, `ai.images` fails at `/ai` with
  `"AI refinement needs the asset library's commands"` before anything is staged; a `dry_run` skips
  all asset library calls.

Calling `ai.recipe` or `ai.paint` also requires the session to grant `network` (checked by the
inner `prop.draft` / `paint.draft` call). If either inner call fails, `prop.generate` fails and
writes nothing.

Errors point into the params: a `parts` error at the recipe's pointer (`/parts/0/sizee`, with the
closest field named; `/parameters/...`, `/materials/...`, `/points/...`), more than 4096 shapes, a
recipe that builds to nothing (parts that only collide say so) and one over its triangle budget at
`/parts` (at the part that subtracts too much, when it can be named), the same for a `kind` at
`/kind` and a `recipe` at `/recipe`, each message starting with the recipe's own pointer. A failure
writes nothing; every file is staged with its undo, so one `undo` puts each back or removes it, and
`dry_run` lists them. Needs: `read`, `edit`, `filesystem`.

```json
{"name": "Crate", "kind": "crate", "brief": "a tall weathered oak crate with iron bands", "seed": 1}
```

```json
{"name": "Wheelbarrow", "save_kind": "wheelbarrow",
 "parts": [{"name": "tray", "shape": "box", "size": [1.1, 0.25, 0.7], "position": [0, 0.5, 0]}]}
```

```json
{"name": "Crate", "kind": "crate", "brief": "a weathered oak crate", "variants": ["broken", "small"]}
```

```json
{"recipe": "props/crate.model.json"}
```

### prop.sheet

Draws a `.model.json` prop recipe's sheet into one PNG, `<out>/<slug(name)>.sheet.png`:

- `recipe` (required): path to a `.model.json` prop recipe (staged recipes in the same batch are
  read too). Missing or invalid recipes fail at `/recipe`.
- `name`: display title drawn on the sheet (not slugged) and slugged for the output file name.
  Defaults to the recipe file's stem (`props/crate.model.json` gives `crate`).
- `out`: output folder. Defaults to the recipe's folder, or `props` when the recipe is at project
  root.
- `views`: array of 1–5 unique rows from `title`, `turnaround`, `variants`, `two_d`, `palette`
  (default all five, in that order). Duplicates fail at `/views/<i>`. When the recipe has no
  `variants` forms, `variants` is omitted from both the image and the reply's `rows`.
- `size`: `[width, height]` in pixels, each 256–4096. Default `[2048, 1536]`.
- `background`: `[r, g, b]` or `[r, g, b, a]`, each 0–1. Default `[0.95, 0.94, 0.91, 1]`. Ink
  switches between dark and light from the background's luma.
- `ai`: optional `{images}` to refine each rendered turnaround, variant, and 2D tile through the
  asset library's image generators: set `images` to `true` or
  `{generator, prompt, min_overlap, review}` (`min_overlap` 0–1, default `0.8`; `review` 0–8 retries,
  default `2`). Snapping each accepted tile to its render's palette via `quantize` also hardens soft
  alpha edges. Without the asset library's commands registered, `ai` fails at `/ai` before anything
  is staged; a `dry_run` skips all asset library calls.
- `library`: optional boolean (default `false`). When true, also keeps the generated `.sheet.png`
  in the asset library after staging, described by the recipe's `prop.brief` (else `name`) and
  tagged with `prop.kind` (else `"prop"`) plus `"sheet"`. Supported library types are `.png`,
  `.glb`, `.model.json` and `.standard_material.json` (sidecar JSONs are skipped). A `dry_run`
  skips library writes. Without the asset library's commands registered, `library: true` fails at
  `/library` before anything is staged.

Rows:

- `title`: `name`, plus `prop.kind` and `seed N` when recorded, bounding box dimensions in meters,
  and triangle count.
- `turnaround`: four labeled perspective tiles (`front`, `3/4`, `side`, `back`; FOV 30°, key and
  fill lights with ambient).
- `variants`: one labeled three-quarter perspective tile per form in `variants` (`<recipe>::<form>`).
- `two_d`: four labeled orthographic tiles (`side`, `top`, `3/4`, `isometric`) drawn lit over a
  transparent background.
- `palette`: deduplicated material `albedo_color` swatches drawn with hex codes; swatches outside
  any covering storyboard `palette/` entry's colors (respecting `tolerance`) are marked in red.

Same recipe, same bytes. Returns `{sheet, width, height, rows, palette, files}` where each
`palette` entry is `{hex, in_palette}` and `files` lists `[{path, bytes, hash}]` (plus `asset`
when `library` is true and the file type is stored); when `ai.images`
is enabled, also returns `ai` (`{refined, retried, kept_render}`) and `warnings` if any tile fell
back to its render. Staged with undo;
`dry_run` lists the sheet without writing it. Needs: `read`, `edit`, `filesystem`.

```json
{"recipe": "props/crate.model.json"}
```

## Faces

Checking, drafting and drawing [faces](scene-format.md#characters): `.face.json` files and the
designed faces of character recipes. [examples/face-tools](../../examples/face-tools/).

### face.check

Checks the project's faces (or `paths`, each against every other): every `.face.json` file and
every character recipe whose `face` is designed (it has `from`, `controls`, `carves`, `blend`,
`style`, `head`, `identity`, `regions`, `drags`, `sculpt` or `baked`), but the files another face
extends, blends or comes `from`, whose fields those faces take. Procedural faces are sculpted on
the same head and measured along 990 rays over the front, from under the chin to the forehead and
ear to ear, and the side profile's front along 96 rows; standard faces (`head: "standard"`) are
measured both by `measure_face` (peak region distance across sliders in `σ` units) and by mesh
rays and side profile. Two are too alike where they differ most by less than the
[`face_rules`](storyboard-format.md#fields)' `shape_difference` (default 0.5, in percent of head
size for procedural faces or in `σ` units for standard faces), or, when the rules set
`profile_difference`, their profiles by less than it (in percent of the head's depth), reported
once a pair. A wider face tells apart from the front and hardly from the side; a nose or a chin
from both.
A face whose `style` the rules' `styles` lack, whose sculpt controls leave their `controls`
ranges, with more marks than `max_marks` or a kind of mark not in `marks`, or whose eyes, lips,
brows or marks' colors are off the rules' palette is an error at its JSON Pointer (under
`/face` in a recipe), and so is a misspelled control in the rules, with the one meant. Returns how
many `faces` it measured and `errors` (`file`, `path`, `message`); `measures: true` adds `pairs`
with their `shape` and `profile` differences. `test.run` runs it. Needs: `read`, `filesystem`.

```json
{"measures": true}
```

### face.generate

Writes a `.face.json` face for a `name` from a `brief` in words, such as "a stern old soldier
with a scar and a hooked nose". `head` picks `"procedural"` (default) or `"standard"`. For
`"standard"`, the brief's words map to region sliders (including `"hooked"` -> `dorsum_hump`
`+2σ`, `"full lips"` -> `upper_lip_fullness` and `lower_lip_fullness` `+1.5σ`, plus all 46 control
aliases) and each candidate samples identity weights from `N(0, 1)` via splitmix64 clipped to
`±2σ`, scored against the cast with `face.check`. For `"procedural"`, the brief's words lean its
sculpt controls and the rest of the face: traits of the whole face (old, young, child, stern, kind,
sly, tired, tough, noble, gaunt, round, weathered and words like them), a size or shape before a
feature (big nose, thin lips, strong jaw, high cheekbones, deep-set eyes), shapes by themselves
(hooked, button, cleft, hooded, protruding), marks (scar, freckles, mole, tattoo, warpaint, burn,
bruise, wound, birthmark, rash), beards (beard, stubble, clean-shaven), brows (arched, bushy) and
styles (toon, cartoon, stylized, painterly, low poly, realistic). `controls` are kept as given. The
`style` is the param's, else the brief's, else the first of the covering `face_rules`' `styles`. It
makes `candidates` faces (default 12, at most 64) from `seed`, each control near what the brief
leans it to and within the rules' ranges, with the marks the rules allow, and keeps the first as
far from every other face as the rules ask, else the farthest, writing it to `out` (default
`faces/<name>.face.json`) with undo. Returns `out`, `head`, its `style`, the words it `understood`
and `ignored`, `marks_left_out` when the rules allowed fewer, and its `nearest` face with how far
apart their `shape` and `profile` are; a `warning` says none was as far apart as the rules ask.
A misspelled control is `-32602` at `/controls/<name>`, with the one meant. The same name, brief,
seed and project make the same file. Needs: `read`, `edit`, `filesystem`.

```json
{"name": "Old Brann", "brief": "a stern old soldier with a scar and a hooked nose"}
```

### face.portrait

Draws a portrait of a `face`, a `.face.json` file (on a bald, average head and shoulders) or a
character recipe as it is (its hair, beard and clothes), into the PNG `out` (default
`portraits/<file>.png`), as dialogue boxes and menus show them. `view` is `front`,
`three_quarter` (the default, turned toward the face's left) or `side` in 3D, framed by a 30
degree lens and lit by a key and a fill light, or `cutout`: the recipe's 2D side-on cut-out with
its head filling the frame, for 2D worlds. `size` is `[width, height]` (default `[256, 256]`),
`background` the color behind it and `expressions` ARKit's shapes by name, 0 to 1, which move
the 3D head's blend shapes or the cut-out's profile. Returns `out`, `width` and `height`. A
misspelled expression is `-32602` at `/expressions/<name>`, with the one meant. Needs: `read`,
`filesystem`.

```json
{"face": "characters/brann.character.json", "view": "front",
 "expressions": {"mouthSmileLeft": 0.6, "mouthSmileRight": 0.6}}
```

### face.inspect

Inspects a `.face.json` or `.character.json`'s `face`. For a `"standard"` head, builds the head
on the active face base and returns `head: "standard"`, `measures` (each slider's current `value`,
`unit`, statistical `range: [mean - 3σ, mean + 3σ]`, and verified decoupled non-inverting
`safe_range: [mean - safe_limit, mean + safe_limit]`, plus `unavailable: true` if its region has
no active mode on the base), `drags` (`landmark`, `target_mm`, `remaining_mm`), non-zero `identity` weights,
out-of-range `warnings` (`pointer`, `message`, optional `sigmas`), `out_of_space_mm` (the sculpt
layer's 95th-percentile residual orthogonal to the identity modes), and optionally all 76 standard
`landmarks` in millimetres when `landmarks: true`. Without `sliders`, `measures` lists the sliders
the face sets plus any past 3σ. A misspelled slider name in `sliders` is `-32602` at
`/sliders/<i>` with a closest match. For a `"procedural"` head, returns `head: "procedural"`,
`style`, non-zero `controls`, `asymmetry` and `seed`. Needs: `read`, `filesystem`.

```json
{"face": "faces/hero.face.json", "sliders": ["mouth_width", "nose_bridge_height"],
 "landmarks": true}
```

### face.fit

Fits a 3D head scan (`.glb`, `.gltf`, `.obj` or `.fbx`) onto the active standard head base:
drops disconnected floating pieces smaller than 5% of the largest component, aligns the scan by
given `landmarks` (`>= 5` points) or 24-orientation PCA plus trimmed ICP, solves shape-space
`identity` weights (`rounds.shape`, default 8) and cotangent-Laplacian out-of-space refinement
(`rounds.refine`, default 6, excluding unfitted vertices farther than 5 mm from the scan), bakes
`albedo`, MikkTSpace tangent-space `normal`, `roughness` (from optional `specular`) and 16-bit
`displacement` maps onto the base UV layout (`size`, power of two 16 to 8192, default 2048;
`delight`, default `true`), and writes six files: `faces/<slug>.face.json`,
`faces/<slug>.sculpt.glb`, `faces/<slug>.albedo.png`, `faces/<slug>.normal.png`,
`faces/<slug>.roughness.png` and `faces/<slug>.displacement.png`. Optional `maps` names the scan's
`albedo`, `specular`, `normal` and `displacement` textures plus `displacement_scale_mm` (positive
number or `"from_normal_map"`, the default when both `normal` and `displacement` are given).
Returns `face`, `files` (`[{path, bytes, hash}]`, 12-hex SHA-256 prefix) and `report` (`mean_mm`,
`p95_mm`, `max_mm`, `within_1mm`, per-landmark `landmarks` errors in millimetres, `unfitted` vertex
count and `out_of_space_vertices`). Supports `dry_run` and `undo`. A misspelled landmark name in `landmarks` is `-32602` at
`/landmarks/<name>`, with the closest match. Needs: `read`, `edit`, `filesystem`.

```json
{"scan": "scans/ada.glb", "name": "Ada",
 "maps": {"albedo": "scans/ada_albedo.png", "normal": "scans/ada_normal.png",
          "displacement": "scans/ada_disp.png", "displacement_scale_mm": "from_normal_map"}}
```

### face.learn

Learns a principal-component shape space (`faces/<slug>.shapes.json` and `faces/<slug>.shapes.glb`)
from three or more standard `.face.json` files (`faces`) built on the active face base. Mean-centres
the vertex positions, solves the `k × k` Gram eigensystem (`symmetric_eigen`) to extract unit modes
`mode_00..` with per-mode `sigma_mm`, keeps modes until cumulative variance reaches `keep_variance`
(default `0.995`) up to `max_modes` (default `64`), optionally records averaged per-region skin
statistics from fitted faces when `skin` is true (the default), and returns `shapes`, `files`
(`[{path, bytes, hash}]`), `modes` and `variance` (share per mode). Fewer than 3 faces is `-32602`
at `/faces`; a procedural face in `faces` is `-32602` at `/faces/<i>`. Supports `dry_run` and
`undo`. Needs: `read`, `edit`, `filesystem`.

```json
{"faces": ["faces/ada.face.json", "faces/brann.face.json", "faces/cora.face.json"],
 "name": "Cast"}
```

### face.review

Renders a front portrait of a `.face.json` or `.character.json` file through `face.portrait` (with
landmark markers drawn for `what: "landmarks"`, or side by side with an optional `scan` render for
`what: "likeness"`) and asks the `providers.json` `review` role (or `role` override) for an
advisory review matching `{verdict: "good" | "fix", findings: [{landmark?, note}]}`. Writes
nothing to the project; sessions without the `network` capability answer strictly from the
configured replay file and refuse cache misses with permission denied. Needs: `read`, `filesystem`
(plus `network` for live non-replayed calls).

```json
{"face": "faces/ada.face.json", "what": "landmarks"}
```

## Creatures

Placing, populating and working [creatures](scene-format.md#creatures).
[examples/fauna](../../examples/fauna/).

### creature.place

Makes an entity `id` of a `.creature.json` recipe in the open scene. `at` of three numbers places
it in 3D: a `Transform3D` turned by `yaw`, a `Model3D` drawing the rigged model, an
`Animator` playing its `idle` and a `Creature3D`; fliers go their `altitude` above `at`.
Two numbers place a 2D cut-out: a `Transform2D` and a `Creature2D` at `pixels_per_meter` (default
100), facing left with `flip_h`, whose bones the `character_2d` system keeps as `<id>_<bone>`
children. Under `parent` when given. Returns the `id`, its `components` and whether it `flies`
and `swims`. `motion` is a merge patch over the recipe's `motion` block for this one alone
(kept in its `Creature3D` or `Creature2D`): it retunes the recipe's animations but can't add one.
A recipe that doesn't validate is `-32002` at `/recipe`, a bad `motion` at `/motion`, a taken `id`
at `/id`. Needs: `read`, `edit`.

```json
{"recipe": "fauna/dog.creature.json", "id": "rex", "at": [-6, 0, 6]}
```

### creature.populate

Places `count` creatures of a recipe (default 5, at most 200) around `at`, within `radius`
(default the recipe's `herd_radius`; pixels in 2D) and a body and a half apart, at places `seed`
picks. In 3D walkers stand on the ground below (what a navigation bake would read), fliers their
`altitude` above it and fish their depth below `at`; in 2D walkers keep `at`'s height and fliers
and fish spread up and down too. Each is made as `creature.place` makes one, with IDs
`<prefix>_<n>` (default the species) from the first free number, under `parent` when given.
Returns `placed`, their IDs; `short` says how many fewer fit. The same params and scene place
them in the same spots. Needs: `read`, `edit`.

```json
{"recipe": "fauna/deer.creature.json", "at": [0, 0, 0], "count": 5}
```

### creature.interact

Does what gameplay code does with `npc::feed`, `ride`, `dismount`, `steer`, `release` and
`scare` to `creature`: `feed` (`by` who, with `food`; refused when it doesn't eat that food or is
caught, and tames it once fed as often as its `tame` says), `ride` (`by` its owner, when its
recipe lets it), `dismount`, `steer` (`direction` as a share of its run speed: `[x, y]` in 2D, y
down, `[x, y, z]` in 3D; zero stops it), `release` (no owner, feedings or rider) and `scare`
(`by`; it flees for three seconds whatever its temperament). Returns its `mode` and `fed`, and for
`feed` whether it was `tamed`. A refusal is `-32002` with what it eats or who may ride it.
Needs: `read`, `edit`.

```json
{"creature": "rex", "action": "feed", "by": "ranger", "food": "bone"}
```

### creature.state

What `creature` is doing, or every creature by ID: `id`, `recipe`, `mode`, its `target`, `owner`
and `rider` when it has them, `fed`, `hunger`, `position` (meters in 3D, pixels in 2D) and
`speed` (meters a second), in `creatures`. Needs: `read`.

```json
{"creature": "deer_1"}
```

### animation.preview

Measures one of a creature's animations through a cycle, as numbers an agent reads in place of
watching it. Name a `creature` (its recipe with its own motion) or a `recipe`, and the
`animation`; `motion` is a merge patch over its motion block to try without making it, and
`samples` (default 16, 4 to 64) the moments measured. Returns its `length` (seconds), `loop`,
`bones` (each bone's least and most turn about `pitch`, `yaw` and `roll` in radians, for the
axes that move; `bones` in the params keeps only those named) and, for those with legs, `gait`:
`stride` (meters each foot sweeps fore and aft), `foot_speed` (how fast a foot sweeps back while
it is planted, the half of the cycle it moves back), `move_speed` (how fast the body moves while
it plays: `walk_speed` for walk and what plays as it, `run_speed` for run, else 0, or the param)
and `slide` (`move_speed - foot_speed`: 0 is planted, positive feet skating forward). A
`filmstrip` draws `frames` (default 6) through the cycle side by side, each `size` (default
`[160, 120]`), on a stage of its own (the 3D model from its near side, or with `two_d` the 2D
cut-out, a `Creature2D`'s by default) and writes a PNG to `out` (default
`previews/<animation>.png`). Needs: `read`, `filesystem`.

```json
{"creature": "old_stag", "animation": "walk", "bones": ["tail"],
 "filmstrip": {"out": "previews/old_stag_walk.png", "frames": 6, "size": [96, 72]}}
```

With `library` (a `.anim.json` file) in place of a creature, it measures that library's
animation that comes `from` a model, with its [layers](scene-format.md#animation-layers): the
bones that turn, and for a humanoid (bones named `LeftFoot` and `RightFoot`) the `gait`, facing
+z. `set` and `layer` try a change as [`animation.edit`](#animationedit) would make it, without
writing it. A library has no `motion` or `filmstrip`.

```json
{"library": "anim/hero.anim.json", "animation": "walk", "move_speed": 1.4,
 "layer": {"name": "try", "bones": {"Spine": {"pitch": 0.1}}}}
```

### animation.tune

Changes one of a creature's animations toward goals, trying each change as it would play, and
writes it `into` the creature's own `motion` (`"instance"`, the default when a `creature` is
named) or its `.creature.json` file's (`"recipe"`, with undo). `set` is a merge patch over the
animation's motion entry made first (so a new animation's `from` comes in here); `ranges` sets
bones' swings (radians from least to most turn of a bone's most-moving axis) by scaling them;
`slide` plants the feet, by `"length"` (the animation's `speed`, its cadence) or `"swing"` (the
legs' `scale`), against `move_speed` (as `animation.preview`'s). Returns `into`, the `change`
made to the animation's entry and the animation measured `before` and `after` as
`animation.preview` returns it. Needs: `read`, `edit`, `filesystem`.

```json
{"recipe": "creatures/deer.creature.json", "animation": "walk", "slide": "length"}
```

With `library` in place of a creature, it tunes that library's animation (one `from` a model)
and writes the file, with undo: `set` patches its entry first, `ranges` and a `"swing"` slide
scale bones in the layer `layer` names (a layer merged in by `name` first, as
`animation.edit`'s; `"tune"` by default, made last if missing), and a
`"length"` slide sets the animation's `speed`. `into` doesn't apply.

```json
{"library": "anim/hero.anim.json", "animation": "walk", "move_speed": 1.4, "slide": "length",
 "ranges": {"LeftUpperArm": 0.5, "RightUpperArm": 0.5}}
```

### animation.edit

Changes an animation in a `.anim.json` library (made if missing), with undo, and checks that it
plays: `set` is a JSON Merge Patch over the animation's entry (`from`, `length`, `loop`,
`speed`, `tracks`, `markers`, `layers`; `null` removes the animation), `layer` merges a
[layer](scene-format.md#animation-layers) into its `layers` by `name` (adding it last if new;
`null` fields remove them), and `remove_layer` takes one out by name. Returns the `library`, the
`animation`, its `length` once it plays and the entry `after`. A bone the model lacks, an
unknown layer or animation, or a value out of range is an error at its path, with the closest
name. Needs: `read`, `edit`, `filesystem`.

```json
{"library": "anim/hero.anim.json", "animation": "sneak",
 "set": {"from": {"model": "models/hero.glb", "animation": "Walk-loop"}, "speed": 0.7},
 "layer": {"name": "crouch", "bones": {"Spine": {"pitch": 0.3}, "Hips": {"shift": 0.1}}}}
```
## Vehicles

Placing, driving, tuning and test-driving [vehicles](scene-format.md#vehicle-recipes).
[examples/vehicles](../../examples/vehicles/).

### vehicle.place

Makes an entity `id` of a `.vehicle.json` recipe in the open scene. `at` of three numbers places
it in 3D, on the ground: a `Transform3D` turned by `yaw`, a `Model3D` drawing its model, a
`RigidBody3D` of its mass and a `Vehicle3D`. Two numbers place it in 2D, seen from the side: a
`Transform2D`, a `Vehicle2D` at `pixels_per_meter` (default 50), facing -x with `flip_h`, and a
`RigidBody2D`. The vehicles systems build its wheels on the next tick. Under `parent` when given.
Returns the `id`, its `components`, its `kind`, its `seats` by name and how many `wheels` it has.
A recipe that doesn't validate is `-32602` at `/recipe`, a taken `id` at `/id`. Needs: `read`,
`edit`.

```json
{"recipe": "vehicles/hatchback.vehicle.json", "id": "car", "at": [0, 0, 0], "yaw": 1.57}
```

### vehicle.control

Does what gameplay code does with a vehicle. `drive` sets the controls given and keeps the rest:
`throttle` (-1 reverse to 1), `brake` and `handbrake` (0 to 1), `steer` (-1 right to 1 left) and
`pitch` (aircraft, -1 nose down to 1 up); it returns the `controls`. `enter` seats `rider` in
`seat`, or the first free one (the driver's first), as `enter_vehicle` does, and returns the
`seat`; `exit` stands them beside it and returns `exited`. A taken or unknown seat is `-32602` at
`/seat`, a rider already riding at `/rider`. Needs: `read`, `edit`.

```json
{"vehicle": "car", "action": "drive", "throttle": 1, "steer": 0.3}
```

### vehicle.tune

Tunes one vehicle while it runs: `physics`, `damage` and `design` are merge patches over its
recipe's (keys as in the `.vehicle.json` file, `null` removing one), merged into its `overrides`
after `reset` drops the ones before. The recipe with them must still fit the schema, or it is
`-32602` at the bad value's path (`/physics/gears/ratios/1`). Returns the `overrides` and its
tuned `physics`' `mass`, `max_torque`, `thrust`, `max_steer`, `brake_force` and `tire_friction`.
`undo` puts the overrides back. Needs: `read`, `edit`.

```json
{"vehicle": "car", "physics": {"engine": {"max_torque": 340}, "tires": {"friction": 12}}}
```

### vehicle.check

Test-drives a vehicle (with its overrides) or a `recipe` (in `space` `"3d"`, the default, or
`"2d"`) in a private session on flat ground, or open water for a boat, as Unreal's vehicle
tests do, and holds it to its recipe's `design`: from a standstill at full throttle to 100 km/h
(`acceleration`, seconds), full brake to a stop from 100 km/h or nine tenths of its top speed
(`braking_distance`, meters), full throttle until it stops gaining (`top_speed`, meters a
second), and in 3D the radius of the circle it turns at 5 meters a second with the wheel full
over (`turning_radius`). Returns each of `measures` as its `value` (`null` when it never got
there), `range` and whether it is `ok`, whether it `passed` and the `problems`. The open scene
is untouched. Needs: `read`.

```json
{"recipe": "vehicles/hatchback.vehicle.json"}
```

### vehicle.design

Writes a `.vehicle.json` file (`path`) an agent designed: `recipe` is the file's JSON, with its
body, [`parts`](scene-format.md#vehicle-recipes), seats, wheels, physics and `extends`. It is checked as
the file would be, then test-driven as `vehicle.check` drives it (in `space` `"3d"`, the
default, or `"2d"` at `pixels_per_meter`), up to `iterations` times (`4`, at most 8), its physics
fitted after each drive toward the `targets` until every measure is within a tenth of its
target: `engine.max_torque` (a boat's or aircraft's `thrust`) for `acceleration`, `drag` (a
boat's `water.drag`) for `top_speed`, lowering `gears.final_drive` where the top gear's rev limit
is too slow, `brakes.force` for `braking_distance` and `steering.max_angle` (a boat's
`water.rudder`) for `turning_radius`. Each target becomes a `design` range 15% either side, so
`vehicle.check` holds it there later. Returns `measures` (`value`, `target`, `ok`), what it
`fitted` (by path under `physics`), its `test_drives` and whether it `passed`, with `problems`
when not. Without `targets` it measures and writes the recipe as given. Undo removes or puts back
the file. Needs: `read`, `edit`, `filesystem`.

```json
{"path": "vehicles/van.vehicle.json",
 "recipe": {"format": 1, "name": "Van", "kind": "car", "body": {"length": 4.8, "height": 2},
            "parts": [{"name": "roof_rack", "position": [0, 2.1, 0], "size": [1.4, 0.1, 2],
                       "material": "trim"}]},
 "targets": {"acceleration": 12, "top_speed": 38}}
```

### vehicle.state

What `vehicle` is doing, or every vehicle by ID: `id`, `recipe`, `gear`, `rpm`, `speed` (meters a
second forward), `steer` (the wheels' angle), `controls` (`throttle`, `brake`, `steer`),
`position` (meters in 3D, pixels in 2D) and its `riders` with their `seat`s, in `vehicles`.
Needs: `read`.

```json
{"vehicle": "car"}
```

## Animations

### animation.eval

Returns the values an [animation](scene-format.md#animations)'s value and node tracks set at the
times given, as `Animator` sets them, without playing it: a check that needs no stepping. Given
an entity, it uses its `Animator`'s library and, unless `animation` names another, its
animation.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity with an `Animator`. Give `id` or `path` |
| `path` | string | | A `.anim.json` file |
| `animation` | string | the entity's | The animation's name; required with `path` |
| `times` | array of numbers | required | Seconds into the animation, 1 to 100 of them, each from 0 to its length |
| `tracks` | array of strings | all | The value tracks to return, by path, or `"target:path"` for a track with a target, and the node tracks, by node |

Needs: `read`.

```json
{"id": "hero", "times": [0, 0.125, 0.25, 0.375]}
```

```json
{"length":0.5,"loop":"linear","tracks":{"Sprite2D/frame":[0,1,2,3],"Sprite2D/offset/y":[0,-2,-4,-2]}}
```

`tracks` holds one value per time for each value track, keyed by path, or for a track with a target
by its target, `:` and its path (`sword:Transform2D/rotation`). Numbers are rounded to
four decimals. A discrete track gives the value of the last key at or before each time. An unknown
animation or track path fails with the closest name, and a time past the animation's length fails
with its `path`, `/times/<n>`. Event tracks are left out; read them in the file. [Node
tracks](scene-format.md#node-tracks) go under `nodes`, by node, then property, one `[x, y, z]` per
time, rotations as Euler angles:

```json
{"length":1,"loop":"linear","tracks":{},"nodes":{"Elbow":{"rotation":[[0,0,0],[0,0,0.6],[0,0,1.2]]}}}
```

### animation.import_face_capture

Turns a face capture recording into a `.anim.json` animation of blend shape tracks
(`Model3D/blend_shapes/<name>`), so a recorded performance drives a face. The recording is
a CSV file as Live Link Face and other ARKit capture apps write: a first line of column names,
a time column (`Timecode`, `HH:MM:SS:FF` with the frame's fraction, or `time` or `seconds` in
seconds) and a column of weights per face shape, named as ARKit (`JawOpen`, `EyeBlinkLeft`) or
Unified Expressions names them. Other columns, such as the head's and eyes' turns, are skipped
and listed. Times start at the first row's. Keys that a straight line between the keys kept
passes within `tolerance` of are dropped, and a track that never moves keeps one key. The
animation is added to the library at `out`, replacing one of the same name and keeping the
others.

Without a `model`, each face shape column becomes a track named as ARKit names the shape (the
column's name with a lower-case first letter). With one, each of the model's blend shapes the
recording drives gets a track, matched as [`XRFace3D`](scene-format.md#face-tracking)
matches them, with blended shapes filled in from the shapes recorded; `undriven` lists the
model's blend shapes it doesn't drive.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The recording (CSV), project path |
| `out` | string | `path` as `.anim.json` | The `.anim.json` library to write into |
| `name` | string | the file's name | The animation's name |
| `model` | string | | The face model whose blend shapes the tracks drive |
| `fps` | number above 0 | `60` | Frames a second of the `Timecode` column |
| `tolerance` | number, 0 or more | `0.005` | How far a dropped key may be from the line between those kept |

Needs: `edit`, `filesystem`. Undo puts the library back as it was.

```json
{"path": "capture/talk.csv", "model": "models/face.gltf", "out": "anim/face.anim.json"}
```

```json
{"animation":"talk","frames":31,"keys":22,"length":0.5,"out":"anim/face.anim.json",
 "skipped":["BlendShapeCount","HeadYaw","HeadPitch","HeadRoll"],"tracks":2}
```

```
/path: line 3's JawOpen "x" isn't a number
```

[`examples/face-capture`](../../examples/face-capture/) imports a recording and plays it.

### animation.seek

Moves an entity's `Animator` to a time or a [marker](scene-format.md#cinematics) and sets what its
tracks set there at once: the values of its value and bezier tracks, and
for each animation track the animation its last key at or before the time started, on the track's
target, moved to where it would be and set in turn. Event tracks wait for playback, and `playing`
stays as it was. Use it to check a cutscene's shot, then `frame.capture` it. It records one undo
step.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `Animator` |
| `time` | number | | Seconds into the animation. Give `time` or `marker` |
| `marker` | string | | One of the animation's markers |
| `animation` | string | the player's | Switch the player to this animation first |

Needs: `edit`.

```json
{"id": "director", "marker": "close_up"}
```

```json
{"animation":"intro","time":4}
```

An unknown animation or marker fails with the closest name (`/animation`, `/marker`), and a time
past the animation's length with `/time`. A model library's animations have no markers.

### animation.tree

Returns an [animation tree](scene-format.md#animation-trees)'s parameters: those games set,
each with its `default` and `doc`. Given an entity, each also has the `value` its
`AnimationGraph` plays with, and the reply adds `state`, what the tree's nodes keep as they play
(each node's timings left out; a state machine's `playback` has its `current` state), `playing`,
the animations its last tick played with their times and weights, and `invalid` when it played
nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity with an `AnimationGraph`. Give `id` or `path` |
| `path` | string | | A `.animtree.json` file |

Needs: `read`.

```json
{"id": "arm"}
```

```json
{"parameters":{"shot/request":{"default":"none","doc":"\"fire\" plays the shot, \"abort\" stops it, \"fade_out\" fades it out; the tree sets it back to \"none\".","value":"none"},"speed/scale":{"default":1,"doc":"How fast its input plays; negative plays backward.","value":1}},"playing":[{"animation":"Wave-loop","time":0.5833,"weight":1},{"animation":"Point","time":0.0833,"weight":0.3333}],"state":{"point/backward":false,"shot/active":true,"shot/fade_in_remaining":0.1167,"shot/fade_out_remaining":0,"shot/internal_active":true,"shot/time_to_restart":-1,"wave/backward":false}}
```

Numbers are rounded to four decimals. An entity with no `AnimationGraph`, or whose `root` is
empty or doesn't load, fails at `/id`.

### animation.set_parameters

Sets parameters of an entity's `AnimationGraph`, and returns
those that changed. Each value is checked against its node first, so a bad one changes nothing:
a number for an amount or a scale, a OneShot `request` of `"none"`, `"fire"`, `"abort"` or
`"fade_out"`, a Transition `transition_request` naming one of its inputs, a state machine's
`travel` or `start` naming one of its states (`"group/state"` in a grouped one), a 2D blend
position of `[x, y]`. `null` resets a parameter to its default.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `AnimationGraph` |
| `parameters` | object | required | Values by parameter, at least one |

Needs: `edit`.

```json
{"id": "arm", "parameters": {"speed/scale": 2, "shot/request": "fire"}}
```

```json
{"changed":{"shot/request":"fire","speed/scale":2},"id":"arm"}
```

A parameter the tree hasn't fails with `-32001` at `/parameters/<name>` with "did you mean",
and one the tree keeps in `state` (as `shot/active`) or a value its node doesn't take with
`-32602`.

### motion_matching.get

Returns how a [`MotionMatcher3D`](scene-format.md#built-in-components) searches (see
[motion matching](animation.md#motion-matching)): its database's `frames` and `dimensions`, what
it `playing` (with `previous` and `blend` while it blends, and the last search's `cost`), and the
`matches`, the frames nearest what it is asked now, nearest first. Each match has its
`animation`, `time` and `cost`, and `pose_cost`, the part of the cost from the pose; the rest is
the path's. Give `velocity` or `facing` to see what it would pick for another path: a check
before setting them. The database is built afresh, so a change to the matcher's settings shows at
once.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `MotionMatcher3D` |
| `velocity` | array | its `velocity` | `[x, y, z]` meters a second to search for, in the entity's space |
| `facing` | array | its `facing` | `[x, y, z]`, the way to face |
| `count` | integer | `5` | How many matches, 1 to 64 |
| `database` | boolean | `false` | Also list its `animations`, each with `name`, `length`, `loop` and `frames` |

Needs: `read`.

```json
{"id": "walker", "count": 1}
```

```json
{"dimensions":30,"facing":[0,0,0],"frames":205,"matches":[{"animation":"Run-loop","cost":0.0251,"pose_cost":0.0251,"time":0.1667}],"playing":{"animation":"Run-loop","blend":0.5833,"cost":0,"previous":"Walk-loop","time":0.15},"velocity":[0,0,4]}
```

Numbers are rounded to four decimals. With nothing playing, the pose is left out of the search
and `playing` is `null`. An entity with no `MotionMatcher3D`, or one whose library doesn't load or
whose `root`, `bones` or `animations` the model hasn't (with "did you mean"), fails at `/id`.

## Tile maps

These commands edit an entity's [`TileLayer2D`](scene-format.md#tile-map-layers) through its
[tile set](scene-format.md#tile-sets), and write its cells back in canonical form. Each takes
the cells as `cells`, a list of `[column, row]` (up to 4096), or `rect`,
`[column, row, width, height]` (up to 65536 cells); give one. Columns and rows are from -32768 to
32767. A layer whose tile set doesn't load, or whose legend or rows are wrong, fails with `path`
`/id` and the message names the bad value, as `"map"'s TileLayer2D/rows/2: ...`.

### model.inspect

Returns what a [model](scene-format.md#models) holds, as a `Model3D` draws it, without
drawing it: its meshes, materials, images, the nodes that place its meshes, its skins and
animations, and its bounds.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A `.gltf`, `.glb`, `.obj`, `.fbx`, `.blend` or `.model.json` file, a recipe's [variant](scene-format.md#variants-and-quality-tiers) after `::`, or a mesh gameplay code [made](scene-format.md#made-textures-and-meshes) (`made:<name>`) |
| `id` | string | | Or an entity whose `Model3D` draws a model |
| `brief` | boolean | `false` | Only what it takes to place the model, as below |

Give `path` or `id`. Needs: `read`.

```json
{"path": "models/house.gltf"}
```

```json
{"bounds":{"max":[1.15,2.2,0.95],"min":[-1.15,0,-0.95]},"images":[],"materials":[{"name":"Plaster","standard":{"albedo_color":[0.9261,0.8756,0.7736,1],"roughness":0.9}},{"name":"Tiles","standard":{"albedo_color":[0.7977,0.3656,0.2717,1],"roughness":0.7,"vertex_color_use_as_albedo":true}},{"name":"Wood","standard":{"albedo_color":[0.4845,0.3318,0.206,1],"cull_mode":"disabled","roughness":0.8}}],"meshes":[{"materials":[0],"name":"Walls","triangles":8,"vertices":16},{"materials":[1],"name":"Roof","triangles":6,"vertices":18},{"materials":[2],"name":"Door","triangles":2,"vertices":4}],"parts":[{"mesh":0,"node":"Walls"},{"mesh":1,"node":"Roof"},{"mesh":2,"node":"Door"}]}
```

- Each mesh lists the material of each of its surfaces, by index into `materials`, or `-1` for
  the default material, and counts their vertices and triangles.
  `lods`, for a mesh whose surfaces have [LODs](scene-format.md#mesh-lods), counts its
  triangles at each coarser LOD, a surface with fewer counted at its coarsest.
  `blend_shapes`, for a mesh with [blend shapes](scene-format.md#blend-shapes), gives each
  shape's value at rest by name.
- Each material has the `Surface3D` fields that differ from the defaults, as the import
  sets them, and `textures`: the index into `images` its `albedo`, `metallic`, `roughness`,
  `normal` and `emission` textures sample (a glTF model's metallic and roughness are one image).
- Each image is the `path` of a file beside the model, or the `size` of one inside it.
- `parts` are the meshes the model draws: each with the scene node that places it, in tree order
  (an OBJ model's objects, in the file's order), and the index into `skins` of the skin that
  deforms it, if one does.
- `skins` and `animations` are there only for a model that has them: each skin's name and how
  many joints it has, and each [animation](scene-format.md#skeletons-and-model-animations)'s
  name, length in seconds, `loop` if it loops and how many tracks it has (a blend shape's
  track counted with the rest).
  [`skeleton.get`](#skeletonget) lists the bones.
- `bounds` are the corners of the box the parts fill at rest, in the model's own meters.
- `collision` is there only for a model with [collision](scene-format.md#model-collision): each
  shape's `name`, `shape` (`"convex"` or `"trimesh"`), and how many `points` and `triangles` it
  has.

With `brief`, it describes the model in a few numbers and names instead, so an agent can place
it, and things on it, without drawing it:

```json
{"path": "props/cabinet.model.json", "brief": true}
```

```json
{"materials":["pine","brass"],"parts":[{"center":[0,0.5,0],"materials":["pine"],"name":"body","size":[0.8,1,0.45],"triangles":28},{"center":[0,0.5,0.26],"materials":["pine","brass"],"name":"door","size":[0.8,1,0.08],"triangles":80}],"pivot":[0.5,0,0.4286],"points":[{"name":"handle","part":"door","position":[0.33,0.5,0.3]},{"name":"top","position":[0,1,0]}],"size":[0.8,1,0.525],"triangles":108}
```

- `size` is the bounds' size in meters, and `pivot` where the model's origin is in them on each
  axis, from 0 at the low side to 1 at the high one (0.5 on an axis the model is flat in):
  `[0.5, 0, 0.5]` stands on its origin, centered.
- `materials` are the materials' names (`""` for one without), and each part's `materials` those
  its surfaces use.
- Each part is the node placing a mesh, with the `center` and `size` of what it draws at rest, in
  the model's space, and its triangles.
- `points` are the model's attachment points in an imported scene: nodes that place no mesh, have
  no children and are no skin's joint, such as a glTF file's empty nodes or a [recipe's
  points](scene-format.md#model-recipes). Each has its `position` and `rotation` (left out when
  zero) at rest in the model's space, and the `part` above it that it moves with. A
  [`BoneSocket3D`](scene-format.md#bone-attachments)'s `bone_name` follows one, and a
  `Skeleton3D` turns a part by its name.
- `animations` are the names of its animations, for a model with any.
- `blend_shapes` are the names of its meshes' [blend shapes](scene-format.md#blend-shapes), for
  a model with any.
- `collision` lists its [collision](scene-format.md#model-collision) shapes, as the full form
  does, for a model with any. Collision nodes aren't `points`.

A model that doesn't load is an error at `/path` (or `/id`) saying why, as
[`scene validate`](cli.md#scene-validate) reports it.

### model.cleanup

Makes a generated or imported [model](scene-format.md#models) game-ready, as an artist's last pass
before it goes into a game, and writes it as one `.glb` file holding its buffer and images. The
steps run in this order:

1. `up` turns the axis the file calls up to y.
2. `delight` takes the light baked into its albedo textures out of them, as Unity's
   De-Lighting tool does for scans: each texel the surfaces cover is placed on the model, the sky
   each place sees is traced against the model (16 rays, as far as half its size), the ambient
   and directional light that best explain the texels' brightness are fitted by least squares, and
   each texel is divided by that light, by `delight` of the way. A texture lit evenly, or on
   surfaces all facing one way, is left alone; an image another of a material's slots samples is
   kept, and the albedo gets a copy.
3. `triangles` simplifies each surface to its share of the budget with meshoptimizer's
   simplifier, then makes the result's [LODs](scene-format.md#mesh-lods).
4. `scale`, or `height`, sizes it.
5. `pivot` moves it so its origin is at that point of its box.
6. With `uvs`, each surface whose vertices all share one texture coordinate (none, in effect) is
   unwrapped with xatlas, as lightmap UVs are, one surface at a time. With `replace_uvs`, every
   surface of every mesh is given new coordinates, replacing any it has, from one unwrap of the
   whole model: all of them lie in one atlas at one texel scale, read from the positions the
   model's parts put them at, so textures painted or baked over the model (`paint.bake` merges
   every surface into one set of textures) cover each part once. A mesh drawn by several parts
   is unwrapped once, where its first part puts it, and its copies share its texels.
7. `collision` makes what it collides as from the triangles it draws, as one of these shape types:
   `"trimesh"` the triangles, `"convex"` one convex hull of at most 32 corners, `"decompose"` convex
   hulls from V-HACD 4, the same hulls on every platform. It replaces the
   [collision](scene-format.md#model-collision) the model had; without it, that collision is turned,
   sized and moved with the model.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The model: a `.gltf`, `.glb`, `.obj`, `.fbx`, `.blend` or `.model.json` file |
| `out` | string | `path` as `.glb` | The `.glb` file to write |
| `up` | string | `"y"` | The axis up is along in the file: `"y"`, `"-y"`, `"x"`, `"-x"`, `"z"` (most CAD tools, and Blender without glTF's conversion) or `"-z"` |
| `scale` | number | | Its size times this: `0.001` for a model in millimeters |
| `height` | number | | Or make it this many meters tall, after `up`; not with `scale` |
| `pivot` | array | | Where its origin goes in its box, 0 to 1 on each axis, as `model.inspect`'s brief `pivot`: `[0.5, 0, 0.5]` stands it on the ground, centered |
| `triangles` | integer | the storyboard's | The most triangles it may have, 0 for no limit; left out, the tightest [budget](storyboard-format.md#checks) covering `out` that sets `triangles` |
| `uvs` | boolean | `true` | Unwrap surfaces without texture coordinates |
| `replace_uvs` | boolean | `false` | Give every surface new texture coordinates in one atlas shared by the whole model, replacing any it has, with its tangents made again, so painted textures cover each part once; implies `uvs` |
| `collision` | string | | Collision to make: `"trimesh"`, `"convex"` or `"decompose"` |
| `max_hulls` | integer | `16` | The most hulls `"decompose"` makes, 1 to 256; only with it |
| `delight` | number | `0` | How much of the light baked into its albedo textures to take out, 0 to 1: 1 for scans and generated models lit in their textures |

Needs: `edit`, `filesystem`. Undo takes the file back. Models with skins or animations are refused
for now, as are a budget the simplifier can't get under (`/triangles`, or `/out` for the
storyboard's) and a `height` for a model flat along y; so are `"convex"` and `"decompose"` for
a model flat in some direction, which makes no hull (`/collision`), and a texture `delight`
can't read (`/delight`).

```json
{"path": "source/boulder.model.json", "out": "props/boulder.glb", "height": 0.8, "pivot": [0.5, 0, 0.5]}
```

```json
{"budget":"budget/props","out":"props/boulder.glb","pivot":[0.5,0.0,0.5],"size":[1.3899,0.8,0.9976],"triangles":[3968,600]}
```

`triangles` are the model's before and after, counting each mesh once for every part that draws
it; `budget` is the storyboard entry the limit came from; `size` and `pivot` are the result's, as
`model.inspect`'s brief form gives them; `unwrapped` counts the surfaces given texture
coordinates, when there are any, and `shared` the meshes drawn by several parts that `replace_uvs`
unwrapped once; `collision` counts the result's collision shapes by kind, as
`{"convex": 6}`, when it has any; `delit` counts the textures `delight` changed and `light` is
the direction the light it took out came from, in the result's space, when it found one; and
`unchanged` is `true` when `out` already held the same bytes.

### model.bake_maps

Bakes a [model](scene-format.md#models)'s mesh maps, as Substance Painter's mesh map baker does:
what its shape says about each texel of its texture, written as PNG files in its texture
coordinates for [texture graphs](scene-format.md#texture-graphs) to read with `image` nodes and mask
with. Rays trace on the GPU with `"device": "gpu"` where one traces rays, and on the CPU, its twin,
elsewhere; both give the same maps but for rounding.

| Map | What a texel holds |
| --- | --- |
| `ao` | Ambient occlusion: the share of rays about the normal that meet nothing within `occlusion_distance`, 1 open, 0 shut in |
| `curvature` | 0.5 flat, toward 1 on convex edges and 0 in concave corners: the angles of the edges within `curvature_radius`, by their length and nearness |
| `thickness` | How far rays into the mesh (about the opposite of the normal) go before leaving it, over `thickness_distance` |
| `sky` | The share of rays about the normal that go up and reach the sky: 1 on a top face, 0.5 on a wall, 0 underneath |
| `world_normal` | The normal in the model's space, as rgb = n / 2 + 0.5 |
| `position` | The point in the model's box (`position_box`), from its min (0) to its max (1) |
| `part_id`, `material_id` | A color for each part (node) and material, listed in `parts` and `materials` |
| `height` | With `high`: how far the high surface lies above (over 0.5) or below the low one, 0 and 1 at `cage_distance` |
| `normal` | With `high`: the high surface's normal in the low one's tangent frame, OpenGL style (green up), as material normal maps are read |

With `high`, a detailed model, each texel of `path`'s surface sends a ray from `cage_distance` out
along its normal to as far in, and the other maps come from the high surface where it first meets
it; a texel whose ray meets nothing keeps `path`'s own surface and counts in `missed`. Each island
of texels grows by `padding` into the empty ones around it, which stay transparent. The folder's
`maps.json` keeps the bake's hash (the meshes and the params but `out` and `device`) and its
result: the same call again returns that result with `"cached": true` and bakes nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The model to bake into: `.gltf`, `.glb`, `.obj`, `.fbx`, `.blend` or `.model.json` (a variant after `::`) |
| `high` | string | | A detailed model to bake from; needed for `height` and `normal` |
| `maps` | array | all | The maps to bake; all of them by default, `height` and `normal` only with `high` |
| `size` | integer | `1024` | Texels wide and high, 16 to 8192 |
| `uv` | string | `"uv"` | The texture coordinates to bake into: `"uv"` or `"uv2"` |
| `rays` | integer | `32` | Rays a texel traces for each of `ao`, `sky` and `thickness`, 1 to 1024 |
| `occlusion_distance` | number | a quarter of the size | How far an occluding surface may be, in the model's units; size is the diagonal of the models' box |
| `thickness_distance` | number | half the size | The most thickness measured |
| `curvature_radius` | number | a fiftieth of the size | How far around a point curvature looks |
| `cage_distance` | number | a twentieth of the size | How far out from `path`'s surface and in rays look for `high`'s |
| `padding` | integer | `4` | Texels each island grows, 0 to 64 |
| `out` | string | `path` without its extensions, plus `.maps` | The folder to write `<map>.png` files and `maps.json` into |
| `device` | string | `"cpu"` | `"gpu"` traces on a GPU that traces rays, else the CPU, and returns which did as `device` |

Needs: `edit`, `filesystem`. Undo takes the files back. A map that needs `high` without it is
refused (`/maps/<n>`), as is a model whose texture coordinates cover no texel (`/path`): bake into
the other set, or give it some (`model.cleanup` unwraps surfaces without them).

```json
{"path": "props/crate.obj", "high": "props/crate_high.obj", "size": 256}
```

```json
{"coverage":0.616,"files":["props/crate.maps/ao.png","props/crate.maps/curvature.png","props/crate.maps/thickness.png","props/crate.maps/sky.png","props/crate.maps/world_normal.png","props/crate.maps/position.png","props/crate.maps/part_id.png","props/crate.maps/material_id.png","props/crate.maps/height.png","props/crate.maps/normal.png"],"height_range":0.052,"materials":[{"color":"#f25555","name":"wood"},{"color":"#5583f2","name":"iron"}],"missed":0.0,"out":"props/crate.maps","overlap":0.0,"parts":[{"color":"#f25555","name":"crate"}],"position_box":{"max":[0.3,0.6,0.3],"min":[-0.3,0.0,-0.3]},"size":[256,256],"stats":{"ao":[0.251,0.964,1.0],"curvature":[0.502,0.587,1.0],"height":[0.357,0.41,0.502],"sky":[0.0,0.483,1.0],"thickness":[0.012,0.459,0.922]}}
```

`files` lists every map written (`maps` names them by map). `coverage` is the share of texels a
triangle covers, `overlap` the share of those more than one
covers, where the maps show only one surface, and `missed` the share whose ray met no high
surface. `stats` gives each gray map's `[min, mean, max]` over the covered texels, 0 to 1, so an
agent can tell what a map holds without looking at it. `warnings` say when texture coordinates
overlap or many rays missed, and what to change.

### model.retarget

[Retargets](scene-format.md#retargeting) a rigged humanoid to the engine's humanoid skeleton profile
with a bone map and its default options, and writes it as one `.glb` file with its skins and
animations: the nodes above the skeleton fold into it, the mapped bones take the profile's
names, and their rests turn to lie as the profile's do, with the skin and animations turned to
match, so the model looks and moves as it did and animations of every retargeted humanoid play
on it. The bone map is guessed from the bones' names and places;
`bone_map` changes it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The rigged model: a `.gltf`, `.glb`, `.fbx` or `.blend` file with a skin |
| `out` | string | `path` as `.glb` | The `.glb` file to write |
| `bone_map` | object | | Changes to the guessed map: a profile bone (`"LeftUpperArm"`) to the model's bone, or to `""` to leave it unmapped |
| `fix_silhouette` | boolean | `false` | Turn bones pointing more than 15 degrees from the profile's T-pose toward it first, as for an A-pose |

Needs: `edit`, `filesystem`. Undo takes the file back. A model without a skin is refused at
`/path`; a profile bone that doesn't exist, or a bone the model hasn't, at its key in `bone_map`,
with the closest name; and a bone mapped twice at `/bone_map`.

```json
{"path": "source/knight.glb", "out": "characters/knight.glb", "fix_silhouette": true}
```

```json
{"bone_map":{"Chest":"chest","Head":"head","Hips":"hips","LeftUpperArm":"upper_arm_L","...":"..."},"motion_scale":0.8,"out":"characters/knight.glb"}
```

`bone_map` is the map it used; `missing` lists the profile's required bones it leaves out
(`Hips`, `Spine`, `Head` and each side's shoulder, upper and lower arm, hand, upper and lower leg
and foot), `unmapped` the skeleton's bones no profile bone names, and `moved_aside` the nodes
renamed to make way, by their new names; each only when there are any. `motion_scale` is the
hips' height, by which animations' positions scale when they play on another model.

### model.export

Writes a model as one `.glb` file with its nodes, meshes, materials, images, skins and animations,
so another tool can open it: any model file, a character, creature or vehicle recipe, or a recipe's
variant (`props/crate.model.json::broken`). A generated character leaves the engine this way, with
its rig and its idle, walk, hand-pose and jaw clips.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The model: a `.gltf`, `.glb`, `.obj`, `.fbx`, `.blend`, USD or Alembic file, a `.model.json` file, a `.character.json`, `.creature.json` or `.vehicle.json` recipe, or a recipe's variant after `::` |
| `out` | string | `path`'s file as a `.glb`, with a variant's name before the extension | The `.glb` file to write, not the model's own |

Needs: `read`, `edit`, `filesystem`. Undo takes the file back; writing the same bytes again changes
nothing (`unchanged`), and a dry run writes nothing and lists the file it would. A `path` that isn't
a model, or doesn't load, is refused at `/path`, and an `out` that isn't a `.glb` file, leaves the
project or is the model's own file at `/out` (a `.glb` given with no `out` is its own file: give
another `out`, so an artist's file isn't rewritten). In a `batch`, the model is built from what the
batch has staged, so a recipe an earlier command (such as `character.generate`) wrote is the one
exported, not the file on disk; nothing is loaded into the session's assets.

```json
{"path": "characters/ada.character.json"}
```

```json
{"animations":["relaxed_left","fist_left","grip_left","point_left","relaxed_right","fist_right","grip_right","point_right","jaw_open","idle-loop","walk-loop"],"bytes":8119136,"files":[{"bytes":8119136,"hash":"af2645a50d20","path":"characters/ada.glb"}],"left_out":[],"nodes":71,"out":"characters/ada.glb","skins":1,"triangles":34472}
```

The reply describes the file, read back from what was written: `triangles`, `nodes` and `skins` are
counts, `bytes` its size and `files` what was written (`path`, `bytes` and the first 12 hex digits
of its SHA-256 `hash`). `animations` names the animations as the file holds them: a looping one is
written with `-loop` on its name (`idle-loop`, `walk-loop`), as Godot's importer expects, so other
tools loop it, and SlashEngine's own reader loops a clip named that way too. `left_out` names what
the model's entity would draw that a model file can't hold: `["hair"]` for a character recipe that
names a groom, whose strands a `Hair3D` grows when the character is placed (the file keeps
the scalp; a recipe's `::skeleton` and `::muscles` forms draw no hair). A character's expression
shapes are blend shapes in the file, which makes it large (about 8 MB for a character with a head
and teeth): a shape a surface doesn't move is written as an accessor with no data, as glTF allows.

### spline_mesh.get

Returns how a [`SplineMesh3D`](scene-format.md#spline-meshes) bends its model along its path,
bending it as drawing does: the path, the curve's length, the stretch it covers (`start` and `end`
meters), its `copies` and each one's length along the curve, the model's length along its
`forward_axis`, the bent mesh's vertices and triangles and its bounds in the path's space.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity with a `SplineMesh3D` |

Needs: `read`.

```json
{"id": "road"}
```

```json
{"bounds":{"max":[0.5,1,0],"min":[-0.5,1,-9]},"copies":5,"copy_length":1.8,"curve_length":9,"end":9,"model_length":2,"path":"road","start":0,"triangles":10,"vertices":20}
```

It fails with `path` `/id` for an entity with no `SplineMesh3D`, no `mesh`, no path, a model that
doesn't load, or a bend that can't be made (as drawing reports it).

### skeleton.get

Returns the bones of the model an entity's `Model3D` draws, and the
[animations posing them](scene-format.md#skeletons-and-model-animations): its `Animator`'s
animation from a model, then its `Skeleton3D`, then its [IK modifiers](scene-format.md#ik-modifiers).
Bones named get their pose as it is drawn. Given a [`Skeleton2D`](scene-format.md#2d-skeletons), it
returns that skeleton's bones instead (below).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity whose `Model3D` draws a model, or a `Skeleton2D` |
| `bones` | array of strings | the tree | Bones to pose (2D: their entity IDs) |

Needs: `read`.

```json
{"id": "arm", "bones": ["Lower"]}
```

```json
{"bones":[{"name":"Lower","parent":"Upper","position":[0,1,0],"rotation":[0,0,1.5708],"scale":[1,1,1],"world_position":[2,1,0]}],"clips":[{"animation":"Bend","time":1}],"model":"models/arm.gltf"}
```

- Without `bones`, `bones` is every bone with its `parent` (left out for a root), parents first,
  and no poses: the names `Skeleton3D` and animations use.
- A posed bone's `position`, `rotation` (radians, as `Transform3D`'s and `Skeleton3D`'s) and
  `scale` are in its parent's space; `world_position` is where it is in the world.
- `clips` are the animations posing the model, each with its `time`, its `weight` when an
  `AnimationGraph` blends several, and, when it comes from another model, that `model`.

A bone the model hasn't fails at `/bones/<n>` with "did you mean", and an entity that draws no
model, or a model with no nodes (an OBJ model), at `/id`.

For a `Skeleton2D`, `bones` is each `Bone2D` in its tree, parents first, with its `id` and its
`parent` bone (left out for one with none); a bone named in `bones` also gets its `rest` and `pose`
(`position` and `rotation` in the skeleton's space) and its `tip`, where its length reaches at
rest. `polygons` lists the `Polygon2D`s it bends.

```json
{"bones":[{"id":"upper"},{"id":"lower","parent":"upper","pose":{"position":[50,0],"rotation":1.571},"rest":{"position":[50,0],"rotation":0},"tip":[100,0]}],"polygons":["skin"]}
```

### skeleton.bind

Binds `Polygon2D`s to a [`Skeleton2D`](scene-format.md#2d-skeletons) so its bones bend them: sets
each `Bone2D`'s rest to its pose, then weights each polygon's points to the bones nearest them and
sets the polygon's `skeleton`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `Skeleton2D` |
| `polygons` | array of strings | those it bends | IDs of `Polygon2D`s to bind |
| `rest` | boolean | `true` | Sets each bone's rest to its pose first |
| `weights` | boolean | `true` | Weights the points; `false` only sets the polygons' `skeleton` |
| `bones_per_point` | integer 1 to 4 | 2 | Bones each point follows, nearest first |

Needs: `read`, `edit`.

```json
{"id": "arm", "polygons": ["skin"]}
```

```json
{"polygons":[{"bones":["upper","lower"],"id":"skin","points":6}],"rested":2}
```

- A point's weights add to 1, kept to 3 places: each of its nearest bones weighs it by the inverse
  fourth power of its distance (plus a pixel) to the bone's segment, from its origin to its tip.
  Bones that weigh no point are left out of `bone_weights`.
- `rested` is how many bones had their rest set; it is left out with `rest` false.
- An entity with no `Skeleton2D`, or a skeleton with no bones, fails at `/id`; a polygon ID that
  isn't one at `/polygons/<n>`.

### solid.get

Returns the mesh a [CSG root](scene-format.md#csg-shapes) makes from the shapes under it: its
size, its surfaces by material and what couldn't be made.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | A CSG root: a CSG shape whose parent isn't one |

Needs: `read`.

```json
{"id": "house"}
```

```json
{"aabb":{"max":[1.8,2.5,1.7],"min":[-1.8,-1.2,-1.7]},"surfaces":[{"material":{"albedo_color":[0.9,0.85,0.7,1]},"triangles":32},{"material":{"albedo_color":[0.45,0.3,0.2,1]},"triangles":34},{"triangles":36},{"material":{"albedo_color":[0.7,0.2,0.15,1]},"triangles":14}],"triangles":116,"vertices":196,"volume":15.6585}
```

- `aabb` and `volume` (cubic meters) are in the root's own space; an empty result has a zero box
  and volume. A subtraction that cut nothing leaves the volume as it was.
- `surfaces` are in the order their materials first appear. Each has its triangles and the
  `material` it draws with: the `Surface3D` fields that differ from the defaults, or
  `model` and `model_material` for a `SolidMesh3D` model's own material, or neither for the default
  material.
- `problems` are there only when a shape under the root couldn't be made or the result is empty,
  each with its entity's `id`, the `path` of the bad field and a `message`, as
  [`scene validate`](cli.md#scene-validate) reports them.

A shape under a root fails at `/id`, naming the root to ask for instead, and so does an entity
with no CSG shape.

### path.get

Returns a [`Spline2D`'s or `Spline3D`'s](scene-format.md#paths) curve, baked into points: its
length, the position and rotation at offsets along it and the point of it nearest to another,
so an agent can place things along a route without a follower.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `Spline2D` or `Spline3D` |
| `offsets` | array of numbers | none | Distances along the curve to sample, kept on it |
| `ratios` | array of numbers | none | Fractions of its length to sample, after `offsets` |
| `closest_to` | `[x, y]` or `[x, y, z]` | none | Also return the curve's nearest point to this |
| `cubic` | boolean | `false` | Cubic interpolation between baked points, as a follower's `cubic_interp` |
| `global` | boolean | `false` | Positions, rotations and `closest_to` in the world's space rather than the path's |

Needs: `read`.

```json
{"id": "road", "ratios": [0.5], "closest_to": [130, 20]}
```

```json
{"points":2,"baked_points":15,"length":50,"samples":[{"offset":25,"position":[0,25],"rotation":1.5708}],"closest":{"offset":20,"position":[0,20]}}
```

- `points` is how many points the path has and `baked_points` how many it was baked into.
- Each sample has its `offset` and `position`. A `Spline2D`'s `rotation` is the angle in radians
  of the way it goes, as a `SplineFollower2D` that `rotates` turns. A `Spline3D`'s is the Euler angles
  with the tilt, as a `Transform3D`'s `rotation`, with
  its `up` vector and `tilt`.
- `closest` has the nearest point's `offset` along the curve and its `position`.

An entity with neither path fails at `/id`, and a `closest_to` with the wrong number of
coordinates at `/closest_to`.

### blockmap.set

Places one item of a [`BlockMap3D`'s](scene-format.md#grid-maps) mesh library in cells, turned by
an orientation, or erases them with `null`. Writes the map in canonical form and returns how many
cells changed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `BlockMap3D` |
| `cells` | array of `[x, y, z]` | | The cells, up to 4096. Give `cells` or `box` |
| `box` | `[x, y, z, width, height, depth]` | | Every cell in it, up to 65536 |
| `item` | string or `null` | required | An item of the library, or `null` to erase |
| `orientation` | integer | `0` | One of the 24 orthogonal orientations by index, `0` to `23`: `16`, `10` and `22` turn the item 90, 180 and 270 degrees about y |

Needs: `edit`. Walling off a room, from [examples/gridmap](../../examples/gridmap/):

```json
{"id": "level", "box": [2, 0, 0, 1, 1, 2], "item": "wall"}
```

```json
{"changed":2,"id":"level"}
```

An item the library doesn't have fails at `/item` with the closest name; a BlockMap3D with no
library at `/id`; and cells past -32768 to 32767 at `/cells` or `/box`.

```json
{"code":-32001,"data":{"path":"/item"},"message":"/item: the mesh library has no item \"wal\"; did you mean \"wall\"?"}
```

### blockmap.get

Returns a [`BlockMap3D`'s](scene-format.md#grid-maps) cells as its legend and floors of rows, the
names of its library's items and any `problems`; or, with `cells`, what each given cell holds and
its center; or, with `points`, the cells points are in and what they hold.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `BlockMap3D` |
| `cells` | array of `[x, y, z]` | | Up to 1024 cells |
| `points` | array of `[x, y, z]` | | Up to 1024 points |
| `global` | boolean | `false` | Centers and points in the world's space rather than the BlockMap3D's |

Needs: `read`.

```json
{"id": "level"}
```

```json
{"cells":24,"floors":[{"origin":[0,0],"rows":["ffffpp","ffffrp","ffwfff","ffwfff"],"y":0}],"items":["floor","platform","ramp","wall"],"legend":{"f":"floor","p":"platform","r":"ramp:10","w":"wall"}}
```

```json
{"id": "level", "points": [[5, 1, 1], [9, 1.5, 3]]}
```

```json
{"points":[{"cell":[2,0,0],"item":"wall"},{"cell":[4,0,1],"item":"ramp","orientation":10}]}
```

- `cells` counts the cells in use. `problems` are there only when cells can't be made, each with
  the `path` of the bad field and a `message`, as [`scene validate`](cli.md#scene-validate)
  reports them.
- Each cell or point has its `cell`, its `item` (`null` for an empty cell) and its
  `orientation` when it isn't `0`. A cell asked for by `cells` has its `center`.

### terrain.generate

Makes a [heightmap terrain's](scene-format.md#heightmap-terrains) heights from fractal Perlin
noise, as Terrain3D's generator: curved, shaped into an island or a canyon and eroded, or added to
the heights it has. Heights are in the heightmap's meters, before `map_scale.y`. Writes the
heightmap, widening `height_range` to whole meters that hold the heights, and returns the lowest
and highest.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `Terrain3D` |
| `seed` | integer | `0` | The noise's seed |
| `offset` | `[x, z]` | `[0, 0]` | Moves the noise by cells |
| `base_height` | number | `-50` | The lowest the noise goes |
| `height_range` | number | `150` | How far above `base_height` it reaches |
| `scale` | number | `100` | About how many cells one hill spans |
| `roughness` | number | `0.4` | How much each finer octave adds, `0` to `1` |
| `curve` | number | `1` | Raises heights from 0 to 1 to this power, so over 1 flattens valleys |
| `octaves` | integer | `6` | Layers of finer noise, `1` to `10` |
| `erosion_steps` | integer | `0` | Passes of erosion, wearing peaks down |
| `erosion_weight` | number | `0.5` | How much each pass wears |
| `erosion_slope_factor`, `erosion_slope_direction`, `erosion_slope_invert` | | `0`, `[0, 0]`, `false` | Erosion that runs one way, `[x, z]`, or against it |
| `dilation` | number | `0` | Grows plateaus instead of wearing peaks, `0` to `1` |
| `island_weight` | number | `0` | How much the edges fall away into an island |
| `island_sharpness` | number | `0` | How sharply its shore falls |
| `island_height_ratio` | number | `-1` | The edges' height, `-1` (lowest) to `1` (highest, a canyon) |
| `island_shape` | number | `0` | `0` round to `1` square |
| `additive` | boolean | `false` | Add the noise to the current heights |
| `noise` | string or object | | Noise in place of the Perlin noise: a noise texture's [`.texture.json`](scene-format.md#procedural-textures) file, or [FastNoiseLite settings](scene-format.md#noise) |

Needs: `edit`, `filesystem`. The same seed makes the same heights on every machine. From
[examples/terrain](../../examples/terrain/):

```json
{"id": "land", "seed": 4, "base_height": -6, "height_range": 40, "scale": 50, "island_weight": 1, "island_sharpness": 0.4}
```

```json
{"files":["terrain/land.height.png"],"heights":[-6,26.6482],"id":"land"}
```

With `noise`, the generator samples a [FastNoiseLite](scene-format.md#noise) a cell apart, in
place of Terrain3D's Perlin noise: normalized over the map, so heights fill `base_height` to
`base_height + height_range`, unless the file's `normalize` is off (then `-1` to `1` maps to the
range), and turned over when its `invert` is on. Tune the noise with
[`texture.generate`](#texturegenerate) and use the same file here. `scale`, `roughness` and
`octaves` then do nothing, `seed` replaces the noise's seed and `offset` adds to its; the curve,
the island and erosion shape it as before.

```json
{"id": "land", "noise": "terrain/dunes.texture.json", "base_height": 0, "height_range": 12, "island_weight": 1}
```

`height_range` is in the reply only when it widened. A terrain that can't be made (a map that
doesn't load, or a resolution Terrain3D refuses) fails at `/id` saying why, as
[`scene validate`](cli.md#scene-validate) reports it.

### terrain.import

Imports maps made in other tools into an `Terrain3D`, as Terrain3D's import dialog does: a
heightmap from World Machine, Gaea, World Creator or any tool that exports one, then a splat map
and a color map. Each goes into the terrain's own map files, which it must name.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | The entity with the `Terrain3D` |
| `heightmap` | string | | A project file of heights: a gray `.png` (16 bits, or 8), `.r16` or `.raw` (16-bit unsigned values), `.r32` (32-bit floats from `0` to `1`) or `.exr` (the first channel, in meters) |
| `min_height`, `max_height` | number | `0`, `400` | PNG and RAW: the heights of the lowest and highest values; `max_height` must be above `min_height` |
| `big_endian` | boolean | `false` | RAW: the values are big-endian |
| `splatmap` | string | | A PNG of texture weights, a channel each, at the terrain's resolution |
| `colormap` | string | | A PNG of colors at the terrain's resolution; alpha under `0.5` cuts a hole |

Needs: `edit`, `filesystem`. Give at least one file. A heightmap sizes the terrain as Terrain3D's
`_get_adjusted_map_size` does: each side's next power of two plus one, the smaller of the two,
from 65 to 4097. A larger file is cropped from its top left; a smaller one (a 1024 by 1024 file
makes a 1025 terrain) repeats its last row and column, where Terrain3D reads black. RAW files must
be square. PNG and RAW heights go from `min_height` to `max_height`, which becomes
`height_range`; EXR heights are meters as they are, and `height_range` becomes the whole meters
around them. Where the resolution changes, the splat and color maps the terrain has are stretched
to it, unless the call imports them too; the reply gives the new `resolution`, and `source_size`
when the file wasn't the terrain's size. From
[examples/procedural-imports](../../examples/procedural-imports/):

```json
{"id": "valley", "heightmap": "terrain/valley.r16", "min_height": -5, "max_height": 120, "splatmap": "terrain/valley_splat.png"}
```

```json
{"files":["terrain/valley.height.png","terrain/valley.splat.png"],"height_range":[-5,120],"heights":[-5,90.7046],"id":"valley","resolution":129}
```

Undo puts back the maps and the component. EXR files are read with tinyexr; a build made without
it says so.

### terrain.brush

Paints a [heightmap terrain](scene-format.md#heightmap-terrains) with a round brush at each point
in turn, as Terrain3D's painter. Writes the heightmap, splat map or color map it changes and
returns how many cells changed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `Terrain3D` |
| `mode` | string | required | `raise` or `lower` by `amount`, `smooth`, `flatten` to `height`, `level` to the mean under the brush, `splat` a texture, `color`, `hole` cuts holes and `unhole` fills them |
| `points` | array of `[x, z]` | required | Where each dab goes, up to 1024 |
| `radius` | number | `8` | From the middle to the edge |
| `falloff` | number | `0.5` | The outer part that eases to nothing, `0` to `1` |
| `opacity` | number | `1` | How strong each dab is, `0` to `1` |
| `amount` | number | `1` | `raise` and `lower`: meters at the middle |
| `height` | number | `0` | `flatten`: the height to go to |
| `texture` | integer | `0` | `splat`: which texture, `0` to `3` |
| `color` | `[r, g, b]` | `[1, 1, 1]` | `color`: from `0` to `1` |
| `slope` | `[min, max]` | `[0, 90]` | `splat` and `color`: only where the ground slopes between these degrees, easing off past them as Terrain3D's slope limit does |
| `global` | boolean | `false` | Points and lengths in the world's space rather than the terrain's entity's, for a terrain not tilted |

Needs: `edit`, `filesystem`. Leveling a plot at 5 meters:

```json
{"id": "land", "mode": "flatten", "points": [[40, 80], [48, 84]], "radius": 10, "height": 5}
```

```json
{"changed":128,"files":["terrain/land.height.png"],"heights":[-5.9998,26.6484],"id":"land"}
```

- Points and lengths are in the entity's space, so `map_scale` stretches them into cells.
- A height change returns the lowest and highest `heights` and widens `height_range` as
  [`terrain.generate`](#terraingenerate) does; heights are kept to the heightmap's 65536 steps.
- A dab that changes nothing returns `"unchanged": true` and writes nothing.

A misspelled `mode` fails at `/mode` with the modes it takes, and an entity with no `Terrain3D`
at `/id`.

### terrain.get

Returns a [heightmap terrain's](scene-format.md#heightmap-terrains) resolution, bounds, holes
and problems; or, with `points`, what the ground is at each.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `Terrain3D` |
| `points` | array of `[x, z]` | | Up to 1024 points over the ground |
| `global` | boolean | `false` | Points and results in the world's space rather than the terrain's entity's, for a terrain not tilted |

Needs: `read`.

```json
{"id": "land"}
```

```json
{"aabb":{"max":[128,-10,128],"min":[0,-10,0]},"resolution":65}
```

```json
{"id": "land", "points": [[64, 60], [44, 82]]}
```

```json
{"points":[{"color":[0.302,0.2706,0.2392],"normal":[-0.6823,0.4357,0.587],"position":[64,17.1946,60],"splat":[0,1,0,0]},{"color":[0.1765,0.3137,0.1059],"normal":[0,1,0],"position":[44,5.0004,82],"splat":[0.8235,0.1765,0,0]}]}
```

- `aabb` holds the terrain's heights in the entity's space (or the world's with `global`).
  `holes` counts the cells cut, and `problems` are there only when it can't be drawn, each with
  the `path` of the bad field and a `message`, as [`scene validate`](cli.md#scene-validate)
  reports them.
- Each point has the ground's `position` (its height between cells, as Terrain3D's
  `get_interpolated_height_at`) and `normal`, and, from the nearest cell, the four textures'
  `splat` weights (with more than one texture or a splat map), the `color` (with a color map),
  `hole: true` over a hole and `outside: true` past the edge, where it reads the nearest edge.

### tilemap.paint

Paints a terrain on cells and picks tiles for them and the terrain cells around them so their
edges connect. `null` erases the cells and fixes up their neighbors. Returns how many cells
changed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `TileLayer2D` |
| `cells` | array of `[column, row]` | | The cells to paint. Give `cells` or `rect` |
| `rect` | `[column, row, width, height]` | | Every cell in it |
| `terrain` | string or `null` | required | A terrain of the tile set, or `null` to erase |

Needs: `edit`.

```json
{"id": "ground", "rect": [2, 1, 8, 6], "terrain": "grass"}
```

```json
{"changed":48,"id":"ground"}
```

Each cell gets the tile of its terrain whose `peering` fits its neighbors best, first where its
own terrain stops and then which terrain lies beyond; empty cells count as no terrain, so
painting in empty space draws edges. Equal fits are picked by the cell's position, weighted by
`probability`, so the same paint gives the same tiles. An unknown terrain fails with the
closest name.

### tilemap.generate

Fills a rect of cells from noise, as terrains painted by thresholds: each cell's noise, from 0
to 1, picks the first band whose `below` it is under, then each band's terrain is painted on its
cells in turn, as [`tilemap.paint`](#tilemappaint) paints, or its tile is set, as
[`tilemap.set`](#tilemapset) sets. Returns how many cells changed and how many each band took.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `TileLayer2D` |
| `rect` | `[column, row, width, height]` | required | The cells to fill |
| `noise` | string or object | required | A `NoiseTexture2D`'s [`.texture.json`](scene-format.md#procedural-textures) file, or [FastNoiseLite settings](scene-format.md#noise) |
| `bands` | array | required | From low noise to high, 1 to 16 of them, each `{"below": <0 to 1>, "terrain": <name or null>}` or `{"below": ..., "tile": <tile or null>}` |

Needs: `edit`. From [examples/noise-maps](../../examples/noise-maps/):

```json
{"id": "sea", "rect": [0, 0, 24, 12], "noise": "islands.texture.json",
 "bands": [{"below": 0.5, "terrain": "water"}, {"terrain": "grass"}]}
```

```json
{"bands":[121,167],"changed":288,"id":"sea"}
```

Cells' noise is sampled at their columns and rows, normalized over the
rect and turned over by a file's `normalize` and `invert` as its texture is; inline settings are
normalized. Only the last band may leave out `below`, taking the rest; cells above every band's
`below` keep what they have. `null` erases. The same noise always fills the same cells, so a
seed makes a map again. Bands out of order, a band with neither a terrain nor a tile, and an
unknown terrain or tile fail with the band's path.

### tilemap.set

Sets cells to one tile, or erases them, without changing the tiles around them. Returns how
many cells changed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `TileLayer2D` |
| `cells` | array of `[column, row]` | | The cells to set. Give `cells` or `rect` |
| `rect` | `[column, row, width, height]` | | Every cell in it |
| `tile` | string or `null` | required | A tile by name or as `"source:column,row"`, then `:<alternative>` and `:<turns>` if any (`"slope:h"`, `"rock:1:hv"`), or `null` to erase |

Needs: `edit`.

```json
{"id": "ground", "cells": [[8, 2]], "tile": "rock"}
```

```json
{"changed":1,"id":"ground"}
```

An unknown tile or source fails with the closest name, and an unknown alternative with the ones
the tile has. Turns are `h` (flip left to right), `v` (top to bottom) and `t` (swap the axes),
each at most once and in that order; see [turned
cells](scene-format.md#alternative-tiles-and-turned-cells). The tile's collision polygons turn
with it.

### tilemap.get

Returns a layer's cells as rows of legend keys from an origin, with `.` for an empty cell: the
whole layer as stored, or a window of it in the layer's own keys. Given `cells`, it returns each
one's tile and [custom data](scene-format.md#tile-occluders-and-custom-data) instead.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `TileLayer2D` |
| `rect` | `[column, row, width, height]` | the whole layer | Only these cells |
| `cells` | array of `[column, row]` | | 1 to 1024 cells whose tiles and custom data to return. Not with `rect` |

Needs: `read`.

```json
{"id": "ground", "rect": [3, 2, 3, 3]}
```

```json
{"legend":{"G":"grass_n","a":"grass_s","b":"grass_w","c":"grass_e","j":"grass_in_se","k":"grass_in_sw","l":"grass_in_ne","m":"grass_in_nw","w":"water"},"origin":[3,2],"rows":["jak","cwb","lGm"]}
```

With `rect`, `origin` is the rect's top left, there is a row for each of its rows, and each row
ends at its last tile. `legend` holds only the keys the rows use.

With `cells`, in [examples/tile-data-and-occluders](../../examples/tile-data-and-occluders/):

```json
{"id": "ground", "cells": [[2, 3], [5, 3]]}
```

```json
{"cells":[{"cell":[2,3],"data":{"damage":10,"kind":"lava","speed":0.5},"tile":"lava"},{"cell":[5,3],"data":{"damage":0,"kind":"stone","speed":1.0},"tile":"floor"}]}
```

Each cell has its `tile` as a legend would name it, or `null` when empty, and `data`, its value
in every custom data layer of the tile set, the layer type's default where the tile sets none.
A tile set with no custom data layers gives no `data`.

### tilemap.convert

Turns cells into the points at their centers, or points into the cells they are in,
through the layer's `Transform2D` (and its parents'). Points
are in the canvas the layer draws in: the world's, unless the layer is in a `ScreenLayer`. Cells
need not hold a tile. For squares the answer is plain arithmetic; for diamonds and hexagons this
is how an agent finds where a cell is drawn or which cell a click landed in
([tile shapes](scene-format.md#tile-shapes)).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `TileLayer2D` |
| `cells` | array of `[column, row]` | | Up to 1024 cells: returns `points`, their centers |
| `points` | array of `[x, y]` | | Up to 1024 points: returns `cells`, the cells they are in |

Needs: `read`. Give `cells`, `points` or both.

```json
{"id": "board", "points": [[136, 149], [136, 156]]}
```

```json
{"cells":[[3,0],[3,1]]}
```

The two points lie either side of the slanted edge between two hexagons of
[examples/isometric-and-hex-tiles](../../examples/isometric-and-hex-tiles/).

## Physics

Questions about the scene's [2D physics](scene-format.md#2d-physics) bodies and areas.
They see the world as the last step left it, plus
any bodies added, moved or removed since. The examples are the scene of
[examples/physics-2d](../../examples/physics-2d/) after six seconds, with the hero standing at
(420.3, 189) on the hill.

The same commands ask [3D physics](scene-format.md#3d-physics) when given points of three
numbers (`[x, y, z]`), a `Collider3D` shape or an entity with a 3D body; their answers then
have three-number points, normals and gravity, in meters.

`physics.raycast` and `physics.overlap` take the same filter:

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `collision_mask` | integer | `4294967295` | Look only in these physics layers, as bits; the default is all of them |
| `exclude` | array of strings | `[]` | Entity IDs to leave out |
| `collide_with_bodies` | boolean | `true` | Find bodies |
| `collide_with_areas` | boolean | `false` | Find areas |

### physics.raycast

Returns the first body (or area, with `collide_with_areas`) that a ray from `from` to `to`
hits: its ID, the point, the surface normal there and the fraction of the way the ray got. `hit`
is `null` if it hits nothing. A ray that starts inside a shape doesn't hit that shape. A ray that
hits a [tile map layer's](scene-format.md#tile-collision) tile also gives the `cell` it hit, as
`[column, row]`, and one that hits a [`BlockMap3D`](scene-format.md#grid-maps) gives the `cell` as
`[x, y, z]` and the `item` in it. A body with a
[physics material](scene-format.md#physics-materials-and-fields) that names a surface gives it
as `surface`, and one that hits a [foliage](scene-format.md#foliage) instance gives the
`instance` it hit as `[group, index]`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `from` | `[x, y]` or `[x, y, z]` | required | Where the ray starts |
| `to` | `[x, y]` or `[x, y, z]` | required | Where it ends, with as many numbers as `from` |

Needs: `read`. Straight down from the hero:

```json
{"from": [420, 189], "to": [420, 300], "exclude": ["hero"]}
```

```json
{"hit":{"fraction":0.1441,"id":"hill","normal":[0,-1],"point":[420,205]}}
```

Numbers are rounded to four decimals. A ray down onto a tile map layer, from
[examples/tile-collision](../../examples/tile-collision/):

```json
{"hit":{"cell":[4,6],"fraction":0.75,"id":"level","normal":[0,-1],"point":[72,96]}}
```

In 3D, a ray across a 1-meter crate at the origin, standing 2 meters up:

```json
{"from": [0, 2, 5], "to": [0, 2, -5]}
```

```json
{"hit":{"fraction":0.45,"id":"crate","normal":[0,0,1],"point":[0,2,0.5]}}
```

Straight down onto a BlockMap3D's ramp, from [examples/gridmap](../../examples/gridmap/):

```json
{"hit":{"cell":[4,0,1],"fraction":0.6667,"id":"level","item":"ramp","normal":[-0.7071,0.7071,0],"point":[9,1,3]}}
```

Down onto an oak crate, from [examples/physics-fields](../../examples/physics-fields/):

```json
{"hit":{"fraction":0.38,"id":"crate_high","normal":[0,1,0],"point":[0,1.2,0],"surface":"wood"}}
```

### physics.overlap

Returns the IDs of the bodies (or areas) whose shapes contain a point, or overlap a shape placed
somewhere, sorted.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `point` | `[x, y]` or `[x, y, z]` | | Find shapes containing this point. Give `point` or `shape` |
| `shape` | object | | `Collider2D` fields, e.g. `{"shape": "circle", "radius": 8}`, or `Collider3D` fields; fields left out take the component's defaults, so `{}` is a 20 by 20 rectangle |
| `position` | `[x, y]` or `[x, y, z]` | `[0, 0]` | Where the shape goes |
| `rotation` | number or `[x, y, z]` | `0` | The shape's rotation, in radians clockwise; in 3D, radians about each axis as `Transform3D`'s |
| `max_results` | integer | `32` | At most this many IDs, 1 to 256 |

Needs: `read`. A point in the crate, then a 40-pixel box over the ledge, areas included (the coin
that was there has been taken):

```json
{"point": [150, 240]}
```

```json
{"ids":["crate"]}
```

```json
{"shape": {"size": [40, 40]}, "position": [190, 175], "collide_with_areas": true}
```

```json
{"ids":["ledge"]}
```

A misspelled shape name fails at `/shape/shape` with a "did you mean". A shape asks 3D physics
when `position` has three numbers, `rotation` is an array, or the shape is one only 3D has
(`box`, `sphere`, `cylinder`, `convex_polygon`, `concave_polygon`, `world_boundary`); a
`capsule` with neither is a 2D one.

### physics.contacts

Returns what touches an entity after the last step. For a body, `bodies` lists the bodies
touching it (for a `CharacterMover2D`, what its last move hit and the floor it stands on) and
`areas` the areas it is in; for an area, what is in it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | A body or area |

Needs: `read`.

```json
{"id": "hero"}
```

```json
{"areas":[],"bodies":["hill"]}
```

An entity with no body or area returns empty lists.

### physics.gravity

Returns the gravity and damping each body gets after the last step, from the
[areas](scene-format.md#gravity-and-damping-zones) it is in and the project's settings. A rigid
body's `gravity_scale` and its own damping are applied. `areas` lists the areas that set them,
highest priority first, and is left out when none do. A `CharacterMover2D` or `CharacterMover3D`
gets the gravity its gameplay code should add to its velocity. A 3D body's gravity is `[x, y,
z]` in meters per second squared.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | string array | required | 1 to 256 bodies |

Needs: `read`. The rock below the planet in
[examples/gravity-and-conveyors](../../examples/gravity-and-conveyors/), falling up:

```json
{"ids": ["rock_below"]}
```

```json
{"bodies":{"rock_below":{"angular_damp":1,"areas":["planet_pull"],"gravity":[0,-440.894],"linear_damp":0.1}}}
```

An unknown ID, or an entity with no body or with an `Zone2D`, is an error at its index in
`/ids`.

### physics.soft_body

Returns where a [soft body](scene-format.md#soft-bodies)'s points are after the last step: how
many there are (one for each vertex of its mesh), whether it sleeps, their `bounds` `[x, y, z,
w, h, d]` in meters and, with `at`, the place of each vertex asked for, keyed by its index.
Before the first step they are where the mesh and the entity's `Transform3D` put them. A
[`Cloth3D`](scene-format.md#character-cloth)'s points are its section's welded vertices in the
world; a `Cloth2D`'s are its sheet's, row by row from the top, with `bounds` `[x, y, w, h]` in
pixels and each place `[x, y]`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `SoftBody3D`, `Cloth3D` or `Cloth2D` |
| `at` | integer array | none | Up to 256 point indices |

Needs: `read`. The flag in [examples/soft-bodies](../../examples/soft-bodies/), a second after
its pole moved a meter: its pinned corners, 6 and 34, have followed, and corner 0 swings after
them.

```json
{"id": "flag", "at": [6, 34, 0]}
```

```json
{"at":{"0":[1.3165,1.4773,1.2299],"34":[2.4,2.4,1],"6":[2.4,1.6,1]},"bounds":[1.3165,1.4773,0.9147,1.0894,0.9227,0.8],"points":35,"sleeping":false}
```

An unknown ID is an error, as is an entity with no soft body: one without a `SoftBody3D`,
`Cloth3D` or `Cloth2D`, one whose `Model3D` draws no primitive mesh, or a `Cloth3D` whose
model has no such section. An index past the last vertex is an error at its
place in `/at`.

### physics.break

Breaks a [`Destructible3D`](scene-format.md#destruction) or `Destructible2D` body into its
pieces now, whatever its `damage_threshold` or health, as an impact past it would. The entity is destroyed and each piece is a
rigid body of its own, `<id>_1` to `<id>_<n>`, listed in the order of the cut. With `push`, each
piece also moves away from `from` (the body's center when left out) at that speed. It is a
`broken` event too, and `undo` puts the body back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | A `StaticBody3D` or `RigidBody3D` with a `Destructible3D`, or a 2D body with a `Destructible2D` |
| `push` | number | `0` | Meters (2D: pixels) a second, 0 to 1,000 |
| `from` | `[x, y, z]` or `[x, y]` | the body's center | Where the pieces are pushed from, in the world |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Needs: `edit`. The crate in [examples/destruction-3d](../../examples/destruction-3d/), pushed
out from under its middle:

```json
{"id": "crate", "push": 3, "from": [1.5, 0, 0]}
```

```json
{"pieces":["crate_1","crate_2","crate_3","crate_4"]}
```

An unknown ID is an error, as is an entity without a `Destructible3D`, without a body, or whose
mesh can't be cut, saying why.


### damage.apply

Damages a `Destructible3D` or `Destructible2D` by its [damage profile](scene-format.md#damage-profiles),
or every one within `radius` of `at`, as an explosion, less with distance (all of it at the
center, none at the radius). Each takes `amount` times its profile's resistance to `kind`, shows
the damage state it reaches, and at no health breaks where it was hit; a standing linked piece
that breaks no more comes loose. Damage that leaves health dents, holes or carves it as its
profile's `deform` says (an `Terrain3D` is dug into, a `TileLayer2D` loses cells). Without a
profile, damage at least the body's `damage_threshold` breaks it. A hit at a point leaves the
profile's hit effects (debris, dust, a decal, a sound) and a break its break effects. Someone or
something living dies at no health instead of breaking, and a vehicle is wrecked. Cuts, shots
and blasts tear a `Cloth2D`, `Cloth3D` or `SoftBody3D` that `id` names, or every one within
`radius` of `at`. Damage at a point with no `id` also wakes the [grains](scene-format.md#grains)
of every `Grains3D` or `Grains2D` within `radius`, pushed from the hit at `push`, breaking them
off the dormant grains they were glued to. It is a `damaged` event (and `broken`, `collapsed`,
`killed`, `wrecked`, `torn` and `grains_woke` where it breaks, kills, wrecks, tears or wakes),
and `undo` takes it back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | The body, or cloth to tear within `radius` of `at`; left out, `at` and `radius` name an area |
| `at` | `[x, y, z]` or `[x, y]` | | Where it is hit, in the world (meters, 2D pixels) |
| `direction` | as `at` | toward its middle | Which way the hit goes: dents and holes go in along it |
| `radius` | number | | Without `id`, or for cloth: how far the damage reaches |
| `amount` | number | required | Damage before resistance |
| `kind` | string | `"blunt"` | `blunt`, `pierce`, `cut`, `explosive`, `fire` or `impact` |
| `push` | number | the profile's | Meters (pixels) a second loose pieces fly from the hit |
| `by` | string | | Who dealt it, put in the events: a creature runs from them or, if aggressive, turns on them |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Needs: `edit`. Returns each body `hurt`: its `id`, the health `dealt` and left, its `state` once
it has one, `deformed` (`dent`, `hole`, `carve` or `crater`) when its shape changed, `broke`
with its `pieces` or `fell`, `killed` or `wrecked`, `queued` when a break waits for a later
tick's budget, and the `effects` it left; and the cloth `torn`, with how many edges (2D) or triangles (3D); and the grains `woke`, each
body's `id` and how many `grains`. The wall in
[examples/destruction-profiles](../../examples/destruction-profiles/):

```json
{"id": "wall", "amount": 60, "kind": "explosive", "at": [0.6, 1.8, 0.15], "push": 3}
```

### damage.state

Each `Destructible3D` and `Destructible2D` (or those `ids` names) with its profile's `material`,
the `health` it has left and its `full` health at its level, its damage `state` and `level`, how
many `dents`, `carves` and `craters` it has, `dead` or `wrecked` for the living and vehicles out
of health, each broken body's group of pieces (named by the
body's ID): how many stand, are loose and are anchored, and the links between them, and the
cloth `torn`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | every one | Destructibles and groups to report |

Needs: `read`.

### damage.check

Reads a damage profile as its material's defaults fill it: its health, its resistance to each
kind, its states, fracture and links, and with `amount` the `hits` of that much of each kind it
takes to break (`null` for a kind it shrugs off). With no `profile`, it checks every profile the
world's Destructibles name and reports `problems`: profiles that can't be read, linked pieces
with no anchors, a `Destructible3D` with nothing to cut and effects naming files that aren't
there.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `profile` | string | | A `.damage.json` file |
| `amount` | number | | Damage a hit does |

Needs: `read`.

### physics.debug

Physics' visual debugger, as Unreal's Chaos Visual Debugger records a simulation: with `record`,
3D and 2D physics keep each step (the last `record` steps of each), then each call returns what
they did. A step lists:

- `contacts`: two bodies touching (`a` before `b` by ID), at the middle of their contact points,
  with the `normal` from `a` toward `b`, how deep they overlap (`depth`), how fast they were
  closing (`speed`, per second) and, in 2D, the `impulse` the solver pushed them apart with.
  Bodies asleep aren't solved, so their contacts aren't listed.
- `joints`: each joint after the step, with the bodies it holds (`b` left out for the world), the
  `force` holding them together (newtons in 3D) and how far its two anchors came apart
  (`stretch`). A ragdoll's bones are `SimulatedBone3D` joints.
- `fields`: what [`PhysicsField3D` and `PhysicsField2D`](scene-format.md#physics-materials-and-fields) fields
  did to each body they reached: `force`, the `velocity` they set, `strain`, `anchored` and
  `killed`.
- `awake` and `sleeping`: how many rigid bodies (and bones) moved, and how many slept.

Points are `[x, y, z]` from a 3D step and `[x, y]` from a 2D one (`dimensions`).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `record` | integer | | Start recording afresh, keeping this many steps (up to 3,600); 0 stops and forgets |
| `id` | string | | Only what touches this entity, from its space's steps |
| `last` | integer | `1` | The newest this many ticks |
| `ticks` | `[first, last]` | | Every step kept from tick `first` to `last` |

Needs: `read`. In [examples/physics-debugger](../../examples/physics-debugger/), the step after
a blast hits a stack of crates:

```json
{"id": "top"}
```

```json
{"recording":120,"steps":[{"awake":3,"contacts":[{"a":"middle","b":"top","depth":0.0,"normal":[0.0,1.0,0.0],"point":[0.038,2.51,0.0],"speed":0.0}],"dimensions":3,"fields":[{"body":"top","force":[115.86,57.901,0.016]}],"sleeping":1,"tick":61}]}
```

Reading before `record` is an error, as is an unknown `id`, with the closest one.

### physics.cache

Records a simulation to play back the same every time, as Unreal's Chaos Cache Manager does for
cinematics. `record` starts recording the rigid bodies named (`[]` for every `RigidBody3D` and
`RigidBody2D`): where each is now, then after every step. `save` stops and writes the recording
as a `.anim.json` [animation](scene-format.md#animations): for each body, value tracks
of its `Transform3D` (or `Transform2D`) `position` and `rotation`, keyed only where the motion
bends past `tolerance` (angles unwrapped so turns go the way the body turned), and its
`RigidBody3D/freeze` set with `frozen_mode` `"kinematic"` from the start, so playing it moves
the bodies as they moved and pushes what they meet. An `Animator` whose `targets` name
the bodies plays it, or a cinematic's `animation` track starts it; `player` sets one up. `stop`
drops a recording.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `record` | array of IDs | | Start recording these rigid bodies, or every one with `[]` |
| `save` | string | | Stop and write the recording to this `.anim.json` file |
| `name` | string | `"cache"` | The animation's name in the file |
| `tolerance` | number | `0.001` | Keys a straight line passes within this of are dropped (meters, pixels or radians) |
| `player` | ID | | With `save`: an entity whose `Animator` (made if missing) gets the file, the animation and the bodies as targets, stopped at the start |
| `stop` | boolean | | Stop and drop the recording |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Give one of `record`, `save` and `stop`. Needs: `edit`. In
[examples/physics-debugger](../../examples/physics-debugger/), after two seconds of the stack
falling:

```json
{"save": "anims/collapse.anim.json", "name": "collapse", "tolerance": 0.002}
```

```json
{"animation":"collapse","bodies":["bottom","middle","top"],"keys":176,"length":2.0,"out":"anims/collapse.anim.json"}
```

`record` names an unknown ID or an entity with no rigid body is an error; so is `save` with
nothing recording, or a file name not ending in `.anim.json`.

## Ragdolls

Characters' and creatures' own ragdolls: [`.ragdoll.json` profiles](scene-format.md#ragdoll-profiles)
played by a `Ragdoll3D` or `Ragdoll2D`. [examples/ragdoll-profiles](../../examples/ragdoll-profiles/)
calls all three.

### ragdoll.generate

Writes a ragdoll profile fitted to a model's skeleton, as Unreal's physics asset tool makes a
physics asset: a capsule from each bone to its one child, or a sphere for a bone with several,
fitted to the vertices the bone moves most, with masses by volume. A humanoid (one whose bones
`auto_map_bones` maps) gets bodies on its main bones only, hinges at elbows and knees, cones
with limits for each kind of joint elsewhere, balance on its hips and its get-up facing; another
skeleton gets cones on every bone long enough. Given `id`, it also sets the entity's `Ragdoll3D`
`profile` to the file. An `id` with no model but a `Transform2D` tree gets a 2D profile of the
tree instead (each entity under it with children, a `Sprite2D` or a `Polygon2D` is a bone: a
capsule to its one child bone, a rectangle round several, at a tip a capsule out to its polygon's
farthest point or else a circle; hinges between them, balance on the topmost), and a `Ragdoll2D`.
A character's ragdoll (a `.character.json` model, or a `Character2D`'s cut-out) is fitted to its
anatomy's bones instead, as `fit` says: each body holds the skull, ribs, pelvis and long bones
its bone carries (and those of bones under it with no body), a capsule keeping its axis and
taking the radius that holds them, and weighs what the skin's would. `undo` puts the file back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity whose `Model3D` draws the model, or the root of a 2D tree |
| `model` | string | the entity's | A skinned model file, in place of `id` |
| `out` | string | the model's path as `.ragdoll.json`; 2D `ragdolls/<id>.ragdoll.json` | The file to write |
| `fit` | string | `"auto"` | What the bodies fit: `"anatomy"` (a character's bones), `"skin"`, or `"auto"` (anatomy for a character, else skin) |
| `mass` | number | `70` | Kilograms the bodies weigh together |
| `stiffness`, `damping` | number | `400`, `40` | The muscles' |
| `pin`, `pin_damping` | number | `200`, `28` | How hard muscles pull bodies to the pose's place |
| `min_length` | number | 4% of the height | Shorter bones get no body (not humanoids): a share of the skeleton's height, 2D pixels |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Needs: `edit`, `filesystem`. It returns the file, the bones, what they were fitted to (`fit`)
and, in 3D, whether it found a humanoid. The kid in [examples/ragdoll-profiles](../../examples/ragdoll-profiles/):

```json
{"id": "kid"}
```

```json
{"bones":["arm","chest","foot","hand","head","pelvis","shin","thigh"],"fit":"skin","out":"ragdolls/kid.ragdoll.json"}
```

A model with no skin, a tree with nothing long enough, `"fit": "anatomy"` on what is no
character and an `out` that isn't a `.ragdoll.json` path are errors.

### ragdoll.hit

Hits a `Ragdoll3D`'s or `Ragdoll2D`'s bone with an impulse, as gameplay code does when a blow
lands: the bone's body takes it, the bone's muscle and those under it weaken as the profile's
`hit` says, an animated ragdoll reacts (goes `active` until its muscles recover), and a hit of
the profile's `knockdown` or more makes it limp. It is a `ragdoll_hit` event, and
`ragdoll_fell` when it knocks it down. It returns the state, each weakened bone's weakness and
`knocked_down` when it did.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `Ragdoll3D` or `Ragdoll2D` |
| `bone` | string | required | The bone, as the profile names it |
| `impulse` | `[x, y, z]` or `[x, y]` | required | Kilogram-meters per second in the world (2D: kilogram-pixels, two numbers) |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Needs: `edit`.

```json
{"id": "kid", "bone": "arm", "impulse": [0, 2]}
```

```json
{"state":"active","weakness":{"arm":1,"hand":0.5}}
```

A bone the ragdoll has no body for is an error with the closest name ("did you mean").

### ragdoll.tune

Tunes one ragdoll: merges a patch of profile settings into its `overrides` (a JSON merge patch,
`null` removing one; `replace` puts the patch in their place), checks the result against the
profile and returns the overrides and each bone the patch touched as it now is, so one guard can
be stiffer or one creature's leg weaker than the rest of their kind. `undo` puts the overrides
back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `Ragdoll3D` or `Ragdoll2D` |
| `overrides` | object | required | Profile settings, as in a `.ragdoll.json` file: `{"bones": {"Neck": {"stiffness": 300}}, "hit": {...}}` |
| `replace` | boolean | `false` | Replace the overrides instead of merging into them |
| `dry_run` | boolean | `false` | Return what would change and change nothing |

Needs: `edit`.

```json
{"id": "kid", "overrides": {"hit": {"knockdown": 500}}}
```

```json
{"overrides":{"hit":{"knockdown":500}}}
```

A setting the profile's schema refuses is an error at its JSON Pointer in the merged profile.

## World streaming

### streaming.state

Lists the world's [`StreamedScene3D`s](scene-format.md#world-streaming), in the order their
entities were made: each one's scene, whether it is loaded and the meters from the nearest
enabled `StreamingSource3D` to its box (`null` when there is none), with how many sources are
enabled. Cells load and unload as the world steps, so before the first step nothing is loaded.

Needs: `read`. No params. [examples/world-streaming](../../examples/world-streaming/) with its
player 150 meters down the road, in the middle and east cells:

```json
{"cells":[{"distance":0,"id":"east","loaded":true,"scene":"cells/east.scene.json"},{"distance":0,"id":"middle","loaded":true,"scene":"cells/middle.scene.json"},{"distance":100,"id":"west","loaded":false,"scene":"cells/west.scene.json"}],"sources":1}
```

## Navigation

Questions about the world's [navigation maps](scene-format.md#navigation). Points of two numbers ask
the 2D map, in pixels, and points of three the 3D one, in meters. Each command first rebuilds a map
whose regions or links changed since the last step. Numbers are rounded to four decimals. The
examples are the scene of [examples/navigation](../../examples/navigation/): a house of two rooms
joined the long way round by a corridor and the short way by a hatch, a link that costs one and a
half times as much to cross as to walk.

### wind.sample

Returns the wind the [`WindSource3D`s](scene-format.md#wind) blow at each of `points` (each
`[x, y, z]` in the world, at most 256), in meters per second with gusts and turbulence, at
`time` seconds on the wind clock (default: now), and how many sources are enabled. Given `[x, y]`
points it returns the `WindSource2D`s' wind in pixels per second; one call asks about one or the
other.

```json
{"points": [[0, 1, 0]]}
```

```json
{"time": 2.5, "sources": 1, "wind": [[3.6, 0.05, -0.12]]}
```

### navigation.path

Returns a path over the map from `from` to `to`, and its length. It starts at the point of the
map closest to `from` and ends at the closest it reaches to `to`, so a target off the map, or
cut off from `from`, still gets a path; it is empty when the map is.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `from` | `[x, y]` or `[x, y, z]` | required | Where it starts |
| `to` | `[x, y]` or `[x, y, z]` | required | Where it goes, with as many numbers as `from` |
| `navigation_layers` | integer | `1` | The regions and links it may use, as bits |
| `postprocessing` | string | `"corridorfunnel"` | `"corridorfunnel"` pulls it tight, `"edgecentered"` goes through the middle of each edge, `"none"` keeps where the search first touched each polygon |
| `simplify_epsilon` | number | | Simplify the path, dropping points closer than this to the line |
| `excluded_regions` | string array | `[]` | Region entities it may not use |
| `included_regions` | string array | `[]` | The only region entities it may use, when not empty; either leaves links out |
| `max_polygons` | integer | `4096` | Stop the search after this many polygons; `0` for no limit |
| `max_distance` | number | `0` | Stop the search this far from `from`; `0` for no limit |
| `return_max_length` | number | `0` | Cut the path to this length; `0` for no limit |
| `return_max_radius` | number | `0` | Cut the path where it goes this far from `from`; `0` for no limit |
| `metadata` | boolean | `false` | Also return each point's `owners` (a region or link ID) and `types` (`"region"` or `"link"`) |

Needs: `read`. Through the hatch:

```json
{"from": [1, 0, 1], "to": [10, 0, 2], "metadata": true}
```

```json
{"length":9.2361,"owners":["house","hatch","house","house"],"points":[[1,0,1],[3,0,2],[9,0,2],[10,0,2]],"types":["region","link","region","region"]}
```

With the hatch moved off layer 1, the long way round:

```json
{"length":21.3956,"points":[[1,0,1],[0.5714,0,4],[0,0,8],[4,0,8],[8,0,8],[9.3333,0,4],[10,0,2]]}
```

`from` and `to` of different sizes fail at `/to`, and an unknown region ID at its index, with a
"did you mean".

### navigation.closest

Returns the point of the map closest to a point and the region it is on; in 3D also its
polygon's normal, which is not normalized. Regions that aren't enabled count. `point` is `null`
when the map is empty.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `point` | `[x, y]` or `[x, y, z]` | required | The point |

Needs: `read`. A point above the hatch's middle, between the rooms:

```json
{"point": [6, 1, 2]}
```

```json
{"normal":[0,16,0],"owner":"house","point":[4,0,2]}
```

### navigation.random

Returns a random point of the map's regions on `navigation_layers`: in a random polygon of a
random region, or, with `uniformly`, anywhere with the same chance. The same seed picks the same
point on every machine.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `map` | string | `"3d"` if it has regions, else `"2d"` | `"2d"` or `"3d"` |
| `navigation_layers` | integer | `1` | The regions it may pick, as bits |
| `uniformly` | boolean | `false` | Any point with the same chance |
| `seed` | integer | `0` | The seed |

Needs: `read`.

```json
{"map": "2d", "uniformly": true, "seed": 7}
```

```json
{"point":[126.8636,10.6323]}
```

### navigation.map

Returns what each map is made of: its `iteration_id` (which goes up each time it is rebuilt),
its `regions`, `links` and `polygons` (a link's counts as one), `edge_connections` (edges of
different regions joined, shared or within the map's `edge_connection_margin`), `free_edges`
(edges joined to nothing), `merge_errors` (edges three or more polygons share, left out when
none do) and `errors`: the regions left out, each with its entity's `id` and a `message` saying
why.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `map` | string | both | `"2d"` or `"3d"` |

Needs: `read`.

```json
{}
```

```json
{"2d":{"edge_connections":0,"free_edges":6,"iteration_id":1,"links":0,"polygons":2,"regions":1},"3d":{"edge_connections":0,"free_edges":16,"iteration_id":1,"links":1,"polygons":8,"regions":1}}
```

### navigation.agent

Returns how a [`NavAgent2D` or `NavAgent3D`](scene-format.md#agents) is doing: its `next_position`,
whether its `navigation_finished`, it `target_reached` and its target is `target_reachable`, the
straight `distance_to_target`, and its `path` with the `path_index` of the point it is going to. An
agent with `avoidance_enabled` also returns the [`safe_velocity`](scene-format.md#avoidance)
avoidance gave it last tick. Asking brings the path up to date first, as `get_next_path_position`
does.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an agent |

Needs: `read`. The guard, before it sets off:

```json
{"id": "guard"}
```

```json
{"distance_to_target":10.2956,"navigation_finished":false,"next_position":[3,0,2],"path":[[1,0,1],[3,0,2],[9,0,2],[9.5,0,4],[10,0,6]],"path_index":1,"target_reachable":true,"target_reached":false}
```

One of the walkers in [examples/navigation-avoidance](../../examples/navigation-avoidance/), as
it passes the others:

```json
{"distance_to_target":201.4898,"navigation_finished":false,"next_position":[298.8978,280],"path":[[20,280],[87.5868,280],[101.1023,280],[114.684,280],[298.8978,280],[312.4132,280],[321.4111,280],[380,280]],"path_index":4,"safe_velocity":[78.6577,-8.9328],"target_reachable":true,"target_reached":false}
```

An unknown ID fails at `/id` with a "did you mean", and an entity with no agent fails there too.

### navigation.bake

Bakes a [region's](scene-format.md#regions) `.navmesh.json` or `.navmesh2d.json` file from the
geometry under it, with the [settings](scene-format.md#baking) in the file. It replaces the file's
`vertices` and `polygons`, keeping everything else as written, and returns how many it wrote, how
many obstructions a 2D bake cut out, how many `obstacle_outlines` of
[obstacles](scene-format.md#avoidance) with `affect_navigation_mesh` it cut out, and `warnings` when
there are any: settings that don't fit whole cells, meshes or tile sets that didn't load and a
region with nothing under it to bake. A 2D bake takes the [tile map
layers](scene-format.md#tile-navigation) under the region too: their tiles' navigation outlines and
collision polygons. A bake that comes out the same reports `"unchanged": true` and records no undo
step. Undo puts the file back as it was, removing it if the bake made it, and redo writes the bake
again; both fail if the file changed since. The map takes the new file at the next command or tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `NavArea3D` or `NavArea2D` |

Needs: `edit` and `filesystem`. A courtyard in
[examples/navigation-baking](../../examples/navigation-baking/):

```json
{"id": "courtyard"}
```

```json
{"file":"nav/courtyard.navmesh.json","polygons":36,"vertices":34}
```

An unknown ID fails at `/id` with a "did you mean"; so do an entity with no region, a region
with no file named and a file of the other kind. A file that doesn't validate fails with its
first error's JSON Pointer.

## NPCs

### npc.plan

Returns the goal an [NPC](scene-format.md#npcs) would choose and the cheapest plan to it, as its
`npc` system would: the `goal`, the `plan` (its actions' names), its `cost`, how many states the
planner `searched` and the `facts` it planned from. When no goal is chosen, `goal` is null and
`goals` says why for each: its when conditions don't hold, its want
conditions already hold, or no plan reaches it within `search_limit`. With `goal`, it plans for
that goal whatever its `when` and priority, and says whether a plan was `found`. Planning changes
nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | An entity with an `NpcAgent`: plans from its facts |
| `brain` | string | | A `.npc.json` file: plans from its facts' defaults |
| `facts` | object | `{}` | Facts to change first, by name: whole numbers or booleans |
| `goal` | string | | Plan for this goal |
| `check` | boolean | `false` | Also return the brain's `warnings`: goals no chain of actions reaches from the facts' defaults and actions no plan uses |

Needs: `read`. Give `id` or `brain`. A cook whose brain cooks, then eats:

```json
{"brain": "cook.npc.json", "check": true}
```

```json
{"cost":2,"facts":{"food":1,"has_food":0,"hungry":1},"goal":"eat","plan":["cook","eat"],"searched":3,"warnings":[{"message":"goal \"stock_up\" is out of reach from the facts' defaults","path":"/goals/1"}]}
```

The same cook with no food left:

```json
{"id": "cook"}
```

```json
{"facts":{"food":0,"has_food":0,"hungry":1},"goal":null,"goals":{"eat":"no plan within search_limit","stock_up":"no plan within search_limit"}}
```

An unknown ID, goal or fact fails at its path with a "did you mean"; an entity with no
`NpcAgent`, or a brain that doesn't load, fails at `/id` or `/brain`.
[examples/npc-planner](../../examples/npc-planner/) asks it about a village.

### npc.draft

Has a model from `providers.json` write an [NPC](scene-format.md#npcs)'s `.npc.json` brain from a
`brief` and the storyboard entries in `story`, or revise the brain at `path` when it exists. The
model is told the brief, the entries whole, the entities its `go_to` actions may walk to, the
events the game's code answers, the brain it revises and the brain file's schema. Each draft is
checked as `scene validate` checks a brain, and for `go_to` targets outside `targets`, `emit`
events outside `events` and goals no chain of actions reaches; the problems go back to the model,
which tries again, up to `attempts` drafts. Only a draft with no problems is written, as one
undo step. Actions no plan uses are `warnings`, which don't stop it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The `.npc.json` file to write; one that exists is revised |
| `brief` | string | | Who the NPC is and what it should do |
| `story` | array | `[]` | Storyboard entry IDs about it (at most 16), sent whole |
| `targets` | array | the open scene's entities with a transform and no `NpcAgent` | Entity IDs its `go_to` actions may walk to (at most 64) |
| `events` | array | any | Events the game's code answers, which its `emit` actions may use |
| `attempts` | integer | `2` | Drafts the model may make (1 to 4) |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `max_tokens` | integer | | The most tokens the model may reply with |

Needs: `read`, `edit`, `filesystem` and `network` (a session without `network` answers only from
a replay file). It returns the `path`, the `attempts` it took, the `model` and its `usage`, the
brain's `goals`, `actions`, the entities it walks to (`go_to`) and the events it `emit`s, and
`replayed` when the answers came from a replay file. A brain the same as the file's comes back
with `"unchanged": true` and writes nothing.

```json
{"path": "brains/mira.npc.json", "brief": "Mira sells fruit at the square by day and sleeps at night.", "story": ["character/mira", "place/square"], "events": ["sell"]}
```

```json
{"actions":["walk_to_orchard","pick_fruit","walk_to_stall","sell_fruit","walk_home"],"attempts":2,"emits":["sell"],"go_to":["home","orchard","stall"],"goals":["sleep","restock","serve","mind_stall"],"model":"local-model","path":"brains/mira.npc.json","usage":{"input_tokens":2210,"output_tokens":480}}
```

A path that isn't a `.npc.json` file fails at `/path`, an unknown storyboard ID at `/story/<i>`
with a "did you mean", and a model whose last draft still has problems fails with them in the
error's `problems`, writing nothing. [examples/npc-draft](../../examples/npc-draft/) has a model
write a fruit seller.

### perception.check

Says whether an entity's [`Perceiver`](scene-format.md#perception) sees another now, as the
`perception` system would, and if not why: `"not a PerceptionSource"`, `"not visible"`,
`"group not noticed"`, `"too far"`, `"outside its sight angle"`, `"blocked"` (with the
`blocker`'s ID), `"not in the same 2D or 3D world"` or `"no place"`. It returns the `distance`
and the `angle` in degrees from its forward. The reach is `lose_sight_radius` for what it already
sees, else `sight_radius`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | The entity with the `Perceiver` |
| `target` | string | | The entity it should see |

Needs: `read`. A guard with a wall between it and the player:

```json
{"id": "guard", "target": "player"}
```

```json
{"angle":3.434,"blocker":"wall","distance":10.018,"reason":"blocked","sees":false}
```

An unknown ID fails at `/id` or `/target` with a "did you mean", and an entity with no
`Perceiver` at `/id`.

### perception.noise

Makes a noise that [`Perceiver`s](scene-format.md#perception) within reach hear at the next tick,
as gameplay code's `npc::make_noise` does. It returns how many noises wait for that tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `position` | array | the source's place | `[x, y, z]`, or `[x, y]` for a 2D noise |
| `loudness` | number | `1` | How far it carries: 1 reaches a `hearing_range`, 2 twice that |
| `source` | string | | Who made it: it doesn't hear it, and the noise has its `PerceptionSource` group |
| `group` | string | the source's group | The noise's group, for Perceivers' `groups` |

Needs: `edit`. Give `position`, `source` or both. A stone landing beside the guard:

```json
{"position": [6, 0, -2], "loudness": 1.5}
```

```json
{"queued":1}
```

An unknown source fails at `/source` with a "did you mean", and so does a source with no
transform when no `position` is given. [examples/npc-perception](../../examples/npc-perception/)
throws a stone for a guard to hear.

### crowd.get

What a [`Crowd3D`](scene-format.md#crowds)'s agents are doing: how many there are, how many are
near, middle, far and culled from the viewer, how many goals they have reached, their average
speed, how many are stopped (moving at under a tenth of their speed), the box round them in the
crowd's space, and, when asked, the first agents.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | The entity with the Crowd3D |
| `agents` | integer | `0` | How many agents to list, from the first, each with `position`, `velocity` and `goal`; at most 1000 |

Needs: `read`.

```json
{"id": "crowd"}
```

```json
{"arrived":35,"average_speed":1.388,"bounds":{"high":[19.776,0.0,17.576],"low":[-16.942,0.0,-17.778]},
 "count":120,"lod":{"culled":2,"far":43,"middle":73,"near":2},"stopped":0}
```

An entity with no Crowd3D fails at `/id`. [examples/crowd](../../examples/crowd/) walks 120 people
round a wall between two rooms.

## Abilities

An [`AbilitySystem`](scene-format.md#abilities)'s attributes, effects and abilities, from its
`.abilities.json` file. Each fails at `/id` for an entity with no `AbilitySystem`, and with a
"did you mean" for an unknown ID, ability or effect.

### ability.activate

Uses an ability, as gameplay code's `npc::activate_ability` does: checks its cooldown, its user's
tags, its cost and, for an ability whose target is `"other"`, the target's tags and range; then
takes its cost, starts its cooldown and applies its effects. It returns whether it was used and,
if not, why: `"cooling down for 2 s"`, `"needs the tag \"x\""`, `"blocked by its tag \"x\""`,
`"needs 20 mana, has 10"`, `"the target has no AbilitySystem"`, `"the target needs the tag
\"x\""`, `"the target's tag \"x\" blocks it"` or `"the target is 15 away; its range is 10"`. When
used, it returns the effects `applied` (an effect a tag blocks is left out) and the user's and
target's `attributes` after.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity with the `AbilitySystem` using it |
| `ability` | string | required | The ability's name in its `.abilities.json` file |
| `target` | string | its user | Whom an ability whose target is `"other"` is used on |
| `check` | boolean | `false` | Only say whether it could be used (`ready`), changing nothing |

Needs: `edit`. A mage casting a firebolt at a goblin:

```json
{"id": "mage", "ability": "firebolt", "target": "goblin"}
```

```json
{"activated":true,"applied":["bolt","burn"],"attributes":{"health":100.0,"mana":30.0,"max_health":100.0,"power":10.0},"target_attributes":{"health":21.0,"mana":50.0,"max_health":100.0,"power":10.0}}
```

Again at once: `{"activated":false,"reason":"cooling down for 2 s"}`.
[examples/abilities](../../examples/abilities/) has the whole fight.

### ability.apply

Applies a gameplay effect to an `AbilitySystem`, as `npc::apply_effect` does, or removes the
effects working on it by name (`remove`) or by a tag they grant (`remove_tag`, which matches the
tags under it too). It returns whether the effect `applied` and if not why, or how many were
`removed`, and the entity's `attributes` and `tags` after.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity with the `AbilitySystem` |
| `effect` | string | | The effect's name |
| `source` | string | | Who applies it: a modifier's `by` reads the source's attributes |
| `set` | string | the entity's | The `.abilities.json` file the effect is from |
| `remove` | boolean | `false` | Remove the effect instead |
| `remove_tag` | string | | Remove the effects granting this tag |

Needs: `edit`. The goblin stuns the mage:

```json
{"id": "mage", "effect": "stun", "source": "goblin"}
```

```json
{"applied":true,"attributes":{"health":100.0,"mana":30.0,"max_health":100.0,"power":10.0},"tags":["status.stunned"]}
```

### ability.get

Returns an `AbilitySystem`'s `attributes` now, the `base` values that differ from them, its
`tags` (its own, its effects' and its emptied attributes'), the `effects` working on it with the
seconds `remaining` (or `"infinite"`), their `stacks` and `source`, its `cooldowns`, and each of
its `abilities`: `"ready"` or why it can't be used, against `target` when given.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity with the `AbilitySystem` |
| `target` | string | each ability's user | An entity to check abilities against |

Needs: `read`. The goblin after the third firebolt:

```json
{"id": "goblin"}
```

```json
{"abilities":{"firebolt":"blocked by its tag \"dead\"","purify":"ready"},"attributes":{"health":0.0,"mana":50.0,"max_health":100.0,"power":10.0},"cooldowns":{},"effects":[{"effect":"burn","remaining":3.0,"source":"mage","stacks":2}],"set":"abilities/magic.abilities.json","tags":["faction.goblin","status.burning","dead"]}
```

## Quests and dialogue

### quest.start

Starts a [`.quest.json` quest](scene-format.md#quests) in an entity's `QuestLog` (usually the
player's; one is added if it has none) at its first stage, whatever its `start_when`, and moves
it on as far as the entity's story facts take it, as the `quests` system would.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity whose `QuestLog` it is |
| `quest` | string | required | The `.quest.json` file |

Needs: `edit`. It returns the entity's story `facts` and the `quests` that started or moved, as
`quest.state` gives them; a quest the log has already started is left as it is. An unknown ID
fails at `/id` with a "did you mean", and a path that isn't a `.quest.json` file or a quest file
that doesn't load fails at `/quest`.

### quest.set

Sets story facts in an entity's `QuestLog` and moves its quests on: objectives that hold are
done, stages whose objectives are done take their rewards and go on, a stage's `fail_when` fails
the quest, and a waiting quest whose `start_when` holds starts. Undo puts the facts and quests
back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity whose `QuestLog` it is; one is added if it has none |
| `facts` | object | required | Facts by name: whole numbers or booleans (1 and 0) |

Needs: `edit`. It returns the `facts` and the `quests` that moved:

```json
{"id": "player", "facts": {"lamb_found": true}}
```

```json
{"facts":{"lamb_found":1,"met_mira":1},"quests":[{"journal":["Mira's lamb ran off into the hills.","I found the lamb."],"objectives":[{"done":false,"id":"give","text":"Bring it to Mira"}],"quest":"quests/lamb.quest.json","stage":"return","state":"active","title":"The lost lamb"}]}
```

### quest.state

Returns an entity's story `facts` and its `quests` as a journal shows them, translated into the
current locale: each quest's `title`, `state` (`waiting`, `active`, `succeeded` or `failed`), the
`stage` it is at, the `journal` text of the stages it reached and, for an active quest, the
current stage's `objectives` with whether each is `done` (and `optional`).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The entity with the `QuestLog` |
| `quest` | string | all | Only this `.quest.json` quest |

Needs: `read`. A quest the log doesn't have fails at `/quest`.

### quest.check

Checks the project's quests and dialogue without playing them: from every value any file sets
each story fact to (quest rewards, dialogue effects, NPC brains' `story.<name>` effects) and the
facts quests list as `external` (set by the game's code, so any value), it finds quests that
can't start or be finished, stages and lines nothing reaches, objectives and choices whose
`when` never holds, and `start_quest`s naming quest files the project doesn't have. A speaking
NPC's own facts (`self.<name>`) count as able to hold anything.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `paths` | string array | every `.quest.json`, `.dialogue.json` and `.npc.json` file | Only these files |

Needs: `read`. It returns how many `quests` and `dialogues` it read, its `errors` and, when there
are any, `warnings` (optional objectives and branches that never hold), each with the `file`,
the JSON Pointer `path` into it and a `message`:

```json
{"dialogues":1,"errors":[{"file":"quests/lamb.quest.json","message":"objective \"search\" never holds: nothing sets \"lamb_found\" to a value that meets it","path":"/stages/0/objectives/0/when/lamb_found"},{"file":"quests/lamb.quest.json","message":"no way through the quest reaches stage \"return\"","path":"/stages/1"}],"quests":1}
```

[`test.run`](#testrun) with no paths runs it and fails on its errors.

### dialogue.start

Starts a [`.dialogue.json` conversation](scene-format.md#dialogue) for a listener (usually the
player) with an NPC: at the first `start` branch whose `when` holds, or at `line`. The line's
effects apply and its quest starts, and the reply is the line as `dialogue.state` gives it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The listener, whose `QuestLog` holds the story facts |
| `speaker` | string | none | The NPC talking, whose `NpcAgent` facts are `self.<name>` |
| `dialogue` | string | required | The `.dialogue.json` file |
| `line` | string | the file's `start` | Start at this line |

Needs: `edit`. A path that isn't a `.dialogue.json` file or doesn't load fails at `/dialogue`, a
line the file lacks or a start none of whose branches hold at `/line` or `/dialogue`.

### dialogue.choose

Moves a listener's conversation on: by the choice numbered among those shown, which applies its
effects and starts its quest, or to the line's `next` when it has no choices. The conversation
ends where no next line holds.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The listener |
| `choice` | integer | | The choice's number among those shown, from 0; leave out for a line without choices |

Needs: `edit`. It returns the line reached, or `{"talking": false}` at the end. A missing or
out-of-range choice on a line with choices fails at `/choice` ("choose one of the 2 choices
shown, from 0"), as does a choice on a line without any; a listener not in a conversation fails
at `/id`.

### dialogue.state

Returns the line a listener is hearing: `talking`, the `dialogue`, the `line`'s ID, its
`speaker` and `text` translated into the current locale and the `choices` whose `when` holds,
also translated, in the order `dialogue.choose` numbers them.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The listener |

Needs: `read`.

```json
{"id": "player"}
```

```json
{"choices":["La voici.","Pas encore."],"dialogue":"dialogue/mira.dialogue.json","line":"found","speaker":"Mira","talking":true,"text":"Des nouvelles de mon agneau ?"}
```

[examples/npc-stories](../../examples/npc-stories/) plays a questline through these commands.

## Visual effects

[`.vfx.json` recipes](scene-format.md#visual-effects) played by `VisualEffect3D` and
`VisualEffect2D`.

### vfx.play

Plays a recipe as a new `VisualEffect3D` (or `VisualEffect2D` for a `2d` recipe) and returns its
`id`, `dimension`, `duration`, `loop` and how many `layers` it has. It starts on the next tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.vfx.json` file |
| `id` | string | the file's name, numbered past those taken | The new effect's ID |
| `at` | array of numbers | the origin | `[x, y, z]` meters, or `[x, y]` pixels in 2D; in the parent's space with a `parent` |
| `parent` | string | | An entity to play it under, which it moves with |
| `bone` | string | | With a `parent` that draws a 3D model: a bone it follows, as a `BoneSocket3D` |
| `parameters` | object | | The recipe's parameters to set; a name it lacks fails with the closest one |
| `seed` | integer | `0` | Added to its emitters' seeds |
| `free_on_finish` | boolean | `true` | Remove it once a one-shot has finished and its particles have gone |

Needs: `edit`.

### vfx.state

Each effect (or those `ids` names) by ID: its `recipe`, `time`, whether it is `playing` and
`finished`, the `detail` it plays at from the current camera, the entity each playing layer is
(`layers`), how many parts are `lingering` while their particles finish, and an `error` for a
recipe that can't be read. `shake_3d` and `shake_2d` are what camera shakes add to the current
cameras now.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | every effect | Effects to report |

Needs: `read`.

### vfx.check

Checks a recipe, or with none every recipe the world's effects name, under `recipes` by path:
its `errors` (the file's schema, expressions that don't parse, names twice, keys out of order),
or its `dimension`, `duration`, `layers`, its `cost` at its busiest moment at full detail
(`particles`, `lights`, `sounds`, `decals`, `layers`), what goes `over_budget` (as
`"particles: 70 of 60"`), the cost at each level of detail (`lod`) and `warnings`: layers that
start after the effect ends, need more detail than any level plays at, name components the
engine lacks (with the closest) or have curves on components they don't have. `effects` lists
the world's effects whose recipe can't be read or is of the other dimension.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | every recipe the world names | A `.vfx.json` file |
| `parameters` | object | the recipe's | Parameters to cost it with |

Needs: `read`.

### vfx.preview

Plays a recipe alone on a stage of its own (a session apart, with a camera at `distance` and a
light), stepping 60 ticks a second, and returns `samples` at `times`: the `layers` playing,
`particles` alive (CPU particles counted; GPU emitters by their amount), the `light` energy of
its lights, the `flash` (the most opaque `ColorFill`), parts `lingering` and the camera `shake`;
and its `events` with the time of each. With `capture`, it also draws the stage at a time into a
PNG and returns its `out` and `size`. The world is left as it was.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.vfx.json` file |
| `parameters` | object | | The recipe's parameters to set |
| `times` | array of numbers | each layer's start (plus 0.05) and the end | Seconds into the effect to sample, up to 600 |
| `distance` | number | `0` | The camera's distance (meters, 2D pixels), which picks the level of detail |
| `capture` | object | | `at` seconds, up to 600, `out` (default `previews/<file>.png`) and `size` (`[320, 240]`) |

Needs: `read` and `filesystem`.

## Fluids

Liquids and gases as particles with no grid, from `.fluid.json` recipes
([scene format](scene-format.md#fluids); `slash-cli schema fluid`).

### fluid.place

Places a recipe as a new `Fluid3D` (a 3d recipe) or `Fluid2D` (a 2d one) and returns its `id`,
`kind`, `space`, the `particles` its block starts with and their `volume` (cubic meters, or
square pixels in 2D).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.fluid.json` file |
| `id` | string | the file's name | The new entity's ID |
| `at` | `[x, y, z]` or `[x, y]` | origin | Where, in meters or pixels |
| `fill` | `[x, y, z]` or `[x, y]` | none | A block of it at rest, filled once on its first tick |
| `bounds` | `[x, y, z]` or `[x, y]` | none | A box round it the particles stay in |
| `velocity` | `[x, y, z]` or `[x, y]` | none | The block's starting velocity |
| `parent` | string | | An entity to place it under |
| `overrides` | object | | A JSON Merge Patch over the recipe |

Needs: `edit`.

### fluid.pour

Adds a `FluidEmitter3D` or `FluidEmitter2D` pouring into a fluid (a tap, a hose, a vent or a
burner) and returns its `id`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `fluid` | string | | The fluid entity |
| `id` | string | `<fluid>_pour` | The emitter's ID |
| `at` | point | origin | Where it pours from |
| `direction` | point | down | The way it pours |
| `rate` | number | `200` | Particles a second |
| `speed` | number | `2` m/s, `120` px/s | The speed they leave at |
| `spread` | number | `0.1` | The most they turn from `direction`, in radians |
| `radius` | number | `0.05` m, `4` px | The mouth's radius |
| `temperature`, `smoke`, `fuel` | number | `20`, `0`, `0` | Gases: what each particle starts with |

Needs: `edit`.

### fluid.state

Each fluid (or those `ids` names) by ID: its `recipe`, `kind`, `particles`, `volume`, the
`bounds` and `middle` of its particles, their mean `speed` and the `fastest`, a liquid's mean
`density` over rest (1 at rest), or a gas's mean `temperature`, `hottest`, mean `smoke` and the
`fuel` left, the particles touching something (`contacts`) and the neighbor visits of the last
tick (`work`, the same on every machine). `points` adds that many particles' places, evenly
through them.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | every fluid | Fluids to report |
| `points` | integer | `0` | Particles' places to return, up to 256 |

Needs: `read`.

### fluid.check

Checks a recipe, or with none every recipe the world's fluids name, under `recipes` by path: its
schema `errors`, or its `kind` and `space` and, on a `stage` of its own (a session apart), what a
run of `seconds` made of it: a liquid falling as a block into a tank 24 particles wide, keeping
(`kept`, the share of its particles left) and `settled` (slower than 20 particle radii a second
at the end); a gas pouring from a burner. The stage reports what `fluid.state` does, with
`most_particles` and `most_work`, and `over_budget` names what passed the recipe's `budget`.
`problems` lists the world's fluids whose recipe can't be read, is of the other space or is over
its budget, and emitters and sinks that name no fluid (with the closest) or one of the other
space.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | every recipe the world names | A `.fluid.json` file |
| `stage` | boolean | `true` | Run each recipe alone |
| `seconds` | number | `2` | How long the stage runs, 0.1 to 30 |

Needs: `read`.

### fluid.preview

Runs a recipe alone on the stage `fluid.check` uses (a liquid's tank, a gas's burner) in a
session apart, with a camera and a sun, and returns under `samples` what `fluid.state` says at
each of `times`, with its `t`. With `capture`, it also draws the stage into a PNG at a time and
returns its `path`, `size` and `covered`, the share of the frame the fluid changed from the
background, so a recipe that draws nothing shows.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.fluid.json` file |
| `overrides` | object | | A merge patch over the recipe, to try a change |
| `times` | number[] | `[0.5, 1.5]` | Seconds into the stage to sample, up to 60 |
| `capture` | object | | `at` (seconds, up to 60), `out` (default `previews/<file>.png`) and `size` (`[width, height]`, default `[320, 240]`) |

```json
{"recipe": "liquids/water.fluid.json", "times": [1], "capture": {"at": 1}}
```

Needs: `read`, `filesystem`.

## Grains

Sand, mud, snow, rubble and flesh as glued grains, from `.grains.json` recipes
([scene format](scene-format.md#grains); `slash-cli schema grains`).

### grains.place

Places a recipe as a new `Grains3D` (a 3d recipe) or `Grains2D` (a 2d one) and returns its `id`,
`space`, `shape`, the `grains` and glue `links` its fill makes and their `mass`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.grains.json` file |
| `id` | string | the file's name | The new entity's ID |
| `at` | `[x, y, z]` or `[x, y]` | origin | Where, in meters or pixels |
| `shape` | string | `"box"`, or `"model"` or `"polygon"` with one given | What it fills: `"box"`, `"sphere"` (a disc in 2D), `"model"` (3D) or `"polygon"` (2D) |
| `fill` | `[x, y, z]` or `[x, y]` | none | The box's size (a sphere is its x across) |
| `model` | string | | With shape `"model"`: the model whose volume it fills |
| `polygon` | `[[x, y], ...]` | | With shape `"polygon"`: the outline it fills, in pixels from `at` |
| `bounds` | `[x, y, z]` or `[x, y]` | none | A box round it the grains stay in |
| `velocity` | `[x, y, z]` or `[x, y]` | none | The grains' starting velocity |
| `attach_to` | string | its own | The entity dormant and attached grains hold to (a bone's or a body's) |
| `parent` | string | | An entity to place it under |
| `overrides` | object | | A JSON Merge Patch over the recipe |

```json
{"recipe": "rubble/brick.grains.json", "id": "wall", "at": [0, 1, 0], "fill": [2, 2, 0.3]}
```

A PCG graph places grains with its `command` op calling `grains.place`, or spawns `Grains3D`
components directly.

Needs: `edit`.

### grains.state

Each body of grains (or those `ids` names) by ID: its `recipe`, `space`, `grains`, how many are
`dormant`, `attached` and `free`, the glue `links` still whole and `torn`, the `wounded` grains,
the `bounds` and `middle` of the grains, their mean `speed` and the `fastest`, the grains
touching something (`contacts`) and the neighbor visits of the last tick (`work`, the same on
every machine). `points` adds that many grains' places, evenly through them.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | every body | Bodies to report |
| `points` | integer | `0` | Grains' places to return, up to 256 |

Needs: `read`.

### grains.check

Checks a recipe, or with none every recipe the world's grains name, under `recipes` by path: its
schema `errors`, or its `space`, whether it is `glued` and how it `start`s and, on a `stage` of
its own (a session apart), what a run of `seconds` made of a loose block 16 grains wide dropped
into a box: what `grains.state` says, with `height` (the share of the block's height it kept: 1
stands, near 0 spreads flat), `held` (the share of its glue still whole), `settled` (slower than
20 grain radii a second at the end), `most_grains` and `most_work`; `over_budget` names what
passed the recipe's `budget`. `problems` lists the world's bodies whose recipe can't be read or
is of the other space, whose `attach_to`, `model` or `polygon` is missing or which are over
their budget, and activators that name no body (with the closest) or one of the other space.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | every recipe the world names | A `.grains.json` file |
| `stage` | boolean | `true` | Run each recipe alone |
| `seconds` | number | `2` | How long the stage runs, 0.1 to 30 |

Needs: `read`.

### grains.preview

Runs a recipe alone on the stage `grains.check` uses in a session apart, with a camera and a
sun, and returns under `samples` what `grains.state` says at each of `times`, with its `t`. With
`capture`, it also draws the stage into a PNG at a time and returns its `path`, `size` and
`covered`, the share of the frame the grains changed from the background.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.grains.json` file |
| `overrides` | object | | A merge patch over the recipe, to try a change |
| `times` | number[] | `[0.5, 1.5]` | Seconds into the stage to sample, up to 60 |
| `capture` | object | | `at` (seconds, up to 60), `out` (default `previews/<file>.png`) and `size` (`[width, height]`, default `[320, 240]`) |

```json
{"recipe": "flesh.grains.json", "overrides": {"glue": {"break": 0.6}}, "capture": {"at": 1}}
```

Needs: `read`, `filesystem`.

## Water

Oceans, lakes and rivers from `.water.json` recipes ([scene format](scene-format.md#water);
`slash-cli schema water`).

### water.place

Places a recipe as a new `Water3D` (a 3d recipe) or `Water2D` (a 2d one) and returns its `id`,
`kind`, `space`, its number of `waves`, the highest `crest` they can stack to and the longest
wave's `period` in seconds.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `recipe` | string | | A `.water.json` file |
| `id` | string | the file's name | The new entity's ID |
| `at` | `[x, y, z]` or `[x, y]` | origin | Where its surface rests, in meters or pixels |
| `size` | `[x, z]` or `[width, depth]` | `[20, 20]`, `[640, 200]` | A lake's or ocean's area in meters, or 2d water's width and depth in pixels |
| `path` | string | | A river's `Spline3D` entity (a 3d river needs one) |
| `width` | number | `4` | A river's width in meters |
| `parent` | string | | An entity to place it under |
| `overrides` | object | | A JSON Merge Patch over the recipe |

Needs: `edit`.

### water.sample

The water at up to 64 points, now or `ahead` seconds from now: under `points`, each one's
`water` (null where no water holds it), surface `height`, `normal`, the water's `velocity`,
`foam` (0 to 1), `depth` to the ground where it was measured, and how far the point is
`submerged` (negative above the surface). `time` is the water's clock.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `points` | array | | `[x, y, z]` or `[x, z]` meters, or `[x, y]` pixels for 2d water |
| `water` | string | the first that holds each point | A `Water3D` or `Water2D` entity |
| `ahead` | number | `0` | Seconds after now |

```json
{"points": [[0, 0, 0], [4, -1, 2]], "ahead": 0.5}
```

Needs: `read`.

## Particles

### particles.eval

Returns a [`Emitter2D`](scene-format.md#particles)'s,
[`GpuEmitter2D`](scene-format.md#gpu-particles)'s,
[`Emitter3D`](scene-format.md#3d-particles)'s or
[`GpuEmitter3D`](scene-format.md#gpu-particles-in-3d)'s live particles: how many, the box they
fill in the world and, with `list`, each one. Without `time`, the particles the world has after its
last tick; a `GpuEmitter2D`'s or `GpuEmitter3D`'s are made by running the steps its emitter kept
on the CPU, as every device runs them. With `time`, it runs the emitter's settings from the start
for that many seconds, from where the entity is, apart from the world, which it leaves unchanged:
what that many ticks would give, since the same seed, entity ID and ticks give the same particles. A
`GpuEmitter2D` or `GpuEmitter3D` whose process material doesn't load fails with the file's
errors.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `Emitter2D`, `GpuEmitter2D`, `Emitter3D` or `GpuEmitter3D` |
| `time` | number | | Seconds to run the settings from the start, 0 to 3600; preprocess runs first |
| `tick_seconds` | number | `1/60` | The tick length for `time`, above 0 and at most 1 |
| `list` | boolean | `false` | Also return each particle |
| `max_results` | integer | `32` | List at most this many, 1 to 256 |

Needs: `read`. The sparks of [examples/particles](../../examples/particles/) half a second after
they went off:

```json
{"id": "sparks", "list": true, "max_results": 2}
```

```json
{"alive":24,"bounds":[125.0635,58.4695,113.0968,114.781],"particles":[{"age":0.5,"color":[1,0.325,0.0833,0.1667],"position":[238.1602,134.3399],"rotation":-0.694,"scale":2.262},{"age":0.5,"color":[1,0.325,0.0833,0.1667],"position":[125.0635,136.8566],"rotation":0.6476,"scale":2.0231}]}
```

`bounds` is `[x, y, width, height]` round the particles' positions, or `null` when none are
alive. Each particle has its position in the world (particles in `local_space` are placed by
the entity's `Transform2D`), its rotation in radians clockwise, its scale, its color as
`[r, g, b, a]` and its age in seconds, in draw order. Numbers are rounded to four decimals.

A `Emitter3D`'s or `GpuEmitter3D`'s `bounds` are `[x, y, z, width, height, depth]` in meters,
and each particle has its `position` and `velocity` in the world, its `angle` in radians (the turn a
`"particles"` billboard draws it at), its `scale` along each of its axes, its `color` and its `age`,
in draw order (`view_depth` lists as `index`, since it needs a camera). The fountain of
[examples/particles-3d](../../examples/particles-3d/) after 40 ticks:

```json
{"alive":45,"bounds":[-2.7396,0.0276,-0.419,0.9195,0.9621,0.8001],"particles":[{"age":0.6667,"angle":0,"color":[0.55,0.8,1,1],"position":[-2.2196,0.7629,0.3811],"scale":[0.6667,0.6667,0.6667],"velocity":[-0.0294,-2.0406,0.5717]}]}
```

A `GpuEmitter2D` with [trails](scene-format.md#gpu-particle-trails) also returns `trails`, how
many draw (a particle's copies run on after it dies), and `trail_bounds`, the box round every
live particle and copy they draw through. With `list`, each particle has its `trail`: how many
of its copies are live, the `length` in pixels from it through them and where it `end`s.

```json
{"alive":4,"bounds":[58.7956,26.9748,146.1592,27.8562],"particles":[{"age":1.5,"color":[0.699,0.899,1,1],"position":[204.9548,54.831],"rotation":0,"scale":1,"trail":{"copies":12,"end":[159.7436,43.139],"length":46.7045}}],"trail_bounds":[24.3106,24.2416,180.6442,30.5893],"trails":4}
```

## Lights

### particles.bake_sdf

Bakes a [`ParticleColliderSdf3D`'s](scene-format.md#sdf-and-height-field-collision-3d) signed
distance field: the visible `Model3D`s on layers of its `bake_mask` under its parent (the whole
world for a root), with the CSG roots and `BlockMap3D`s there, whose triangles touch its box, at
its `resolution` and `thickness`. It writes a `.sdf.png` file and sets the collider's `texture`
to it, `slices_horizontal` to 1 and `slices_vertical` to the cells' depth. It returns the file,
how many meshes and triangles it measured, the cells along each axis and `problems` when there
are any: models that don't load, which it leaves out. A bake that comes out the same reports
`"unchanged": true` and records no undo step. Undo puts the file back as it was, removing it if
the bake made it, and sets the fields back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `ParticleColliderSdf3D` |
| `file` | string | its `texture`, else beside the scene, named after it and the entity | The `.sdf.png` file to write, project path |

Needs: `edit` and `filesystem`. Takes `dry_run`. The statue of
[examples/particle-sdf-collision-3d](../../examples/particle-sdf-collision-3d/):

```json
{"id": "statue_sdf"}
```

```json
{"cells":[16,16,16],"file":"main.statue_sdf.sdf.png","meshes":1,"triangles":4224}
```

An unknown ID fails at `/id` with a "did you mean"; an entity with no `ParticleColliderSdf3D`
fails at `/id`. A file that doesn't end in `.sdf.png` fails at `/file` (or `/id`, for its
`texture`). A box no triangle touches fails, and so does a resolution that isn't one or a field
of more than 2097152 cells.

### light.sample

Returns how lit points are: the color a white pixel of a lit sprite gets there from the scene's
[2D lights](scene-format.md#2d-lights), computed on the CPU as the GPU shades it, and each light
that reaches it. A check that needs no screenshot. Points are in the world's canvas. Given an
entity, it samples at its `Transform2D` position in the [canvas](scene-format.md#canvas-layers-and-parallax)
it draws in, with its `Sprite2D`'s (or `TileLayer2D`'s) `light_mask` and `z_index`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `points` | array of `[x, y]` | | The points, 1 to 256 of them. Give `points` or `id` |
| `id` | string | | An entity with a `Transform2D` |
| `light_mask` | integer | the entity's, or `1` | The draw's light mask, 0 to 1048575 |
| `z_index` | integer | the entity's, or `0` | The draw's z index, for the lights' z ranges |

Needs: `read`. In the scene of [examples/lights-2d](../../examples/lights-2d/), a point by the
torch and one behind the crate from it:

```json
{"points": [[96, 60], [200, 90]]}
```

```json
{"ambient":[0.12,0.12,0.2],"lit":true,"points":[{"color":[1.244,1.02,0.9],"lights":[{"color":[0.125,0.15,0.25],"id":"moon"},{"color":[0.999,0.75,0.45],"id":"torch","shadow":0}]},{"color":[0.245,0.27,0.45],"lights":[{"color":[0.125,0.15,0.25],"id":"moon"},{"color":[0,0,0],"id":"torch","shadow":1}]}]}
```

- `ambient` is the color of the sampled canvas's `AmbientTint2D`, and `lit` says whether
  anything lights that canvas; when nothing does, draws there are unshaded and every point is
  white. For an entity in a `ScreenLayer`, `layer` is the layer's ID, and only lights whose
  layer range holds its layer are listed.
- Each point's `color` is `[r, g, b]` after the ambient color and every light, before clamping,
  so a value above 1 means the light is saturated there.
- `lights` lists the lights that reach the point, in draw order, each with its color there times
  its alpha (what it adds with `blend_mode` `add`). A light with `shadow_enabled` and occluders
  in the scene, `Occluder2D`s or tiles' occluders, also has `shadow`, from 0 (lit) to 1
  (hidden by occluders). A light whose texture is clear at the point
  is left out.
- Normal maps aren't sampled: the pixel faces the viewer. Values are rounded to three decimals.
- A light that can't shine, such as one whose texture doesn't load, is left out and listed in
  `warnings` with its entity's ID and why.

### light.tune

Scales lights' energy until the frame reaches a brightness, for an agent that can't judge a
picture by eye: the 3D world through its current `Camera3D`, or a 2D world's lights. Each step
draws the frame on the CPU, as [`lighting.check`](#lightingcheck) does, measures its mean
brightness and clipped share, and scales every light by one factor toward `mean`, held back
while more than `clipped` of the frame clips; it learns from each step how brightness follows
energy (about as its 2.2nd root in 3D, which shades in linear light, and nearly in step in 2D)
and halves the gap once it has seen one factor too dark and one too bright. A light named in
`shares` is also scaled toward that share of the frame's brightness, measured by drawing the
frame without it. Energies keep three decimals. It stops when the mean is within 0.02 of
`mean`, the clipped share is at most `clipped` and each share is within 0.02 (`converged`), or
after `iterations` steps; then it keeps the closest frame that clipped least. One undo step puts
every energy back.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `mean` | number | `0.4` | The frame's mean brightness to reach, 0.02 to 0.98 |
| `clipped` | number | `0.02` | The largest share of the frame that may clip |
| `shares` | object | | The share of the frame's brightness, 0 to 1, each named light should give, by entity ID |
| `ids` | array | every light that shines | The lights to scale, by entity ID (at most 32) |
| `scale` | number | `0.25` | Image pixels per window pixel, from 0.05 to 1 |
| `iterations` | integer | `6` | The most steps, 1 to 16 |

Needs: `edit`. Takes `dry_run`. It returns each light it changed with its energy `from` and
`to`, the exposure `before` and `after` (with the `shares` measured), the steps taken and
whether it `converged`. [examples/light-tools](../../examples/light-tools/) brings a street at
dusk to a mean of 0.35:

```json
{"mean": 0.35, "scale": 1}
```

```json
{"after":{"clipped":0.0183,"mean":0.3603},"before":{"clipped":0.0,"mean":0.1498},"changes":[{"field":"light_intensity_lux","from":400.0,"id":"dusk","to":4189.112,"type":"SunLight3D"},{"field":"light_intensity_lumens","from":3000.0,"id":"lamp_east","to":31418.342,"type":"PointLight3D"},{"field":"light_intensity_lumens","from":6000.0,"id":"lamp_west","to":62836.684,"type":"PointLight3D"}],"converged":true,"iterations":2}
```

With physical light units on, it scales a 3D light's `light_intensity_lux` or
`light_intensity_lumens` and leaves its `light_energy`; each change names the `field`. Targets
that can't all be met, such as a mean that only comes with clipping, end with `converged` false
and the closest frame kept.

An unknown light in `ids`, or in `shares` (at `/shares/<id>`), fails with a "did you mean", and
a world with no light that shines and has an ID fails.

### lighting.check

Looks at the world's lighting, for an agent that can't judge a picture by eye: the 3D world
through its current `Camera3D`, or a 2D world's `PointLight2D`s and `SunLight2D`s. It draws the frame on the CPU, as [`frame.capture`](#framecapture) does, so the
numbers are the same on every machine, and returns its `exposure`: the `mean`, 5th (`p5`) and
95th (`p95`) percentile of its pixels' brightness from 0 to 1 (Rec. 709's weights over the drawn
colors), and the shares of pixels `clipped` (a channel at full brightness) and `crushed`
(brightness below 0.02). With `lights`, it draws the frame again without each light that
shines (its `light_energy`, or a 2D light's `energy`, at 0 for the drawing, then put back) and says what share of the frame
it lights (`lit`: brightness changed by two 8-bit steps or more), what share of the frame's
brightness it adds (`share`), and what would not be clipped without it (`clips`). Lights baked
whole into lightmaps (`light_bake_mode` `"static"`) say `baked`, as taking them away changes
only moving meshes. The check changes nothing.

`problems` lists what to fix, each with a `kind`, a `message` and, for a light, its `id`:

| Kind | When |
| --- | --- |
| `overexposed` | More than 5% of the frame is clipped |
| `crushed` | More than 40% of the frame is nearly black |
| `dark`, `bright` | The mean brightness is below 0.08 or above 0.8 |
| `flat` | The 5th to 95th percentile spans less than 0.1 |
| `unlit` | A light lights under 0.1% of the frame: out of range, shadowed, culled or facing away |
| `clips` | Without a light, more than 2% of the frame would not be clipped |

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `scale` | number | `0.25` | Image pixels per window pixel, from 0.05 to 1 |
| `lights` | boolean | `true` | Measure each light, drawing the frame once more per light |
| `ids` | array | every light that shines | The lights to measure, 3D or 2D, by entity ID (at most 32, in ID order) |

Needs: `read`. A courtyard with a flood light at an energy of 40 and a lamp out of view:

```json
{"scale": 1}
```

```json
{"exposure":{"clipped":0.0617,"crushed":0.0,"mean":0.6461,"p5":0.5793,"p95":0.946},"lights":[{"clips":0.0617,"id":"flood","lit":0.0701,"share":0.042,"type":"SpotLight3D"},{"id":"porch_lamp","lit":0.0,"share":0.0,"type":"PointLight3D"},{"clips":0.0055,"id":"sun","lit":0.6338,"share":0.3965,"type":"SunLight3D"}],"problems":[{"kind":"overexposed","message":"6.2% of the frame is clipped to full brightness"},{"id":"flood","kind":"clips","message":"\"flood\" pushes 6.2% of the frame to full brightness"},{"id":"porch_lamp","kind":"unlit","message":"\"porch_lamp\" lights nothing in view: out of range, shadowed, culled or facing away"}],"size":[160,90]}
```

A frame with no 3D meshes and no 2D light fails, and an unknown light in `ids` fails at its path with a "did you
mean". [examples/lighting-check](../../examples/lighting-check/) fixes a courtyard's lights.

## Global illumination

### lightmap.bake

Bakes a [`BakedLighting3D`'s](scene-format.md#baked-lightmaps) light and [light
probes](scene-format.md#light-probes): the `Model3D`s whose `lighting_mode` is `"static"` under its
parent (the whole world for a root), lit by the lights there whose `light_bake_mode` isn't
`"disabled"` and by its environment, with shadows and bounces. It unwraps the meshes into lightmap
UVs, traces their light and the probes' on the CPU, or with `"device": "gpu"` on a GPU that traces
rays (Vulkan with ray queries, Metal on a Mac whose GPU supports ray tracing, or Direct3D 12 with
DXR 1.1: the same light but for rounding), then writes a `.lightmap.json` file and its texels in an
`.hdr` file beside it, and sets the BakedLighting3D's `light_data` to the file. It returns the
files, how many meshes and lights it baked, how many `probes`, the size of a slice, how many slices,
with `device` the one that traced it (`"cpu"` where no GPU traces rays) and `problems` when there
are any: models or textures that don't load, meshes with no entity ID and model parts with a skin,
which it leaves out. A bake that comes out the same reports `"unchanged": true` and records no undo
step. Undo puts both files back as they were, removing them if the bake made them, and sets
`light_data` back; redo writes the bake again. Meshes draw with the new lightmap, and moving meshes
with the new probes, at the next command or tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `BakedLighting3D` |
| `file` | string | its `light_data`, else beside the scene, named after it | The `.lightmap.json` file to write, project path |
| `device` | string | `"cpu"` | `"gpu"` traces on a GPU that traces rays, else on the CPU |

Needs: `edit` and `filesystem`. Takes `dry_run`. The courtyard of
[examples/lightmaps-3d](../../examples/lightmaps-3d/):

```json
{"id": "lightmap"}
```

```json
{"file":"main.lightmap.json","lights":1,"meshes":3,"probes":234,"size":[128,64],"slices":1,"texture":"main.lightmap.hdr"}
```

An unknown ID fails at `/id` with a "did you mean"; so does an entity with no `BakedLighting3D`. A
file that doesn't end in `.lightmap.json` fails at `/file` (or `/id`, for its `light_data`).

### voxel_lighting.bake

Bakes a [`VoxelLighting3D`'s](scene-format.md#voxelgi) cells: the `Model3D`s whose `lighting_mode`
is `"static"` under its parent (the whole world for a root) that touch its box, voxelized at its
`subdiv` with their albedo, emission and normals. It writes a `.voxellight.json` file and sets the
VoxelLighting3D's `data` to it. Lights aren't baked: the renderer injects them into the cells as the
game runs. It returns the file, how many meshes it voxelized, how many `cells` it made, the cells
along each axis (`size`), the octree's `levels`, and `problems` when there are any: models or
textures that don't load, which it leaves out. A bake that comes out the same reports `"unchanged":
true` and records no undo step. Undo puts the file back as it was, removing it if the bake made it,
and sets `data` back; redo writes the bake again. Meshes draw with the new cells at the next command
or tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with a `VoxelLighting3D` |
| `file` | string | its `data`, else beside the scene, named after it and the entity | The `.voxellight.json` file to write, project path |

Needs: `edit` and `filesystem`. Takes `dry_run`. The room of
[examples/voxel-gi-3d](../../examples/voxel-gi-3d/):

```json
{"id": "gi"}
```

```json
{"cells":12104,"file":"main.gi.voxellight.json","levels":7,"meshes":4,"size":[64,32,64]}
```

An unknown ID fails at `/id` with a "did you mean"; an entity with no `VoxelLighting3D` fails at `/id`. A
file that doesn't end in `.voxellight.json` fails at `/file` (or `/id`, for its `data`).

### occluder.bake

Bakes an [`Occluder3D`'s](scene-format.md#occlusion-culling) shape from the scene's meshes:
every visible `Model3D` whose `layers` share a bit with its `bake_mask` and whose material isn't
transparent (the entity's `Surface3D`, else each model surface's own), placed in the occluder's
space, each surface simplified with meshoptimizer until it would stray
`bake_simplification_distance` meters, then duplicate corners and triangles merged. It sets the
occluder's `shape` to `"array"` with the `vertices` and `indices` it made, and returns how many
`vertices` and `triangles` that is, and `problems` when there are any: models that don't load,
which it leaves out. A bake that comes out the same reports `"unchanged": true` and records no
undo step. Culling uses the new shape at the next command or tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | An entity with an `Occluder3D` |

Needs: `edit`. Takes `dry_run`. The tower of
[examples/occlusion-culling](../../examples/occlusion-culling/), the only mesh on its
`bake_mask`:

```json
{"id": "tower_occluder"}
```

```json
{"triangles":12,"vertices":8}
```

An unknown ID fails at `/id` with a "did you mean"; an entity with no `Occluder3D` fails at
`/id`. With nothing to bake (no visible, opaque mesh on a `bake_mask` layer) it fails with
`-32002` and changes nothing.

## HLODs

### hlod.build

Merges a group's models into one coarse stand-in, a hierarchical LOD that draws in their place
further away (see [visibility ranges and HLODs](scene-format.md#visibility-ranges-and-hlods)).
Each surface of each `Model3D` model goes in at the finest of its LODs with at most `detail` times
its triangles, or its coarsest, placed where its entity is in the world; surfaces that share a
material merge into one, and parts a skin deforms are left out. It writes the stand-in as a `.glb`
and makes its entity (or updates it, when `id` exists) at the middle of the group's bounds, in
world space, with a `Model3D` drawing the file and a `VisibilityRange3D` whose `begin` is
`distance`. Each model's `VisibilityRange3D` `parent` is set to it, so it draws only while the
camera is nearer. Returns the stand-in's `id` and `file`, the `sources` merged, their
`source_triangles`, the stand-in's `triangles` and `materials`, and the `distance`. Undo takes
back the entities and the file.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `root` | string | | An entity: the models of it and every entity under it |
| `ids` | string array | | The entities whose models it merges, instead of `root` |
| `id` | string | `root` + `"_hlod"`, else `"hlod"` | The stand-in's entity |
| `file` | string | beside the scene, `<scene>.<id>.glb` | The `.glb` file to write |
| `distance` | number | four times the group's radius, in whole meters | Where the stand-in takes over |
| `detail` | number | `0.25` | The share of each surface's triangles kept at most: `1` all, `0` the coarsest LOD |

Needs: `edit`, `filesystem`. Takes `dry_run`. The village of
[examples/hlod](../../examples/hlod/):

```json
{"root": "village", "distance": 30}
```

```json
{"distance":30.0,"file":"main.village_hlod.glb","id":"village_hlod","materials":2,"source_triangles":792,"sources":["house_1","house_2","house_3","house_4","house_5","house_6"],"triangles":252}
```

Give `root` or `ids`, not both. An unknown ID fails with a "did you mean"; an entity in `ids`
with no `Model3D` drawing a model file fails at its `/ids/<n>`, and a `root` with none under it
at `/root`. A `file` that isn't a `.glb` fails at `/file`.

## UI and text

### ui.layout

Returns where [controls](scene-format.md#ui-and-text) are on screen, in drawing order, with the
lines each label, button, progress bar and text field shows, how each
[button](scene-format.md#buttons) draws, each [slider](scene-format.md#sliders)'s value, where
each [text field](scene-format.md#text-fields)'s caret and selection are, how far each
[scroll container](scene-format.md#scrolling) is scrolled and what its clip cuts off, which
[popup menus](scene-format.md#menus) are open and where their items are, which control has
focus and which is hovered, and the mistakes that keep controls from laying out or working as
written. A check that needs no screenshot.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | all | Only these controls (and the popups of these menus), and only their problems |
| `viewport` | `[width, height]` | the project's `window` size | The viewport to lay out in, to try another window size |

Needs: `read`. In the scene of [examples/ui-and-text](../../examples/ui-and-text/), the panel and
the sign on a smaller window:

```json
{"ids": ["panel", "sign"], "viewport": [480, 270]}
```

```json
{"controls":[{"id":"panel","rect":[90,45,300,180]},{"id":"sign","lines":["出口 Exit"],"missing_glyphs":2,"rect":[424,8,44,22]}],"viewport":[480,270]}
```

- `rect` is `[x, y, width, height]` in the viewport: the box round the control as it draws,
  turned and scaled, and placed by its [canvas layer](scene-format.md#canvas-layers-and-parallax)
  if it is in one, which `layer` names. A control hidden by its own, a parent's or its layer's
  `visible` has `"visible": false`.
- A label has `lines`, the lines it shows, without trailing spaces, those cut ending with the
  ellipsis. A button with text has its lines too, and a progress bar showing its percentage has
  it as its one line, e.g. `["72%"]`. `overflow` is `true` when a line is wider than the rect or
  lines don't fit its height. `rtl` is `true` when its lines go right to left (a list of one
  `true` or `false` per line when only some do). `missing_glyphs` counts characters no font has,
  `system_glyphs` characters drawn from fonts installed on the machine (other machines may lack
  them), and `font_error` says why its font didn't load, in which case the built-in font drew
  it.
- A `Button`, `CheckBox`, `ToggleSwitch`, `Dropdown`, `MenuButton` or `ImageButton` has `draw_mode`:
  `"normal"`, `"hover"`, `"pressed"`, `"hover_pressed"` or `"disabled"`. A toggle button that is on
  (a check box that is checked) draws `"pressed"`, and `"hover_pressed"` while hovered; a button its
  shortcut just pressed draws `"hover_pressed"` for 0.2 seconds. The control with focus has
  `"focused": true`, and the one under the mouse `"hovered": true`.
- `popups` lists the popup menus open, the last on top: `id`, the `PopupList`, `Dropdown` or
  `MenuButton` it belongs to, `rect` in the viewport, `items` (each with its `text`, `rect` in
  the viewport and `"selectable": false` for a separator or a disabled item), `focused_item`
  while an item is focused, and `scroll` and `scroll_max` when it scrolls. From
  [examples/ui-menus](../../examples/ui-menus/):

  ```json
  {"popups":[{"id":"game","items":[{"rect":[4,36,89,22],"text":"New Game"},{"rect":[4,62,89,22],"selectable":false,"text":"Load"},{"rect":[4,88,89,0],"selectable":false,"text":""},{"rect":[4,92,89,22],"text":"Quit"}],"rect":[0,30,97,90]}]}
  ```

- `tooltip` is the [tooltip](scene-format.md#tooltips-and-drag-and-drop) shown: `id`, the
  control it belongs to (or the popup menu whose item's it is), `text` and `rect` in the viewport.
  It is left out when `ids` doesn't name its control.
- `drag` is the drag going on: `from`, the control dragged, `data`, what it carries, `position`,
  the pointer, `over`, the control that would take the drop there (left out for none), and
  `preview`, the control following the pointer, or `preview_text`, a text field's dragged text.
  From [examples/ui-drag-and-drop](../../examples/ui-drag-and-drop/):

  ```json
  {"drag":{"data":{"id":"sword","kind":"item"},"from":"sword","over":"slot_3","position":[152,64],"preview":"sword_ghost"}}
  ```

- A `Slider` has `value`, on its step and in range, and `ratio`, how far along it is from 0 to
  1, e.g. `{"id": "volume", "ratio": 0.8, "rect": [66, 147, 226, 16], "value": 80}`. A
  `ScrollBar` has them too.
- A `ScrollBox` has `scroll`, `[horizontal, vertical]` pixels scrolled, `scroll_max`, how
  far each can go, and `scroll_bars`, the bars showing (`"horizontal"`, `"vertical"`), from
  [examples/ui-scrolling](../../examples/ui-scrolling/):
  `{"id": "log", "rect": [8, 8, 160, 164], "scroll": [0, 41], "scroll_bars": ["vertical"], "scroll_max": [0, 172]}`.
- A control a [clipping](scene-format.md#scrolling) parent cuts off has `shown_rect`, the part
  that shows, or `"clipped": true` when none of it does; `rect` is still where it is.
- A `TextField`'s `lines` are what it shows: its text with an input method's composition at the
  caret, a secret field's dots, or its placeholder. It has `line_edit`, from
  [examples/text-input](../../examples/text-input/):

  ```json
  {"focused":true,"id":"name","line_edit":{"caret_column":7,"editing":true,"selection":[0,7]},"lines":["Mira 未来"],"rect":[40,42,240,30]}
  ```

  `caret_column` counts characters before the caret; `editing` is listed while it takes typing,
  `selection` (`[from, to)` in characters) while text is selected, `ime` while an input method
  is composing, `placeholder` while the placeholder shows, and `visible` (`[from, to)` of what
  it shows) when text is scrolled out of the field. A font that doesn't load is `font_error`.
- A `TextArea`'s `lines` are its rows in view, with an input method's composition at the caret
  or its placeholder. It has `text_edit`, from
  [examples/text-editor](../../examples/text-editor/):

  ```json
  {"focused":true,"id":"letter","lines":["Meet me at the old lighthouse before","the tide turns.","","\tBring the lantern.","Kai"],"rect":[16,38,288,124],"text_edit":{"caret":[4,3],"rows":7,"v_scroll_bar":{"grabber":[296,79.7143,8,74.2857]},"visible_lines":[1,4]}}
  ```

  `caret` is `[line, column]`, from 0, the column counting characters; `selection`
  (`[[line, column], [line, column]]`, in text order) is listed while text is selected, `ime`
  while an input method is composing, `placeholder` while the placeholder shows,
  `visible_lines` (the first and last lines with a row in view) when some are scrolled out,
  `rows` when wrapping makes more rows than lines, `v_scroll_bar` and `h_scroll_bar` while
  they show (`grabber`, the grabber's rect on screen, for a drag with
  [`input.inject`](#inputinject)), `search_results` (`[line, column]` of each match of its
  `search_text` in view), `gutters` and `line_height` while it draws
  [gutters](scene-format.md#gutters-and-line-numbers), and `font_error` for a font that doesn't
  load. Each gutter has its `name` (a `CodeEditor`'s are `main_gutter` and `line_numbers`) and
  `rect` on screen, from the first row's top: a line in view is
  `(line - visible_lines[0]) * line_height` below it when scrolled to a whole row, as in
  [examples/code-editor](../../examples/code-editor/):

  ```json
  "gutters":[{"name":"main_gutter","rect":[12,12,26,152]},{"name":"line_numbers","rect":[38,12,36,152]}],"line_height":26
  ```

  The gutters' text is left out of `lines`.
- `problems` lists, for each control, a `children` entry that can't be laid out (no such
  entity, not a control, the control itself, a second parent or a loop), a second container on
  one entity, a theme override name its type doesn't have, with the closest one, a style box
  override with a mistake, a theme that doesn't load, a `theme_type_variation` no theme
  defines, a font or texture that doesn't load, a button `shortcut` entry that isn't a binding
  or names no action, a `button_group` on a button without `toggles`, a `Label` on a button
  entity (a button draws its own text), two buttons on one entity, a `focus_*` field that
  names no control, a `TextField` with a `Label` or button on its entity, a
  `secret_character` longer than one character, a `TextArea` with a `Label`, button or
  `TextField` on its entity, a menu item's `checkable` that isn't `none`, `check` or `radio`, a
  `PopupList` on a control entity, an `Dropdown`'s `selected` past its options, a
  `tooltip_text` on a control the pointer passes by, a `drag_preview` that isn't a control with
  no parent and a `DragAndDrop` on an entity with no `Widget`. Each has
  the
  control's `id`, the JSON Pointer `path` of the value in the entity and a `message`:

```json
{"id":"hint","message":"Label has no colors item \"font_colour\"; did you mean \"font_color\"?","path":"/components/Widget/theme_override_colors/font_colour"}
```

An ID that names no entity, or an entity with no `Widget` or other UI component, is an error at
its place in `ids`.

### ui.theme

Returns the theme items a control uses, each with its value and where it comes from: its
`theme_override_*` fields, a [theme](scene-format.md#themes) file, or the default theme.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The control |
| `items` | array of strings | all | Only these: kinds (`"colors"`, `"constants"`, `"fonts"`, `"font_sizes"`, `"styles"`) or items such as `"constants/separation"` |

Needs: `read`. In the scene of [examples/ui-containers](../../examples/ui-containers/), a slot's
panel, from the theme's `Slot` variation:

```json
{"id": "slot_0", "items": ["styles"]}
```

```json
{"items":[{"from":"ui/game.theme.json","item":"styles/panel","value":{"bg_color":[0.2,0.22,0.3,1.0],"content_margin":8.0,"corner_radius":6}}]}
```

- `item` is `"kind/name"`, sorted by kind then name. Every item the control's types have is
  listed: an entity with a `Label` and a `Panel` has both types' items.
- `from` is `"override"`, the project path of the theme file that gave it, or `"default"`.
- Style boxes are written as in a theme file, with only the fields that differ from a flat
  box's defaults.
- An item name the control doesn't use is an error at its place in `items`, with the closest
  one; so is an `id` that names no entity or no control.

### ui.press

Presses a [`Button`, `CheckBox`, `ToggleSwitch`, `Dropdown`, `MenuButton` or
`ImageButton`](scene-format.md#buttons) at the next tick, as a click released over it would: a
toggle button toggles (and turns the others in its `button_group` off), an `Dropdown` or
`MenuButton` opens its list (or closes it, if open) with the option shown or its first item
focused, as a key would, then it emits `pressed`. Nothing else about the pointer or focus changes.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The button |

Needs: `run`. Changes no entities until the next `step`, so there is nothing to undo; a failed
`batch` takes the press back.

```json
{"id": "play"}
```

```json
{"tick":4}
```

`tick` is the tick it is pressed at, which the next `step` runs. An ID that names no entity is an
error with the closest one, and so are an entity with neither button component and a disabled
button.

To press a button the way a player does, with hover, focus, `button_down` and `button_up`, send
the click or tap with [`input.inject`](#inputinject) instead.

### ui.popup

Opens a [popup menu](scene-format.md#menus): a `PopupList` at its `position` (setting
`visible`), or an `Dropdown`'s or `MenuButton`'s list below it, as their `show_popup` does,
with the option shown (or the first item) focused. Any other popup closes. `"open": false`
closes it instead.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The `PopupList`, `Dropdown` or `MenuButton` |
| `open` | boolean | `true` | `false` closes it |

Needs: `run`. A `PopupList` or `MenuButton` emits `about_to_popup` as it opens and
`popup_hide` as it closes; there is nothing to undo. From [examples/ui-menus](../../examples/ui-menus/):

```json
{"id": "context"}
```

```json
{"open":["context"]}
```

`open` lists the popups open now. Unlike a press, opening an option button's or menu button's
list this way doesn't press the button. An ID that names no entity is an error with the closest
one, and so are an entity with none of the three components and a button that is hidden.

### ui.select

Picks an item of a [popup menu](scene-format.md#menus) at the next tick, as a click on it would,
whether its list is open or not: an `Dropdown` selects the option, setting `selected` and
emitting `item_selected` (unless it is selected already and `allow_reselect` is off); a
`PopupList` or `MenuButton` emits `id_pressed` and `index_pressed`. An open list closes as a
click would close it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The `PopupList`, `Dropdown` or `MenuButton` |
| `index` | integer | | The item's index |
| `item_id` | integer | | The item's `id` (its index, if it has none) |
| `text` | string | | The first item with this text |

Needs: `run`. Give one of `index`, `item_id` and `text`. From
[examples/ui-menus](../../examples/ui-menus/):

```json
{"id": "context", "text": "Rename"}
```

```json
{"index":3,"tick":5}
```

`index` is the item picked and `tick` the tick it is picked at, which the next `step` runs. An
item that doesn't exist (with the closest text), a separator, a disabled item and a disabled
button are errors at their param.

### ui.drag

Drags one control onto another at the next tick, as the mouse would from the middle of `from` to
the middle of `to`: `from` (or the first parent that gives something) gives its
[`DragAndDrop`](scene-format.md#tooltips-and-drag-and-drop) `drag_data` or a text field's
selection, and `to` (or the first parent that takes it) takes it if one of its `can_drop`
patterns matches, or as a text field takes text.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `from` | string | required | The control dragged |
| `to` | string | required | The control it is dropped on |

Needs: `run`. The tick emits `drag_begin` from the control dragged, `drop_data` from the one
that takes it (data `{"data", "from", "position"}`) and `drag_end` (data `{"successful"}`);
read them with [`events.read`](#eventsread). What a drop changes is up to the game's code. From
[examples/ui-drag-and-drop](../../examples/ui-drag-and-drop/):

```json
{"from": "potion", "to": "sword"}
```

```json
{"tick":32}
```

`tick` is the tick the drag happens at, which the next `step` runs. Nothing happens when `from`
gives nothing. An ID that names no entity (with the closest one) or an entity that isn't a
control is an error at its param. To drag the way a player does, with the pointer moving over
other controls, send the mouse events with [`input.inject`](#inputinject).

### ui.tooltip

Shows a control's [tooltip](scene-format.md#tooltips-and-drag-and-drop) now, below the middle of
the control: its `tooltip_text`, or the first parent's up to one that stops the mouse. `"show":
false` hides the tooltip shown instead.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | The control; needed unless `show` is `false` |
| `show` | boolean | `true` | `false` hides the tooltip |

Needs: `run`. From [examples/ui-drag-and-drop](../../examples/ui-drag-and-drop/):

```json
{"id": "trash"}
```

```json
{"tooltip":{"id":"trash","text":"Drop an item here to throw it away"}}
```

`tooltip` is `null` when the control has none. [`ui.layout`](#uilayout) gives the tooltip's
rect. Mouse motion and presses hide it as they would hide one the pointer showed.

### ui.focus

Gives a control focus, and shows it: `ui_accept` (Enter or Space) presses a focused button, a
focused `TextField` starts editing, and `ui_up`, `ui_down`, `ui_left`, `ui_right`, Tab and
Shift+Tab move focus on from it. `null` takes focus away.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string or null | required | The control, or `null` for none |

Needs: `run`. Emits `focus_exited` and `focus_entered` at the next `step`.

```json
{"id": "play"}
```

```json
{"focused":"play"}
```

`focused` is the control with focus now, or `null`. A control that is hidden, or whose
`focus_mode` is `"none"` (the default for controls other than buttons and `TextField`s), can't
take focus, and that is an error. [`ui.layout`](#uilayout) marks the control with focus
`"focused": true`.

### ui.accessibility

Returns what a screen reader gets: the [accessibility tree](scene-format.md#accessibility) of the
controls that fill it. Each element has its `role`, and where it has them its `name`,
`description`, `value`, `placeholder`, `tooltip`, `live`, `popup` (`list` or `menu`), `checked`,
`range` (`[value, min, max, step]`), `color`, `selection` (`[from, to]` in characters), `rect`
(`[x, y, w, h]` on screen), `selected`, `focused`, `flags`, `actions` (besides `focus`, `blur`,
`show_tooltip`, `hide_tooltip` and `scroll_into_view`, which every control takes), the related
controls (`controls`, `described_by`, `labeled_by`, `flow_to`, `radio_group`) and `children`. An
open popup menu is a `menu` element with an element per item (`item` is its index).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | all | Only these controls, each with what is under it |
| `viewport` | `[width, height]` | the project's window size | The viewport to lay out in |
| `hidden` | boolean | `false` | Include hidden controls, flagged `hidden` |

Needs: `read`. From [examples/accessibility](../../examples/accessibility/):

```json
{"ids": ["volume"]}
```

```json
{"enabled":true,"tree":[{"actions":["decrement","increment","set_value"],"id":"volume","labeled_by":["title"],"name":"Volume","range":[50,0,100,10],"rect":[10,100,161,16],"role":"slider"}]}
```

`enabled` says whether controls serve a screen reader now (project.json's
`ui.accessibility_support`). `problems` lists controls that can take focus with no name,
`accessibility_name`s holding the control's class name or a control character, and related
controls that aren't controls, each with the JSON Pointer of the field to fix; with `ids`, only
those of the controls returned.

### ui.accessibility_action

Does what a screen reader asks of a control, with these actions: `click`
presses a button at the next tick (as [`ui.press`](#uipress)) or, with `item`, picks an open
popup menu's item (as [`ui.select`](#uiselect)); `focus` and `blur` give and take focus;
`show_tooltip` and `hide_tooltip`; `scroll_into_view` scrolls the `ScrollBox` it is in to
show it; `increment` and `decrement` step a `Slider`, `ScrollBar` or `ProgressBar` by its step
(1 without one); `set_value` sets a Range's number or a text field's text; `scroll_up`,
`scroll_down`, `scroll_left` and `scroll_right` scroll a `ScrollBox` by a page (an eighth
of one with `value` `"item"`) and `set_scroll_offset` to `value` `[x, y]`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The control, or the open popup menu's owner |
| `action` | string | required | One of the actions above |
| `item` | integer | | A popup menu item's index, for `click` |
| `value` | any | | `set_value`'s number or text, `set_scroll_offset`'s `[x, y]`, or `"item"` |

Needs: `run`. Takes `dry_run`, and one `undo` reverts what it set.

```json
{"id": "volume", "action": "increment"}
```

```json
{"tick":1}
```

An action the control doesn't take, a disabled button or an item that can't be picked is an
error that says why.

### ui.search

Finds text in a [`TextArea`](scene-format.md#searching-and-highlighting-code): the next place it
occurs from a position (the caret unless told), going round past the end to the start, or with
`backwards` from the position back, round past the start. With `all`, every place it occurs, in
order from the start.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The `TextArea` |
| `text` | string | its `search_text` | What to find |
| `flags` | array of strings | its `search_flags` | `match_case`, `whole_words` (with a symbol, a space or the line's edge on each side) and `backwards` |
| `from` | `[line, column]` | the caret | Where to look from; a match may start there |
| `all` | boolean | `false` | Return every match instead |
| `max_results` | integer | `100` | With `all`, at most this many matches, 1 to 10000 |

Needs: `read`. From [examples/code-editor](../../examples/code-editor/):

```json
{"id": "script", "text": "player", "from": [12, 0], "flags": ["backwards"]}
```

```json
{"found":[11,1]}
```

`found` is `[line, column]`, from 0, the column counting characters, or `null` when the text
occurs nowhere. With `all`, the reply is `{"matches": [[line, column], ...], "count": n}`,
`count` covering every match. An empty `text`, no `text` for a `TextArea` with no
`search_text`, and a `from` past the text are errors at the param's path. Case is ignored
unless `match_case`, for Latin, Greek and Cyrillic letters.

### ui.clipboard

Returns the clipboard [text fields](scene-format.md#text-fields) cut, copy and paste with;
`text` sets it first. Headless runs and tests have the session's own clipboard; a game running
in a window shares the system's.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string | | Text to put on the clipboard, up to 65536 bytes |

Needs: `run`. After selecting all of a field's text and copying it (`ui_text_select_all`, then
`ui_copy`):

```json
{}
```

```json
{"text":"Mira 未来"}
```

### text.measure

Returns text's size in a font, as a `Label` lays it out: its width and height, the line height
and each line, wrapped to a width if asked. Nothing changes; use it to check that text fits
before setting it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string | required | The text, up to 65536 bytes; lines break at `"\n"` |
| `font` | string | the built-in font | A `.ttf`, `.otf` or [`.font.json`](scene-format.md#fonts) file |
| `font_size` | integer | `16` | In pixels, 1 to 1024 |
| `autowrap_mode` | `"off"`, `"arbitrary"`, `"word"` or `"word_smart"` | `"off"` | Where lines wrap, as `Label`'s |
| `width` | number | | The width to wrap to; required with `autowrap_mode` |
| `direction` | `"auto"`, `"ltr"` or `"rtl"` | `"auto"` | Each paragraph's base direction, as `Label`'s `text_direction`; `auto` takes its first letter's |
| `language` | string | | A BCP 47 tag, such as `"ar"` or `"ja"`, which picks [fallback fonts](scene-format.md#fonts) |

Needs: `read`.

```json
{"text": "The tower is quiet. Mira's lantern still burns.", "autowrap_mode": "word", "width": 200}
```

```json
{"ascent":17,"line_height":22,"lines":["The tower is quiet. Mira's","lantern still burns."],"size":[174,44]}
```

`size` is `[width, height]`: the widest line, and `line_height` times the lines. A `Label` adds
its `line_spacing` (3 by default) between lines, and `paragraph_spacing` between paragraphs.
`ascent` is from the top of a line to its baseline. `rtl` is `true` when the lines go right to
left, or one `true` or `false` per line when only some do. `missing_glyphs` counts characters no
font has and `system_glyphs` characters drawn from fonts installed on the machine. A font that
doesn't load is an error at `/font`, and a `language` that isn't a BCP 47 tag at `/language`:

```json
{"text": "الإصدار 1.2 (beta)", "font": "fonts/ui.font.json"}
```

```json
{"ascent":17,"line_height":22,"lines":["الإصدار 1.2 (beta)"],"rtl":true,"size":[142,22]}
```

## Input

Events from keys, the mouse, touches and gamepads press
[actions](project-format.md#input-actions) that gameplay code asks about. Events wait in a queue
and apply at the start of the next tick, so `input.inject` then `step` plays out the same way
every run. The examples here are from [examples/input-actions](../../examples/input-actions/).

### input.inject

Queues input events for the next tick, as if a player sent them. Gameplay code sees them exactly
as it sees a real keyboard, mouse, touch screen or gamepad.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `events` | array of 1 to 256 events | required | Events in order |

Needs: `run`. Changes no entities, so there is nothing to undo; a failed command, or a `batch` or
dry run that steps past the events, leaves them queued.

```json
{"events": [{"type": "key", "physical_key": "D", "pressed": true}]}
```

```json
{"queued":1,"tick":0}
```

`queued` is how many events wait now; `tick` is the tick they apply at, which the next `step`
runs. Each event has a `type`:

| `type` | Fields | Meaning |
| --- | --- | --- |
| `key` | `key` or `physical_key`, `pressed`, `echo`, `shift`, `ctrl`, `alt`, `meta` | A key pressed or released, by [name](project-format.md#input-actions). Give either name and the event has both, as a US keyboard's would. `echo` is a repeat while held |
| `mouse_button` | `button`, `position`, `pressed`, `double_click`, `factor`, the modifiers | A mouse button pressed or released. The wheel is a press and a release of `wheel_up` and the rest; `factor` is how far it turned |
| `mouse_motion` | `position`, `relative` | The mouse moved. `relative` defaults to the distance from the last position |
| `screen_touch` | `index`, `position`, `pressed`, `double_tap` | A finger touched or left the screen. `index` is which finger, from 0 |
| `screen_drag` | `index`, `position`, `relative` | A finger moved |
| `joypad_button` | `button`, `pressed` | A gamepad button pressed or released |
| `joypad_motion` | `axis`, `axis_value` | A stick or trigger moved: sticks from -1 to 1 with y down, triggers from 0 to 1. `0` lets go |
| `action` | `action`, `pressed`, `strength` | An action pressed or released by name, with a `strength` from 0 to 1 (default 1) |
| `text` | `text` | Types text into the [text field](scene-format.md#text-fields) being edited: one key press per character, with the character in `unicode` and no key, as an input method or on-screen keyboard sends it |
| `ime` | `text`, `selection` | What an input method (for Japanese, Chinese or Korean) is composing, shown at the caret: `selection` is `[start, length]` in characters of the part being converted. `""` ends the composition; a `text` event commits the result |
| `joypad_connection` | `connected`, `name`, `gamepad`, `can_rumble`, `can_trigger_rumble`, `has_motion` | A gamepad connected or disconnected. `gamepad` is its kind, for [button labels](input.md#gamepads): `standard` (the default), `xbox_360`, `xbox_one`, `ps3`, `ps4`, `ps5`, `switch_pro`, `joycon_left`, `joycon_right` or `joycon_pair`. Disconnecting lets go of what it held |
| `joypad_sensor` | `gyro`, `accel` | What a gamepad's motion sensors read, as `[x, y, z]`: the gyroscope in radians a second, the accelerometer in m/s^2 with gravity (`[0, 9.81, 0]` lying flat); x right, y up, z toward the player |

A `key` event also takes `unicode`, the one character the key types (`{"type": "key", "key":
"A", "unicode": "a", "pressed": true}`); a key with no `unicode` edits a text field but types
nothing. Every event also takes `device`: which keyboard, mouse or gamepad, from 0. Positions are
`[x, y]` in window pixels from the top left, the space sprites and controls are drawn in. Fields
an event's type doesn't have are errors, and so are misspelled names, with the closest one.

- A press and a release before one `step` is a tap: during that tick the action is both just
  pressed and just released, so gameplay code that checks `is_action_just_pressed` never misses
  it. To hold a key, inject the press, `step` as long as it is held, then inject the release.
- A touch also clicks the left mouse button, unless `project.json` turns
  `pointer.mouse_from_touch` off.
- A motion right after another from the same mouse, finger, stick or gamepad's sensors merges
  into it.
- In a running game, events apply at the next tick of the game loop.

### input.state

Returns what the game sees: actions pressed or changed at the last tick, the keys and mouse
buttons held, the mouse position, fingers down, gamepads (buttons and axes away from rest, name
and kind, motion sensors and rumble), the input the player last used, and events still queued.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `actions` | array of strings | the ones pressed or just released, but text editing actions | Only these actions, pressed or not |

Needs: `read`. After a tap of Space, half a stick up and letting go of D:

```json
{"actions": ["jump", "move_right", "move_up"]}
```

```json
{"actions":{"jump":{"just_pressed":true,"just_released":true,"pressed":false},"move_right":{"just_released":true,"pressed":false},"move_up":{"just_pressed":true,"pressed":true,"strength":0.5}},"joypads":[{"axes":{"left_y":-0.625},"device":0}],"mouse":{"position":[0.0,0.0]},"tick":8}
```

- `tick` is the tick the input last applied at, the one before the world's tick counter. It is
  left out before the first step.
- `strength` is listed when it is between 0 and 1: a stick or trigger, or an action pressed with
  a `strength`. Past the deadzone (0.25 here), a stick at 0.625 reads 0.5.
- `just_pressed` and `just_released` are listed when true.
- `keys` are labels, as `key` names them; `mouse.buttons`, `touches` and `joypads` are listed
  when something is held, and `mouse.mode` (`hidden`, `confined` or `relative`) is listed when the
  cursor mode is not `normal`. `queued` counts events waiting for the next tick.
- A connected gamepad's entry in `joypads` has its `name`, `gamepad` kind, `can_rumble`,
  `can_trigger_rumble` (when supported) and `has_motion`, and its sensors' last `gyro` and `accel`;
  one rumbling has `rumble`: `low`,
  `high`, the triggers' motors if they run, and the `seconds` left. From
  [examples/gamepad-feedback](../../examples/gamepad-feedback/), after R2 fired:
  `"joypads":[{"axes":{"trigger_right":1.0},"can_rumble":true,"device":0,"gamepad":"ps5","has_motion":true,"name":"DualSense Wireless Controller","rumble":{"high":0.5,"left_trigger":0.0,"low":0.75,"right_trigger":1.0,"seconds":0.2}}]`.
- `last_input` is what the player last pressed, `{"kind": "mouse"}`, `"touch"` or `"gamepad"`
  (with its `device` past 0); it is left out while it is the keyboard.
- An action the game doesn't have is an error at its place in `actions`, with the closest name.

### input.actions

Returns input actions with their deadzone and the events bound to each: the built-in `ui_*` actions
and `project.json`'s `input`, as the game uses them.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `names` | array of strings | all but the [text editing actions](project-format.md#input-actions) | Only these actions |
| `prompt` | string | none | Adds each action's `prompt`: `last` for the input the player last used, `keyboard`, or a kind of gamepad (`ps5`, `xbox_one`, `switch_pro`, ...) |

Needs: `read`.

```json
{"names": ["move_right", "jump"]}
```

```json
{"actions":{"jump":{"deadzone":0.2,"events":[{"physical_key":"Space","type":"key"},{"button":"a","type":"joypad_button"}]},"move_right":{"deadzone":0.25,"events":[{"physical_key":"D","type":"key"},{"key":"Right","type":"key"},{"axis":"left_x","axis_value":1.0,"type":"joypad_motion"}]}}}
```

Bindings are written as in `project.json`. A game that rebinds actions while it runs, e.g. from
an options menu, shows its bindings as they are now.

With `prompt`, each action has the label and glyph a button prompt shows for it
([`input::action_prompt`](input.md#gamepads)), or `null` when nothing of that kind is bound:

```json
{"names": ["jump"], "prompt": "switch_pro"}
```

```json
{"actions":{"jump":{"deadzone":0.2,"events":[{"physical_key":"Space","type":"key"},{"button":"a","type":"joypad_button"}],"prompt":{"glyph":"nintendo_b","label":"B"}}}}
```

## Audio

[Players](scene-format.md#audio) mix into the buses of the
project's [bus layout](scene-format.md#bus-layouts), each with its volume and
[effects](scene-format.md#effects), and every bus sends to Master, which plays on the speakers.
Sessions mix sound as they step but play it nowhere, so an agent hears a game by measuring it:
`audio.state` shows the buses' levels and what each player is doing, and `audio.capture`
measures what a bus played, or writes it to a `.wav` file. `audio.analyze` judges a piece of
music: its loudness, tempo, key and how cleanly it loops. Levels are in dB to a tenth, with
`null` for silence. The examples here are from [examples/audio](../../examples/audio/).

### audio.state

Returns the buses, with their volume, the peak level of the last mix step and what is turned
on, and each player with an ID.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | all | Only these players |

Needs: `read`. With the footsteps playing:

```json
{"ids": ["footsteps"]}
```

```json
{"buses":[{"name":"Master","peak_db":-5.4,"volume_db":0},{"effects":[{"enabled":false,"type":"low_pass_filter"}],"name":"Music","peak_db":-12,"volume_db":-6},{"effects":[{"type":"hard_limiter"}],"name":"Sfx","peak_db":-10.9,"volume_db":0}],"mix_rate":44100,"players":[{"bus":"Sfx","id":"footsteps","kind":"SoundPlayer2D","length":0.1,"position":0.0493,"stream":"audio/steps.audio.json","voices":1,"volume":[0.5203,0.3797]}]}
```

- A bus lists `solo`, `mute` and `bypass_effects` when they are on, `send` when it isn't
  Master, and its effects in order, with `"enabled": false` for those turned off.
- `peak_db` is the loudest speaker's peak over the last mix step, after the bus's volume and
  effects, or `null` when the bus was silent.
- In 3.1, 5.1 or 7.1 ([surround](scene-format.md#surround-sound)), `speaker_mode` names the
  speakers (`surround_31`, `surround_51` or `surround_71`; left out in stereo), and each player
  and send adds `speakers`: its gain on the `center` speaker and the `lfe`, and `[left, right]`
  on the `rear` and `side` speakers that mode has. `volume` stays the front pair's.
- `voices` is how many playbacks of the player are mixing (up to its `max_polyphony`);
  `position` (of the newest one) and `length` are in seconds. A randomizer's `length` is that
  of the sound playing, and a player that hasn't played one has none. A playlist's `position`
  is in the stream playing and its `length` the whole list's.
- `clip` names the clip [interactive music](scene-format.md#interactive-music) is playing; its
  `position` is in that clip, and it has no `length`.
- A [generator](scene-format.md#generators-and-polyphonic-streams) lists
  `"generator": {"frames_available", "skips"}`: the frames a game can push before its buffer is
  full, and the mixes that ran out of frames and played silence since it started. A polyphonic
  player lists `"polyphonic": {"playing", "polyphony"}`: the streams it has going and how many it
  can.
- `track_streams` counts the sounds [audio tracks](scene-format.md#cinematics) play on the
  player, beside its own voices; it is left out while there are none.
- `volume` is the `[left, right]` gain mixed in: the player's `volume_db`, then for an
  `SoundPlayer2D` or `SoundPlayer3D` its fade with distance and its pan from the
  listener.
- An `SoundPlayer3D` ([3D sound](scene-format.md#3d-sound)) also lists `pitch_scale`, the pitch it
  plays at after the Doppler effect, and `filter_db`, the gain its high shelf takes off for distance
  and its emission angle. An `Zone3D` with a reverb bus adds `"sends": [{"bus", "volume"}]`, the
  buses it mixes into beside `bus`.
- `paused` is listed when `stream_paused` holds the player, and `error` when its stream did not
  load, such as a missing or corrupt file.
- A `Video` whose file has sound ([sound in videos](scene-format.md#sound-in-videos))
  is listed with kind `Video`: its `stream` is the video, `position` where its sound
  is and `length` the video's. `error` says why its `audio_track` can't play, such as Vorbis or a track
  the video doesn't have.
- A player's `bus` is the one it plays on now: an `Zone2D` with `bus_override` that holds
  an `SoundPlayer2D` sends it to its own bus ([buses by area](scene-format.md#buses-by-area)),
  as an `Zone3D` does an `SoundPlayer3D`.
- A `capture` effect lists `frames_available`, the frames its buffer holds, and
  `discarded_frames` once a full buffer has dropped some. A `record` effect lists
  `"recording": true` while it records and `seconds` once it holds a recording; both show the
  state at the next tick, after any [`audio.record`](#audiorecord) waiting for it.
- With the project's `audio.input_enabled`, `input` shows the [microphone](scene-format.md#microphone)
  input: `active` while a microphone player or the game keeps it on, `source` (the sound
  [`audio.input`](#audioinput) plays into it, the microphone's name, or `""` for silence, as
  headless), `peak_db` over the last tick (`null` when silent), and `error` when the microphone
  wouldn't open, such as when the player refused it. From
  [examples/microphone](../../examples/microphone/):
  `"input":{"active":true,"peak_db":-26,"source":"audio/song.wav"}`.

### audio.capture

Measures what a bus played over the last seconds: its peak and RMS level and the peak of each
slice of that time, oldest first, which shows a sound starting, fading or stopping. With `path`
it also writes the sound to a 16-bit `.wav` file, to listen to.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bus` | string | `"Master"` | The bus |
| `seconds` | number, 0 to 10 | `1` | How far back |
| `slices` | integer, 0 to 100 | `10` | Equal slices to report the peak of |
| `path` | string | | A `.wav` file to write, relative to the project |

Needs: `read`, and `filesystem` with `path`. The footstep click fading over a twentieth of a
second:

```json
{"bus": "Sfx", "seconds": 0.05, "slices": 5}
```

```json
{"peak_db":-7.6,"rms_db":-11.4,"seconds":0.05,"slices":[-7.6,-7.9,-8.8,-9.9,-11.1]}
```

In surround, the peak and RMS are over every speaker, and `speakers` gives each speaker's RMS
level: `front_left`, `front_right`, `center`, `lfe`, then `rear_left` and `rear_right` in 5.1
and `side_left` and `side_right` in 7.1. The `.wav` file then has a channel for each speaker,
named as `WAVE_FORMAT_EXTENSIBLE` names them. From
[examples/surround-sound](../../examples/surround-sound/), a bee on the listener's right:

```json
{"peak_db":-3.7,"rms_db":-13.1,"seconds":0.1,"slices":[],"speakers":{"center":-10.8,"front_left":-17.9,"front_right":-15,"lfe":-8.3,"rear_left":-17.9,"rear_right":-14.3,"side_left":-18,"side_right":-13.9}}
```

Sessions keep the last 10 seconds of each bus; `seconds` in the reply is how much there was,
which is less right after a scene opens. A name that is no bus is an error with the closest one,
and so is a `path` that doesn't end in `.wav`. In a dry-run `batch`, `path` writes nothing.

### audio.analyze

Measures a sound so an agent can judge it without listening: loudness, peaks, clipping,
silence, tempo, key, each octave band's share of the energy and, for a looping file, how cleanly
the loop joins. It measures a sound file, a `.audio.json` sound as it loops, a
[sound graph](scene-format.md#sound-graphs) played on its own, or what a bus played. From
[examples/music-analysis](../../examples/music-analysis/).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A sound (`.wav`, `.ogg`, `.mp3`) or a `.audio.json` file with a `source` or a `graph` |
| `parameters` | object | the graph's defaults | A sound graph's inputs by name, as a player's `parameters` set them; a name the graph hasn't fails at `/parameters/<name>` with "did you mean" |
| `bus` | string | | A bus to measure instead of a file |
| `seconds` | number, 0 to 10 | `10` | With `bus`, how far back; surround is measured folded to stereo. With a sound graph, how long it plays: by default its `length`, or 1 for one that plays until stopped |
| `loop` | boolean | the file's settings | Measure the loop's join; `true` loops a plain sound whole |
| `tempo` | object | `{"min": 50, "max": 240, "likely": 120}` | The tempos in bpm to look between (`min`, `max`), and the one to lean toward (`likely`) when a beat could be counted at half or twice the speed; 10 to 1000, `max` above `min` |

Needs: `read`. A four-bar groove's `.audio.json` file, which loops it every 16 beats:

```json
{"path": "music/groove.audio.json"}
```

```json
{"bands_db":[-7.5,-6.8,-6.4,-5,-12.2,-60.4,-56.1,-47.3,-38.4,-31.5],"beat_offset":0.006,"beats":16,"bpm":100,"clips":0,"key":"D minor","key_confidence":0.86,"loop":{"beats":16,"clicks":false,"level_change_db":0.1,"seconds":9.6,"step_db":null},"loudness_range":0.2,"lufs":-15.2,"max_short_term_lufs":-15,"peak_db":-1.7,"rms_db":-16,"seconds":9.6,"silence":{"end":0,"start":0},"tempo_confidence":0.91,"true_peak_db":-1.7}
```

- `lufs` is integrated loudness as EBU R 128 measures it (ITU-R BS.1770-4, with libebur128),
  `loudness_range` is in LU and `max_short_term_lufs` is the loudest three seconds. Each is
  `null` for a sound too quiet to gate (below -70 LUFS), and `max_short_term_lufs` for one
  shorter than three seconds.
- `true_peak_db` is the peak between samples, as a converter plays them (dBTP); `peak_db` and
  `rms_db` are the sample peak and RMS in dBFS.
- `clips` counts runs of three samples or more at full scale, and samples past it; `first_clip`
  is when the first was, in seconds.
- `silence` is the silence (below -60 dBFS) at the `start` and `end` in seconds, and `gaps` of
  half a second or more between, as `[from, to]` (at most 8).
- `bpm` is the tempo to a tenth, from where notes start, or `null` for a sound with no steady
  beat or under three seconds long. `beat_offset` is the first beat in seconds, `beats` the
  length in beats and `tempo_confidence` how sure the measure is, from 0 to 1. Compare them with
  a `.audio.json` file's `bpm` and `beat_count`.
- `key`, such as `"D minor"`, comes from the notes' pitch classes against Krumhansl and
  Kessler's key profiles, or is `null` when no key stands out; `key_confidence` is the
  correlation, from 0 to 1.
- `bands_db` is each octave band's share of the energy, centred on 31.5, 63, 125, 250 and 500 Hz
  and 1, 2, 4, 8 and 16 kHz, in dB: 0 is all of it, and `null` none.
- `loop` describes the join: its `seconds` and `beats`, `step_db` the jump between the last
  sample before it and the first after it (`null` for none), `level_change_db` the level over
  the beat after it against the beat before it, and `clicks` when the jump is far bigger than
  the sound's own changes from sample to sample. A WAV file loops from `loop_begin` to
  `loop_end` when its `loop_mode` is `forward`; an Ogg or MP3 file with `loop` goes back to
  `loop_offset` after `beat_count` beats, fading over 256 frames as it does when it plays, or
  at its end.
- `problems` lists what needs fixing: clipping, a true peak above the -1 dBTP that EBU R 128
  allows, a loop that clicks, or a silent sound.

The same groove with a loop that ends a tenth of a beat early, mid-note:

```json
{"loop":{"beats":15.9,"clicks":true,"level_change_db":0,"seconds":9.54,"step_db":-25.3},"problems":["the loop clicks where its end joins its start"]}
```

Exactly one of `path` and `bus` is needed. A `.audio.json` file with no `source` (a randomizer,
playlist or interactive music) is an error: play it and measure its bus. `loop` with `bus` is
an error too, since only a file loops.

### audio.play

Plays an `SoundPlayer`, `SoundPlayer2D` or `SoundPlayer3D` at the next tick: with
`max_polyphony` 1 it starts over, with more another voice joins, up to that many. Music,
generators, polyphonic streams and microphones always start over. With `stream`, it plays that
sound or `.audio.json` file on a player whose stream is
[polyphonic](scene-format.md#generators-and-polyphonic-streams) instead, starting the player
first if it isn't playing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The player's entity |
| `from` | number | `0` | Seconds into the stream |
| `stream` | string | | A sound or `.audio.json` file to play on the polyphonic player |
| `volume_db` | number, -80 to 24 | `0` | With `stream`: its volume |
| `pitch_scale` | number, 0.01 to 16 | `1` | With `stream`: how fast it plays |

Needs: `run`. Changes no entities until the next `step`, so there is nothing to undo; a failed
`batch` takes the play back.

```json
{"id": "footsteps"}
```

```json
{"tick":6}
```

`tick` is the tick it plays at, which the next `step` runs; the player's `playing` turns on then.
An ID that names no entity is an error with the closest one, and so is an entity with none of
the player components. Setting `playing` to `true` with [`component.set`](#componentset) plays it
too.

From [examples/generated-audio](../../examples/generated-audio/), a hit an octave up on the
polyphonic `sfx` player:

```json
{"id": "sfx", "stream": "audio/hit.wav", "pitch_scale": 2}
```

A `stream` that doesn't load or is a microphone is an error at `/stream`, and a player whose
stream isn't polyphonic one at `/id`; `volume_db` and `pitch_scale` go only with `stream`. When every slot of
the player's `polyphony` is playing, the new stream is dropped with a warning in the log.

### audio.stop

Stops an `SoundPlayer`, `SoundPlayer2D` or `SoundPlayer3D` at the next tick, fading every
voice out over one mix step so it doesn't click.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The player's entity |

Needs: `run`. Like `audio.play`, it returns `{"tick": ...}` and a failed `batch` takes it back.

### audio.set_bus

Changes a bus while the game runs, e.g. from an options menu:
its volume, mute, solo, effect bypass, or whether one of its effects is on. The
[bus layout file](scene-format.md#bus-layouts) is unchanged, and a reload of it starts the buses
over from the file.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bus` | string | required | The bus |
| `volume_db` | number, -80 to 24 | | Its gain in dB |
| `mute` | boolean | | Silences it |
| `solo` | boolean | | Plays only solo buses and the buses they send to |
| `bypass_effects` | boolean | | Skips its effects |
| `effect` | integer, 0 to 15 | | An effect's index on the bus, with `enabled` |
| `enabled` | boolean | | Turns that effect on or off |

Needs: `run`. Changes no entities, so there is nothing to undo; a failed command, `batch` or dry
run puts the buses back.

```json
{"bus": "Music", "mute": true}
```

```json
{"effects":[{"enabled":false,"type":"low_pass_filter"}],"mute":true,"name":"Music","peak_db":-12,"volume_db":-6}
```

The reply is the bus, as `audio.state` lists it. Volume changes ramp over one mix step. A bus
name or effect index that doesn't exist is an error, and so are `effect` without `enabled` and
`enabled` without `effect`.

### audio.spectrum

Reads a bus's [`spectrum_analyzer`](scene-format.md#effects) effect: how loud each frequency
range was in the newest window it analyzed, so an agent can tell a hum from a hiss, or check a
filter, without listening. The examples here and under `audio.record` are from
[examples/audio-areas-and-analysis](../../examples/audio-areas-and-analysis/).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bus` | string | `"Master"` | The bus |
| `effect` | integer, 0 to 15 | the bus's first `spectrum_analyzer` | The effect's index on the bus |
| `ranges` | array of `[from_hz, to_hz]`, 1 to 64 | ten octave bands from 22 Hz | The ranges to measure |
| `mode` | `"max"` or `"average"` | `"max"` | Each range's strongest frequency, or their mean |

Needs: `read`. A 220 Hz hum shifted up an octave, then with the shift turned off:

```json
{}
```

```json
{"db":[-58.7,-63.1,-68,-34,-11.5,-21.1,-24.2,-28.3,-33.4,-39.4],"ranges":[[22,44],[44,88],[88,177],[177,355],[355,710],[710,1420],[1420,2840],[2840,5680],[5680,11360],[11360,22720]]}
```

```json
{"ranges": [[200, 240], [420, 460]]}
```

```json
{"db":[-10.2,-60.6]}
```

`db` has one level per range, in dB to a tenth: the louder channel's magnitude, where a
full-scale sine measures about -6 dB, or `null` below -100 dB. `ranges` is listed only when the
default bands were used. The analyzer keeps only its newest window of `fft_size` frames, so it
reads 0 until that much sound has played through it. A bus with no `spectrum_analyzer`, or an
`effect` index that is another type, is an error naming what is there.

### audio.record

Starts or stops a bus's [`record`](scene-format.md#effects) effect, and writes what it recorded
to a `.wav` file in the effect's `format`. Unlike `audio.capture`, which keeps the last 10
seconds of every bus, a recording keeps everything from its start to its stop.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `bus` | string | `"Master"` | The bus |
| `effect` | integer, 0 to 15 | the bus's first `record` | The effect's index on the bus |
| `recording` | boolean | unchanged | `true` starts a new recording, `false` stops |
| `path` | string | | A `.wav` file to write the recording to, relative to the project |

Needs: `run`, and `filesystem` with `path`. Recording 30 ticks of a bat in a cave:

```json
{"recording": true}
```

```json
{"recording":true,"seconds":0}
```

```json
{"recording": false, "path": "build/take.wav"}
```

```json
{"path":"build/take.wav","recording":false,"seconds":0.4992}
```

`seconds` is how much the recording holds. Starts and stops wait for the next tick, as
`audio.play` does, so a failed `batch` or a dry run takes them back; starting drops the last
recording. The mixer records whole steps of 512 frames, so `seconds` can run a step ahead of the
ticks. A `path` with nothing recorded, with `"recording": true` or not ending in `.wav` is an
error. In a dry run, `path` writes nothing.

### audio.input

Plays a sound or `.audio.json` file into the [microphone](scene-format.md#microphone) input from
the next tick, in place of the microphone, so an agent can test a game that listens: microphone
players play it 50 ms late and gameplay code reading the input hears it. It plays while input is
on, from where input turns on, and the input is silent once it ends. `""` goes back to the
microphone (silence when headless).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `stream` | string | required | The sound or `.audio.json` file, or `""` for the microphone |

Needs: `run`. From [examples/microphone](../../examples/microphone/), singing into a game that
lights lanterns:

```json
{"stream": "audio/song.wav"}
```

```json
{"tick":5}
```

Like `audio.play`, it waits for the next tick, so a failed `batch` or a dry run takes it back.
It is an error when the project's `audio.input_enabled` is off, and at `/stream` when the stream
doesn't load or is itself a microphone. [`audio.state`](#audiostate)'s `input` shows what feeds
the input.

## Soundtrack

Music planned in the [storyboard](storyboard-format.md#music), written as
[`.score.json` scores](scene-format.md#scores), moved to and from Standard MIDI Files so any
music program can play or edit them, played into stems a game plays, and arranged into
interactive music, then checked without listening. From
[examples/soundtrack-plan](../../examples/soundtrack-plan/),
[examples/music-scores](../../examples/music-scores/),
[examples/soundtrack-render](../../examples/soundtrack-render/),
[examples/soundtrack-arrange](../../examples/soundtrack-arrange/) and
[examples/soundtrack-check](../../examples/soundtrack-check/).

### score.export

Writes a score as a Standard MIDI File (format 1): a first track with the tempo, meter, key and
a marker per section, then a track per score track with its name, instrument, volume and pan,
drums on channel 10.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The `.score.json` file |
| `out` | string | `path` with `.mid` for `.score.json` | The `.mid` or `.midi` file to write |

Needs: `read`, `filesystem`.

```json
{"path": "music/night_market.score.json"}
```

```json
{"notes":119,"path":"music/night_market.mid","seconds":20.87,"tracks":4}
```

A score that doesn't validate is an error at `/path` naming the first problem, with its JSON
Pointer in the file:

```json
{"code":-32002,"data":{"path":"/path"},"message":"/path: music/sketch.score.json /tracks/0/bars/0: \"B5:0.5\": starts at beat 4, after the bar's 4 beats"}
```

So is a score with more than 15 tracks that aren't drums, since MIDI has 15 channels for them.

### score.import

Reads a Standard MIDI File (format 0 or 1) into a score: a track per MIDI track and channel that
plays notes, named by the track's name and playing the channel's first program change (channel
10 is `"drums"`), with the first tempo, time signature and key signature, a section per marker,
and each bar written as the shortest line of notes that plays it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The `.mid` or `.midi` file |
| `out` | string | `path` with `.score.json` for its extension | The `.score.json` file to write |
| `grid` | integer, 1 to 96 | `24` | Divisions of a beat notes snap to: thirty-second notes and sixteenth-note triplets |

Needs: `read`, `filesystem`. The file `score.export` wrote above, read back:

```json
{"path": "music/night_market.mid", "out": "music/night_market_again.score.json"}
```

```json
{"bars":8,"bpm":92,"key":"A minor","path":"music/night_market_again.score.json","sections":["intro","loop"],"tracks":[{"instrument":"flute","name":"melody","notes":15},{"instrument":"string_ensemble_1","name":"strings","notes":24},{"instrument":"acoustic_bass","name":"bass","notes":32},{"instrument":"drums","name":"drums","notes":48}]}
```

`meter` is there when it isn't 4/4, such as `"6/8"`. `problems` lists what the score can't
hold and what moved to fit it: tempo, meter and key changes after the first (the score keeps
the first), pitch bends, the sustain pedal, drum kits other than the standard one, notes moved
to the grid and markers that aren't on a bar line. A file with no notes, a format 2 or SMPTE
timed file, or one cut short is an error at `/path`.

### soundtrack.render

Plays a score through a SoundFont into one stem per track, each with a `.audio.json` file that
gives it the score's `bpm` and `beat_count` (and `bar_beats` when not 4), and writes a
`.audio.json` file that plays the stems together as a [synchronized
stream](scene-format.md#audio-streams), so a player's `stream_<index>_volume_db` fades one layer
at a time. Each track plays its General MIDI program from bank 0, drums from bank 128, at its
`volume_db`, `pan` and velocities, with [TinySoundFont](https://github.com/schellingb/TinySoundFont).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | The `.score.json` file |
| `out` | string | `path` without `.score.json` | The folder for the stems; the music is this name with `.audio.json` |
| `tracks` | array of strings | every track | Only these tracks; the music still lists the other stems already rendered |
| `loop` | boolean | `false` | Stems exactly the score's length that loop (see below) |
| `format` | `"ogg"` or `"wav"` | `"ogg"` | Ogg Vorbis, or 16-bit PCM WAV |
| `quality` | number, 0 to 1 | `0.5` | Ogg Vorbis quality, about 64 kbit/s at 0 to 500 at 1 |
| `soundfont` | string | the built-in sounds | A SoundFont 2 (`.sf2`) file to play the instruments with |

Needs: `read`, `filesystem`. A four-bar loop:

```json
{"path": "music/battle.score.json", "loop": true}
```

```json
{"beat_count":16,"bpm":140,"path":"music/battle.audio.json","peak_db":-5.6,"seconds":6.86,"stems":[{"path":"music/battle/bass.ogg","peak_db":-14.4,"track":"bass"},{"path":"music/battle/strings.ogg","peak_db":-11.5,"track":"strings"},{"path":"music/battle/brass.ogg","peak_db":-8.6,"track":"brass"},{"path":"music/battle/drums.ogg","peak_db":-9.8,"track":"drums"}]}
```

It writes `music/battle/bass.ogg` and `music/battle/bass.audio.json`, and so on for each track
(a track's name with characters other than letters, digits, `-` and `_` as `_`), and
`music/battle.audio.json`:

```json
{"format": 1, "loop": true, "source": "music/battle/bass.ogg", "bpm": 140, "beat_count": 16}
{"format": 1, "synchronized": [{"stream": "music/battle/bass.audio.json"}, {"stream": "music/battle/strings.audio.json"}, ...]}
```

- Without `loop`, each stem rings on after the score's end until its notes have died away, for
  up to four seconds. With it, each stem is exactly `beat_count` beats long, as the engine loops
  it, and what rings past the end is added onto the start, so the loop joins without a click
  (an `.ogg` stem gets `"loop": true`, a `.wav` one `"loop_mode": "forward"`).
- `peak_db` is each stem's loudest sample in dBFS, and the stems' together when every track
  renders; `null` is silence. `problems` lists a stem or a mix above full scale, with what to
  lower, and a track with no notes.
- The built-in sounds are the engine's own: a synthesized voice for each of General MIDI's 128
  instruments, by family (pianos pluck, strings swell, organs hold), and a standard drum kit
  with every drum the scores name, all made in code, so a score plays with no SoundFont file and
  the same everywhere. A SoundFont file sounds better; FluidR3_GM (MIT) and MuseScore_General
  (MIT) are free ones.
- Check the result with [`audio.analyze`](#audioanalyze): a stem's `.audio.json` file measures
  as it loops.

A track whose instrument the SoundFont lacks, a file that isn't a SoundFont 2 file (at
`/soundfont`), a score that doesn't validate (at `/path`) and an unknown name in `tracks` (at
its index, with the closest name) are errors.

### soundtrack.plan

Drafts the storyboard's cue sheet: a [`cue`](storyboard-format.md#music) for each scene no cue
plays in, each story beat no cue plays during and each game state in `states` that no cue names,
returned as `edits` that [`storyboard.edit`](#storyboardedit) takes as they are. Change what
should differ before passing them on; nothing is written.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `states` | array of strings | | Game states the music follows, e.g. `["explore", "combat"]` |

- A scene's cue plays the theme whose `links` name the scene; else the theme of the place it is
  set in, else of a faction, else of a character. Where it is set and who is in it come from the
  scene's `StoryRef` IDs and what those name: a beat's `place` and `characters`, a character's
  `home` and `faction`, a place's `region`. A cue for a beat finds its theme the same way.
- A scene's cue also plays during the beats its `StoryRef` IDs name, or whose `links` name it,
  that no cue plays during yet.
- Cue IDs come from the scene's file name, the beat's ID or the state, with `_2` and so on if
  taken. A state's cue has no theme.
- `unthemed` lists the places, factions and characters cues found no theme for, so an agent knows
  which themes to write.

Every `.scene.json` file in the project is read, except those in `build/`; the open scene as it
is now. A storyboard that doesn't load fails with its first problem. Needs: `read`.

```json
{"states": ["combat"]}
```

```json
{"edits":[{"id":"cue/harbor","set":{"name":"Harbor","scenes":["scenes/harbor.scene.json"],"summary":"Plays in scenes/harbor.scene.json.","theme":"theme/sea"},"version":null},{"id":"cue/lighthouse","set":{"beats":["beat/storm"],"name":"Lighthouse","scenes":["scenes/lighthouse.scene.json"],"summary":"Plays in scenes/lighthouse.scene.json.","theme":"theme/sea"},"version":null},{"id":"cue/wreck","set":{"beats":["beat/wreck"],"name":"The wreck","summary":"Plays during beat/wreck."},"version":null},{"id":"cue/combat","set":{"name":"Combat","states":["combat"],"summary":"Plays in the combat state."},"version":null}],"unthemed":["place/reef"]}
```

### soundtrack.arrange

Writes the storyboard's [cues](storyboard-format.md#music) as one
[interactive stream](scene-format.md#interactive-music) that an `SoundPlayer` plays and
gameplay code steers by setting its `parameters.switch_to_clip` to a clip's name. Each cue plays
its `music`: `.audio.json`, `.ogg`, `.wav` or `.mp3` files, or the music
[`soundtrack.render`](#soundtrackrender) makes of a `.score.json` file.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `out` | string | `"music/soundtrack.audio.json"` | The `.audio.json` file to write; layer files go in the folder of the same name |
| `cues` | array of cue IDs | every cue | Only these cues, in this order |
| `initial` | cue ID | the first | The cue the music starts with |

- A cue becomes a clip named after its ID (`cue/harbor` is `harbor`). With several files and
  no layers, the clip plays them together as a synchronized stream.
- A cue with `layers` and a file per layer, lowest first, becomes a clip per layer
  (`harbor_calm`, `harbor_tense`), each a synchronized stream of its file and those below it.
  Switching between them waits for the next beat and keeps the music's place.
- A cue that `plays` `once` is a sting. With `after`, it plays as the music leaves those cues,
  as a filler clip, before the next. Without, it plays when asked for, on the next beat, then the
  music goes back to the clip it interrupted, where that clip was.
- Every other switch waits for the next bar.
- `clips` says which cue and layer each clip plays and its stream; `layers` lists the layer
  files written. `problems` lists cues with no music (they are left out), files that don't exist
  yet, with the score that renders them, and layers without a file each.

Fails when no cue has music. Needs: `read`, `filesystem`.

```json
{"initial": "cue/harbor"}
```

```json
{"clips":[{"cue":"cue/bell","name":"bell","stream":"music/bell.audio.json"},{"cue":"cue/harbor","layer":"calm","name":"harbor_calm","stream":"music/harbor/strings.audio.json"},{"cue":"cue/harbor","layer":"tense","name":"harbor_tense","stream":"music/soundtrack/harbor_tense.audio.json"},{"cue":"cue/storm","name":"storm","stream":"music/storm.audio.json"},{"cue":"cue/win","name":"win","stream":"music/win.audio.json"}],"layers":["music/soundtrack/harbor_tense.audio.json"],"path":"music/soundtrack.audio.json"}
```

### soundtrack.check

Finds what keeps a game's music from playing as planned, by reading its files and measuring how
they play. The music is every interactive, playlist and synchronized `.audio.json` file, every
sound `.audio.json` file with a `bpm`, the streams cues play, and what those play; `build/` and
`.slash/` are skipped.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `paths` | string array | all the music | Music files and folders to check, with what they play, and the cues that name them |

Errors, which [`test.run`](#testrun) fails on:

- A cue's music that can't play: a file that doesn't exist, a score not rendered yet (with the
  file [`soundtrack.render`](#soundtrackrender) writes), a file that isn't music, or a cue with
  more layers than files. A file a music file names that doesn't exist.
- A sound whose `beat_count` beats at its `bpm` last longer than it does, so interactive music
  and playlists wait for beats that never come.
- A loop that clicks where its end joins its start, as
  [`audio.analyze`](#audioanalyze) finds it.
- An interactive clip whose stream has no `bpm` while switches from it wait for the beat or
  bar: they would happen at once.
- A piece that misses a [`loudness`](storyboard-format.md#music) target that covers it (its
  `links`, or all music with none): integrated loudness further from `lufs` than `tolerance`
  (2 LU if unset), or a true peak above `true_peak`. A piece is a clip of interactive music, a
  playlist's stream or music nothing else plays, measured as it plays for its beats or its
  length.

Warnings:

- A cue with no music yet, or a sting whose `after` names a cue with none.
- A compressed loop whose beats end before its sound does, so the loop leaves out the rest; a
  loop that isn't a whole number of bars; a sound that measures a tempo other than its `bpm`
  (or half or double it), when the measure is sure.
- Switches between clips with beats that come at once or on the next beat and start the next
  clip from its start: off the bar. A clip that goes on by itself (a sting) may come in on any
  beat, and `same_position` keeps the bar.
- `same_position` between clips whose `bpm` differ.
- Clips the music cuts between, directly or through a filler, whose keys are three or more steps
  apart round the circle of fifths (relative keys are none apart). A clip's key is its score's,
  the score it is a stem of, its layers', or else the key it measures in, when the measure is
  sure.

`checked` counts the `.audio.json` files read. Fails only when the storyboard doesn't load.
Needs: `read`.

```json
{}
```

```json
{"checked":13,"errors":[{"file":"music/chime.audio.json","message":"16 beats at 96 bpm last 10 s, longer than the sound's 3.34 s, so the music's beats run past its end; the sound holds 5 beats","path":"/beat_count"},{"file":"music/reef.audio.json","message":"measures -25.9 LUFS; loudness/music asks for -20 ± 3, so raise it 5.9 dB","path":""}],"warnings":[{"file":"music/soundtrack.audio.json","message":"harbor (E minor) and reef (Bb major) are 3 steps apart round the circle of fifths, and the music goes straight from one to the other; a filler clip, or a nearer key, joins them","path":"/clips/1"},{"file":"music/soundtrack.audio.json","message":"reef (Bb major) and storm (E minor) are 3 steps apart round the circle of fifths, and the music goes straight from one to the other; a filler clip, or a nearer key, joins them","path":"/clips/2"}]}
```

## Video

[Video](scene-format.md#video) a `Video` plays, made from frames. From
[examples/captured-cutscene](../../examples/captured-cutscene/).

### video.encode

Codes image files as a lossy AV1 `.ivf` video with libaom (`video::encode_lossy`): key frames
every `kf_interval` frames, which seeking starts from, and frames predicted from the ones before
between them, so a staged scene captured with [`frame.capture`](#framecapture)'s `path` becomes
a cutscene. Registered by slash-cli and slash-mcp (`slash::video_commands`), whose builds have
libaom; games don't.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `frames` | array of strings | required | Image files (`.png`, `.jpg`, `.bmp`) in order, or folders ending in `/` whose images go in name order. All one size |
| `out` | string | required | The `.ivf` file to write |
| `fps` | integer | 30 | Frames a second, 1 to 240 |
| `cq_level` | integer | 32 | The quantizer, 0 (finest) to 63 (smallest) |
| `cpu_used` | integer | 6 | libaom's speed, 0 (slowest, smallest) to 9 (fastest) |
| `kf_interval` | integer | two seconds' worth | A key frame every this many frames; 0 for the first only |

Needs: `read`, `filesystem`.

```json
{"frames": ["shots/"], "out": "cutscene.ivf", "fps": 12, "kf_interval": 4}
```

```json
{"frames":6,"key_frames":[0,4],"path":"cutscene.ivf","seconds":0.5,"size":[96,48]}
```

It returns the frames, their size, the clip's length and its key frames, not the bytes, which
can differ a little between machines (libaom's math goes through libm). An `out` not ending in
`.ivf` is an error at `/out`; a missing file, an image that doesn't decode, a folder with no
images or a frame of another size is an error at its `/frames/<i>`. Nothing is written then.

## Localization

Translations: `project.json`'s [`localization`](project-format.md#localization) lists CSV and
gettext `.po` and `.mo` files, and controls show their text in the game's locale as their
`Widget.auto_translate_mode` says (see [scene-format.md](scene-format.md#translated-text)). Games
start in the player's locale; sessions start in the project's `test` locale, else its fallback, so
they repeat on every machine. The examples here are from
[examples/localization](../../examples/localization/), a title menu in French, Arabic and Polish.

### l10n.state

Returns the game's `locale`, the `system_locale` it started in when the two differ, the
`fallback` locale, the `locales` of the translations loaded (in the order their files are
listed, each once), `pseudolocalization` when it is on and the `problems` in the translation
files (`file`, `line` from 1 when there is one, and `message`), at most 50.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `tr` | array of up to 256 | none | Messages to return as the game shows them: a string, as `l10n::tr` takes one, or `{"message", "context", "plural", "n"}`, as `tr_n` takes one with `plural` (`n` defaults to 1) |

Needs: `read`. In Polish:

```json
{"tr": ["Options", {"message": "%d coin", "plural": "%d coins", "n": 12}, {"message": "Open", "context": "door"}]}
```

```json
{"fallback":"en","locale":"pl","locales":["fr","ar","pl"],"system_locale":"en","tr":["Options","%d monet","Otwórz"]}
```

A message takes the translation of the locale that matches best and has it (`fr` answers
`fr_CA`), then the fallback's, else comes back as written: Polish has no "Options". Both `tr` and
plural (`tr_n`) lookups are pseudolocalized when the project's settings say so.

### l10n.set_locale

Switches the game's language, as its options menu would with `l10n::set_locale`. Controls show
it at once, a root control inheriting its layout direction follows it (Arabic lays out right to
left), and the game gets a `translation_changed` event with `{"locale"}` at the next tick.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `locale` | string, required | | Such as `fr`, `pt_BR` or `zh-Hant`; standardized |

Needs: `run`.

```json
{"locale": "fr-CA"}
```

```json
{"locale":"fr_CA","was":"en"}
```

`was` is the locale before, when it changed. A locale no translation answers still switches, with
a `warning`: texts show in the fallback or as written. A string whose language isn't two or
three letters fails with `-32602` at `/locale`.

### l10n.extract

Collects the messages the game shows: each control's `text` (`Label`, `Button`, `CheckBox`,
`ToggleSwitch`, `MenuButton`), `TextField` and `TextArea` placeholders, `tooltip_text` and the
`items` of option buttons, menu buttons and popups in every scene and prefab, then the string
literals passed to `l10n::tr` (and its context) and `tr_n` (and its plural and context) in the C++
files under `project.json`'s `gameplay.sources`. Controls that `auto_translate_mode` keeps as
written are left out, as they would show; the open scene is read as it is now. Each message (by
context and text) comes once, in the order found: files in path order, and in a scene, entities in
ID order.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `list` | boolean | false | Return each message (`message`, `context`, `plural`) with `where` it is: a scene or prefab, or a source file and line |
| `pot` | string | none | A `.pot` file to write every message to: the files, then each message with `#:` lines saying where |
| `add_to` | array of up to 64 | none | Translation files `project.json` lists to add the messages they lack to, untranslated: a CSV row (its `?context` and `?plural` columns filled), or a `.po` entry with as many `msgstr[n]` as its plural rule has forms |

Needs: `read`, `edit` and `filesystem`. Returns `messages`, the count, and `added`, each file's
count (`skipped` for messages a CSV file has no `?context` or `?plural` column for). Undo puts
the files back. A file `project.json` doesn't list fails at `/add_to/<i>` with the closest one
it does; a `.mo` file is compiled, so add to its `.po` file instead.

```json
{"pot": "translations/menu.pot", "add_to": ["translations/menu.csv", "translations/pl.po"]}
```

```json
{"added":{"translations/menu.csv":{"added":1,"skipped":2},"translations/pl.po":{"added":2}},"messages":7,"pot":"translations/menu.pot"}
```

### l10n.check

Checks the translations against the game, as an agent would before a release, without a play in each
language. Errors are what shows wrong; warnings are what shows in the fallback or as written.

- `file` (error): what in a listed translation file didn't load, by line.
- `placeholders` (error): a translation whose `sprintf` conversions (`%d`, `%.2f`, `%s`) aren't
  the source's in the same order, which they take their values in, or with a `{name}` of
  `String.format`'s the source lacks. The source is the fallback locale's translation where it
  has one (for projects that key messages by ID), else the message; every form of a plural
  message is held to its plural.
- `missing` (warning): a message [`l10n.extract`](#l10nextract) finds that a locale doesn't
  translate, nor its language's translation (`fr` for `fr_CA`).
- `stale` (warning): a message translated that no scene or `tr` call shows, which may be one
  gameplay code builds at run time.
- `overflow` (error): every scene laid out in each locale, a label or button whose text fits as
  written but not translated: wider or taller than its control, trimmed or lines hidden.
- `glyphs` (error): translated text needing glyphs its control's font lacks.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `locales` | array of up to 64 | every one translated | Locales to check; one no file has fails at `/locales/<i>` with the closest |
| `layout` | boolean | true | Lay out every scene in each locale for `overflow` and `glyphs` |
| `pseudolocalization` | boolean | false | Lay them out pseudolocalized too, as the project's `pseudolocalization` settings make it (with `expansion_ratio`, longer), reported with no `locale` |
| `max` | integer, 1 to 500 | 50 | Errors and warnings to return, each; `errors_more` and `warnings_more` count the rest |

Needs: `read`. Each finding has `check`, `file`, `path` (`/entities/<id>` and `id` for a
control, else `""`), `locale` and `message`; `counts` counts each check and `checked` says what
was. [`test.run`](#testrun) runs it on a project that lists translations and fails on its
errors.

```json
{"max": 1}
```

```json
{"checked":{"locales":["fr","ar","pl"],"messages":7,"scenes":1},"counts":{"glyphs":4,"missing":8,"stale":1},"errors":[{"check":"glyphs","file":"main.scene.json","id":"options","locale":"ar","message":"\"الخيارات\" needs 8 glyphs its font lacks in ar; give the control a font with them","path":"/entities/options"}],"errors_more":3,"warnings":[{"check":"missing","file":"translations/menu.csv","locale":"fr","message":"\"Open\" (shop) has no translation","path":""}],"warnings_more":8}
```

### l10n.translate

Drafts the translations a locale lacks with a model from
[`providers.json`](providers.md), so a person or agent reviews them rather than writes them.
The model is told the storyboard's glossary (`term/*`), characters and tone, up to 20
translations the file already has, the locale's plural rule and each message with its context
and plural. Each draft is checked before anything is written: it must have one form, or one per
plural form, none empty, the source's placeholders as [`l10n.check`](#l10ncheck) holds them,
and none of the glossary's words to `avoid`; drafts that fail are `rejected`, with why.

The drafts go into the first listed `.po` or CSV file that has the locale, or `file`. A `.po`
file marks each one `#, fuzzy`, gettext's mark for a translation to review, which the
game leaves out until the mark is taken off; drafts waiting there aren't drafted again. A CSV
file has no such mark, so drafts go in as translations, filling the locale's empty cell or
adding a row, and plural messages are `skipped` (they need a `.po` file). The file is staged
with undo.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `locale` | string | | The locale to draft, such as `fr` or `pt_BR`; one no listed file has fails at `/locale` |
| `file` | string | the first with the locale | A `.po` or CSV file project.json lists; `.mo` files are refused |
| `messages` | array of strings | every one the locale lacks | Only these messages |
| `max` | integer, 1 to 200 | 40 | Messages to draft in this call; `remaining` counts the rest |
| `role` | string | `default` | A role or provider from `providers.json` |
| `max_tokens` | integer | the provider's | The most tokens the model may reply with |

Needs: `read`, `edit`, `filesystem`, `network`. Returns `drafted` and the `drafts`, `review`
(`fuzzy`, or `none` for a CSV file), `rejected`, `unanswered` (messages the model left out),
`remaining`, `skipped`, `awaiting_review` (when nothing was left to draft), `model`, `usage`
and `replayed` when the answer came from the replay file.

```json
{"locale": "pl"}
```

```json
{"drafted":2,"drafts":[{"forms":["Opcje"],"message":"Options"},{"forms":["Dziękujemy za zakupy!"],"message":"Thanks for shopping!"}],"file":"translations/pl.po","locale":"pl","model":"local-model","replayed":true,"review":"fuzzy","usage":{"input_tokens":412,"output_tokens":38}}
```

## Subtitles

[Subtitles](scene-format.md#subtitles) are timed lines for what a sound or video says, from
`.subtitles.json`, `.srt` or `.vtt` files, shown on `SubtitleDisplay` labels. The examples here
are from [examples/subtitles](../../examples/subtitles/).

### subtitles.check

Checks subtitles files against common subtitling guides and lists each cue's problems, in
order. With no `paths`, it checks every `.subtitles.json`, `.srt` and `.vtt` file in the project.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `paths` | array of strings | every subtitles file | Project paths of the files to check |

Needs: `read`.

```json
{}
```

```json
{"cues":5,"files":2,"problems":[{"cue":0,"file":"briefing.vtt","problem":"reads at 55.0 characters a second; 20 at most","start":0.0},{"cue":0,"file":"briefing.vtt","problem":"has a line of 55 characters; 42 at most","start":0.0},{"cue":1,"file":"briefing.vtt","problem":"shows for 0.5 s; 0.8 at least","start":1.0},{"cue":1,"file":"briefing.vtt","problem":"reads at 26.0 characters a second; 20 at most","start":1.0}]}
```

A cue's problems are: it ends before it starts; it starts before the cue of its kind (line or
caption) before it ends; it shows for under 0.8 seconds or over 7; it reads faster than 20
characters a second; it has a line over 42 characters or more than 2 lines. A file that doesn't
read has one problem with no `cue`: why, such as `no such file` or the line with a bad timing.

### subtitles.get

Lists the subtitle lines playing at the last tick, oldest first, captions included, whatever
the displays show: the entity playing each (`id`), its `file` and `cue` index, and the cue.
No params. Needs: `read`.

```json
{"lines":[{"cue":0,"end":1.6,"file":"radio.subtitles.json","id":"radio","speaker":"Pilot","start":0.0,"text":"Tower, we have lost an engine."},{"caption":true,"cue":1,"end":1.8,"file":"radio.subtitles.json","id":"radio","start":0.4,"text":"Alarm beeping"}]}
```

## Save data

The game's save slots in the project's `.slash/saves/`, where game code saves
(`platform::save_game`, see [gameplay-code.md](gameplay-code.md#save-data)) in sessions and
headless runs, so an agent can check what a playtest saved, or seed a save for one to load. A
slot is 1 to 64 lowercase letters, digits, `_` and `-`, and not a name Windows keeps for a device
(`con`, `nul`, `com1` and the like). The examples here are from
[examples/save-data](../../examples/save-data/).

### save.list

Lists the slots that hold saves, newest first (by name where two were saved in the same second),
each with the game version that wrote it, when (UTC) and its size in bytes. No params.

Needs: `read`.

```json
{"slots":[{"bytes":167,"game_version":"1.4.0","saved":"2026-11-26T20:10:44Z","slot":"slot-1"}]}
```

### save.read

Returns what a slot holds: the game's `data`, the `game_version` that wrote it and when it was
`saved`. An empty slot fails with not found; a file that isn't a save, or one written in a later
save format, with invalid params.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `slot` | string | required | The slot |

Needs: `read`.

```json
{"slot": "slot-1"}
```

```json
{"data":{"health":72,"inventory":["key","lantern"],"level":3},"game_version":"1.4.0","saved":"2026-11-26T20:10:44Z","slot":"slot-1"}
```

### save.write

Writes data to a slot as the game's `save_game` does, replacing what it held, with project.json's
`version` as the game version. Returns the slot, `game_version` and `saved`. Sessions that don't
write files (tests) refuse it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `slot` | string | required | The slot |
| `data` | any JSON | required | The game's data |

Needs: `filesystem`.

```json
{"slot": "boss-fight", "data": {"level": 9, "health": 100}}
```

### save.delete

Empties a slot; `deleted` says whether it held a save.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `slot` | string | required | The slot |

Needs: `filesystem`.

## Crash reports

Games catch their own crashes and write a report each (see
[game-projects.md](game-projects.md#crash-reports)): a running game's in the player's folder for
the game, a headless run's or a test's in the project's `.slash/crashes/`. The examples here are
from [examples/crash-reports](../../examples/crash-reports/).

### crash.analyze

Reads the reports (`*.crash.json`) in a folder of the project and groups them by cause: the
reason (`SIGSEGV`, `SIGABRT`, `EXCEPTION_ACCESS_VIOLATION`, ...) and the top three frames of the
stack. Groups come most reports first, then most recent. Each gives its `count`, when it `first`
and `last` happened (UTC), the `game_versions` and `platforms` it happened on, the newest
report's first 8 `frames` (`module`, `offset` from the module's start, the demangled `function`
where the report named one, and `source` once symbolized), the last 5 `log` lines, up to 5
report `files`, and the likely `cause`: the first frame in the game's code, with the file and
line. With `symbols`, that is the first frame the binary's debug information places in one of
the game's sources (`"from": "debug info"`, the crashing line); otherwise the first frame whose
function the game's sources (project.json's `gameplay.sources`) define (`"from": "definition"`,
the line the function starts on). `group_count` counts every group, `unreadable` names files that
aren't reports or are in a later format.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `folder` | string | `.slash/crashes/` | The folder in the project, such as one a player's reports were copied to |
| `symbols` | string | none | A build of the game with debug information, as a project path, such as its game library or executable. Frames in a module of that file name are named, with file and line, by `llvm-symbolizer`, `llvm-addr2line` or `addr2line` (or the program `SLASH_SYMBOLIZER` names), at the report's offset plus the address the binary is linked at (ELF, 64-bit Mach-O, PE) |
| `limit` | integer | 10 | The most groups listed |

Needs: `read`, and `build` with `symbols`.

`{"folder": "crashes", "limit": 1}` in examples/crash-reports/player-game:

```json
{"folder":"crashes/","group_count":2,"groups":[{"cause":{"file":"src/enemy.cpp","frame":0,"from":"definition","function":"cave::Bat::update","line":7},"count":2,"files":["crash-1795600000-4121.crash.json","crash-1795700000-5310.crash.json"],"first":"2026-11-24T08:26:40Z","frames":[{"function":"cave::Bat::update(float)","module":"libgame.dylib","offset":18432},{"function":"cave::update_bats(slash::world::World&)","module":"libgame.dylib","offset":20480},{"module":"Cave Run","offset":1052672}],"game_versions":["1.3.0"],"last":"2026-11-25T12:13:20Z","log":["{\"level\":\"info\",\"msg\":\"scene loaded\",\"scene\":\"cave-2.scene.json\"}","{\"level\":\"info\",\"msg\":\"bat spawned\",\"id\":\"bat-3\"}","{\"level\":\"info\",\"msg\":\"player hit\",\"damage\":1}"],"platforms":["macos"],"reason":"SIGSEGV"}],"reports":3}
```

## Services

Ads, analytics, in-app purchases, achievements and leaderboards, as Unity's services and Social
API: `project.json`'s [`services`](project-format.md#services) names the ad placements,
products, achievements and leaderboards, gameplay code shows, logs, buys, unlocks and submits
by those names, and what happens arrives as events at a later tick (see
[services.md](services.md)). Sessions run the services on the test backend, so ads load,
purchases go through and the player signs in with no store or platform account. The examples
here are from [examples/services](../../examples/services/), a shop that sells coins for
watched ads and purchases, and
[examples/achievements-and-leaderboards](../../examples/achievements-and-leaderboards/), a
race with lap achievements and a best-lap leaderboard.

### services.state

Returns the backends, the player's consent, each ad placement's format and status (`unloaded`,
`loading`, `loaded`, `showing` or `failed` with its `error`), the products with their prices
once fetched, what the player owns, purchases unfinished (completed but not yet granted and
finished) and pending, the latest analytics events and, in a game with achievements or
leaderboards, sign-in, each achievement's progress and each leaderboard's best score.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `events` | integer, 0 to 256 | `10` | How many of the latest analytics events |

Needs: `read`. After the shop's system logged an event for a watched ad:

```json
{"events": 1}
```

```json
{"ads":{"bonus":{"format":"rewarded","status":"loading"},"footer":{"format":"banner","position":"bottom_center","status":"showing"}},"analytics":{"enabled":true,"events":[{"name":"coins_earned","params":{"coins":25,"source":"ad"},"sent":false,"tick":4}],"logged":1},"backends":{"ads":"test","analytics":["test"],"games":"test","purchases":"test"},"consent":{"analytics":"unknown","personalized_ads":"unknown","tracking":"not_determined"},"owned":[],"pending":[],"products":{"coins_100":{"available":true,"price":"$0.99","type":"consumable"},"remove_ads":{"available":true,"price":"$0.99","type":"non_consumable"}},"products_status":"fetched","tick":4,"unfinished":[]}
```

`tick` is the tick the `services` system last ran. The rewarded ad is `loading` again because it
auto-loads after it closes. The event was not `sent` because the player hasn't granted
analytics consent; `logged` counts every event so far. `consent.tracking` is the answer to
Apple's tracking prompt: `not_determined`, `restricted`, `denied`, `authorized`, or
`unavailable` off Apple platforms. A game with `funnels` gets
`analytics.funnels`, each funnel's `step` (reached) and `steps`. `products_status` is `none` (no
products), `fetching`, `fetched` or `failed` with `products_error`, e.g. `no store` in a game
with no store backend. `unfinished` and `pending` list `{"product", "transaction", "state"}`.

In the race, after the player finished a lap and the ten-lap achievement unlocked:

```json
{"games":{"achievements":{"first_finish":{"unlocked":true},"ten_laps":{"of":10,"steps":10,"unlocked":true}},"leaderboards":{"best_lap":{"best":62500}},"player":{"id":"test-player","name":"Player"},"sign_in":"signed_in"}}
```

(the rest left out). `sign_in` is `signed_out`, `signing_in`, `signed_in` or `failed` with
`sign_in_error`. Incremental achievements give `steps` of `of`. A leaderboard's `best` is the
player's best score, kept while signed out, and `unsent` is set until the platform has it.
`ui_showing` is set while the achievements or leaderboards screen is open.

### services.test

Sets how the test backend behaves, and loads, shows, hides, buys, finishes, restores, signs in,
unlocks, submits and loads scores as the game's code would. What happens arrives as events at the next tick or later, as from a real
backend.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `fill` | boolean | `true` | Ads load; `false` fails them with `no fill` |
| `load_ticks` | integer, 1 to 3600 | `1` | Ticks an ad takes to load |
| `show_ticks` | integer, 1 to 3600 | `1` | Ticks an interstitial or rewarded ad shows before it closes |
| `watch_to_end` | boolean | `true` | The player watches rewarded ads to the end and earns the reward; `false` skips them |
| `purchase_ticks` | integer, 1 to 3600 | `1` | Ticks a purchase or restore takes |
| `outcome` | `purchased`, `pending`, `cancelled` or `failed` | `purchased` | How purchases end. `pending` waits for `complete_pending`, as Ask to Buy does |
| `error` | string | `the payment was declined` | A failed purchase's error |
| `prices` | object of numbers | 0.99 each | Prices in US dollars by product ID; products are fetched again |
| `consent` | `{"analytics", "personalized_ads"}`, each `unknown`, `granted` or `denied` | | Sets the player's consent, as the game's `set_consent` would |
| `complete_pending` | `purchased`, `cancelled` or `failed` | | Ends each pending purchase so |
| `load`, `show`, `hide` | string | | An ad placement to load, show or hide (banners only) |
| `buy` | string | | A product to buy |
| `finish` | string | | A purchase's transaction to finish once granted |
| `restore` | boolean | | Restores purchases |
| `accept_sign_in` | boolean | `true` | The player signs in; `false` fails sign-in with `the player didn't sign in` |
| `player` | string | `Player` | The test player's name; their ID is `test-player` |
| `games_ticks` | integer, 1 to 3600 | `1` | Ticks signing in, submitting a score and loading scores take |
| `scores` | object of arrays of `{"name", "score"}` | | Other players' best scores by leaderboard, up to 100 each, ranked with the player's |
| `sign_in` | boolean | | Signs the player in, as the game's `sign_in` does when the player asks |
| `unlock` | string | | An achievement to unlock |
| `increment` | `{"achievement", "steps"}` | | Adds `steps` (default 1) to an incremental achievement |
| `submit` | `{"leaderboard", "score"}` | | Submits an integer score |
| `load_scores` | `{"leaderboard", "time", "collection", "count"}` | | Loads a leaderboard's best scores: `time` `all_time`, `week` or `today`; `collection` `global` or `friends`; `count` 1 to 25 (default 10) |
| `show_achievements` | boolean | | Shows the achievements screen |
| `show_leaderboards` | string | | Shows a leaderboard's screen, or every leaderboard's for `""` |
| `tracking` | `authorized`, `denied` or `restricted` | | Asks Apple's App Tracking Transparency prompt, as the game's `request_tracking` does, and answers it so. Anything but `authorized` turns a granted `personalized_ads` to `denied` |

Settings apply first, then `consent`, `complete_pending`, `load`, `show`, `hide`, `buy`,
`finish`, `restore`, `sign_in`, `unlock`, `increment`, `submit`, `load_scores`,
`show_achievements` and `show_leaderboards`, in that order. Needs: `run`. Changes no entities, so there is nothing to
undo; a call that fails partway changes nothing.

```json
{"outcome": "pending", "buy": "remove_ads"}
```

```json
{"test":{"accept_sign_in":true,"error":"the payment was declined","fill":true,"games_ticks":1,"load_ticks":1,"outcome":"pending","player":"Player","prices":{},"purchase_ticks":1,"scores":{},"show_ticks":1,"watch_to_end":true},"tick":7}
```

`tick` is the next tick, when the first events can arrive; `test` lists every setting, and only
when the call changed one. The purchase is then pending until
`{"complete_pending": "purchased"}`. A call the game couldn't make fails with the same reason
the game would get, with its JSON Pointer:

```json
{"buy": "remove_ads"}
```

```
/buy: the player owns "remove_ads" already
```

In the race, two rivals' lap times put the player's in context, and eight laps' worth of
steps bring the ten-lap achievement near:

```json
{"scores": {"best_lap": [{"name": "Ana", "score": 61000}, {"name": "Bo", "score": 66500}]}, "increment": {"achievement": "ten_laps", "steps": 8}}
```

A misspelled name gets the closest one:

```json
{"unlock": "first_finsh"}
```

```
/unlock: no achievement "first_finsh"; did you mean "first_finish"?
```

Outside a session, as in an exported game, there is no test backend, and `services.test` fails.

### online.state

The online service: its backend (`test` in sessions, `none` with none), the player's login
(`status` `logged_out`, `logging_in`, `logged_in` or `failed`, with their `id` and `name` once
logged in), the lobbies the player is in, and those the last search found, each with its `id`,
`owner`, `bucket`, `max_members`, `access`, `voice`, `attributes` and `members` (each one's
`id`, `name`, `attributes`, and in a voice lobby whether they are `talking` and `muted`). In a
session it also lists the test service's settings under `test`. No params; needs: `read`.

```json
{"backend":"test","found":[],"lobbies":[{"access":"public","attributes":{"track":"canyon"},"bucket":"race:eu","id":"hosted-1","max_members":4,
 "members":[{"id":"test-hosted-1-1","muted":false,"name":"Kim","talking":true},{"id":"test-hosted-1-2","muted":true,"name":"Lee","talking":false},
 {"attributes":{"car":"red"},"id":"test-player","muted":false,"name":"Sam","talking":false}],"owner":"test-hosted-1-1","voice":true}],
 "player":{"id":"test-player","name":"Sam","status":"logged_in"},"test":{...}}
```

### online.test

Sets how the test online service behaves, and creates, finds, joins, sets, kicks, mutes and
leaves as the game's code would ([lobbies and voice chat](services.md#lobbies-and-voice-chat)).
Changed settings start a new test service, which logs the player in again at once; what happens
arrives as events at later ticks.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `accept_login` | boolean | `true` | The player logs in; `false` fails the login |
| `player` | string | `Player` | The player's name; their ID is `test-player` |
| `ticks` | integer, 1 to 3600 | `1` | Ticks each request takes |
| `lobbies` | array of `{"bucket", "max_members", "voice", "attributes", "members"}` | | Lobbies other players host, by their members' names (the first owns it), as `hosted-1`, `hosted-2` and so on |
| `joiners` | array of strings | | Players who join each lobby the player creates, one every `join_ticks` |
| `join_ticks` | integer, 1 to 3600 | `60` | Ticks between joiners |
| `talkers` | array of strings | | Players who start talking a tick after they share a voice lobby with the player |
| `create` | `{"bucket", "max_members", "access", "voice", "attributes"}` | | Creates a lobby the player owns: `max_members` 1 to 64 (default 4), `access` `public` or `invite_only` |
| `find` | `{"bucket", "attributes", "max_results"}` | | Finds public lobbies with room whose attributes match |
| `join` | string | | A lobby to join, by ID |
| `set` | `{"lobby", "member", "attributes"}` | | Sets the lobby's attributes (its owner only), or with `member` the player's own; `null` removes one |
| `kick` | `{"lobby", "player"}` | | Removes a member (the owner only) |
| `mute` | `{"lobby", "player", "muted"}` | | Mutes another member for the player, or without `player` the player's microphone; `muted` defaults to `true` |
| `leave` | string | | A lobby to leave, by ID |

Settings apply first, then `create`, `find`, `join`, `set`, `kick`, `mute` and `leave`, in that
order. Needs: `run`. It returns the next `tick`, and `test` with every setting when the call
changed one. A request the game couldn't make fails with the reason the game would get, with
its JSON Pointer:

```json
{"set": {"lobby": "hosted-1", "attributes": {"track": "coast"}}}
```

```
/set/attributes/track: only the lobby's owner can change its attributes
```

[examples/online-lobby](../../examples/online-lobby/) finds and joins a lobby other players
host. Outside a session there is no test online service, and `online.test` fails.

## Network

A session's world has a multiplayer
([networking](networking.md)): offline at first, a server alone, until `net.host` or `net.join`
puts it on the network. Each `step` polls it, so a session takes in what arrived, runs remote
calls, spawns and synchronizes only as it steps; sessions in other processes, or a running game
served with `--serve`, play on at their own pace. Network traffic can't be undone: undo, a failed
command or a dry run puts the entities back, and the other peers keep what they were sent. The
multiplayer keeps tracking the entities put back, so they aren't despawned and spawned again.

### net.host

Puts the world's multiplayer on the network as its server, peer 1. A multiplayer already on the
network is closed first.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `transport` | `"enet"`, `"websocket"` or `"local"` | `"enet"` | ENet's reliable UDP, or WebSocket over TCP for web players (neither hosts on the web), or a [local network](networking.md#local-networks) linking sessions in this program by port |
| `port` | integer, 0 to 65535 | `0` | The port to listen on; 0 picks a free one |
| `max_clients` | integer, 1 to 4095 | `32` | ENet only: clients beyond it get no answer |
| `bind_address` | string | `"*"` | An IPv4 address to listen on, such as `"127.0.0.1"` for this machine only, or `"*"` for any |
| `certificate`, `key` | string | none | WebSocket only: PEM files in the project, the server's certificate chain and private key, which make it serve `wss://` |
| `latency` | integer, 0 to 600 | `0` | Local only: the ticks each packet takes, each way |
| `loss` | number, 0 to 1 | `0` | Local only: the share of unreliable packets lost |

Needs: `run`, `network`. A local port 0 picks the lowest free one; a port whose server is up
fails.

```json
{"transport": "websocket", "port": 9080}
```

```json
{"id":1,"port":9080,"status":"connected","transport":"websocket"}
```

### net.join

Connects the world's multiplayer to a server. It is `connecting` until steps have polled the
server's answer; `net.state` then says `connected`. A multiplayer already on the network is
closed first.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `port` | integer, 1 to 65535 | required | The server's port |
| `transport` | `"enet"` or `"websocket"` | `"enet"` | As the server's |
| `address` | string | `"127.0.0.1"` | The server's IPv4 address or host name |
| `path` | string | `"/"` | WebSocket only: the URL's path |
| `tls` | string | none | WebSocket only: connect over `wss://`, trusting the `"system"` certificates, a PEM file's in the project, or `"any"` (tests only). A client checks that the certificate names `address` |
| `id` | integer, 2 or more | the next free, from 2 | Local only: the client's ID |

Needs: `run`, `network`.

```json
{"port": 9080, "transport": "websocket"}
```

```json
{"id":0,"status":"connecting","transport":"websocket"}
```

An ENet client picks its ID at once (a random number above 1); a WebSocket client is `0` until
the server's first message gives it one. A local client has its ID at once, and fails at `/port`
when no session in this program hosts that port.

### net.state

Returns the world's multiplayer: its transport (`offline`, `enet` or `websocket`), status
(`connecting`, `connected` or `disconnected`), its ID, whether it is the server, the server's
`port`, the connected peers' IDs and, where there are any, ENet's mean round trip to each peer it
talks to directly in milliseconds (a client's is the server's alone), peers still authenticating, the entities spawners spawned (by ID, with each one's
spawner), the synchronizers replicating and, under `predicted`, each entity with a
[`NetPredict`](networking.md#prediction-and-lag-compensation): its `controller`, the inputs
`pending` (run, not yet answered) and the last one the server `acked`, the `corrections` taken
from the server, the last `error` found (-1 for states that can't be compared) and the
`server_tick` it shows.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `authority` | array of entity IDs | | Also return each one's multiplayer authority, the peer it answers to |

Needs: `read`. On a player after the server spawned a bullet:

```json
{"authority": ["bullet"]}
```

```json
{"authority":{"bullet":1},"id":1593348125,"peers":[1,2087416063],"round_trip_ms":{"1":1},"server":false,"spawned":{"bullet":"spawner"},"status":"connected","synchronizers":["bullet"],"transport":"enet"}
```

### net.rpc

Calls a remote procedure the game's code registered with `add_rpc` on an entity: on every peer,
one peer or every peer but one, and here too if the procedure calls locally. The other peers run
it when their steps take it in. A dry run checks the entity and the procedure and sends nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `entity` | string | required | The entity's ID |
| `method` | string | required | The procedure's name |
| `args` | any JSON value | `null` | Its arguments |
| `peer` | integer | `0` | 0 for every peer, an ID for one, minus an ID for all but it |

Needs: `run`, `network`. Takes `dry_run`.

```json
{"entity": "table", "method": "say", "args": "hello"}
```

```json
{}
```

The procedure's own checks apply: a call from a peer that isn't the entity's authority, to a
procedure only its authority may call, fails with the reason.

```json
{"code":-32001,"data":{"path":"/method"},"message":"/method: no remote procedure \"shout\" is registered; the game's code adds them with add_rpc"}
```

### net.input

Gives an entity with a [`NetPredict`](networking.md#prediction-and-lag-compensation) an input for
this tick, as the game's code does with `Multiplayer::input`: on its controller it runs the
prediction function at once and sends the input to the server; on the server it runs it. It
returns the input's number and how many inputs wait for the server's answer.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `entity` | string | required | The entity's ID |
| `input` | any JSON value | `null` | What the prediction function reads, such as `{"x": 1}` |

Needs: `run`, `network`. Takes `dry_run`.

```json
{"entity": "player", "input": {"x": 2}}
```

```json
{"input":1,"pending":1}
```

An unknown entity fails at `/entity` with a "did you mean"; so do an entity with no `NetPredict`,
one whose function the game's code didn't register, and a peer that isn't its controller.

### net.rewind

On the server, runs a read command with every
[`NetRewind`](networking.md#prediction-and-lag-compensation) put back where a peer saw it, as lag
compensation checks that peer's shot, then puts them back. It returns the server tick used
(clamped to what is kept) and the command's `result`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `command` | string | required | A read command, such as `"physics.raycast"` |
| `params` | object | `{}` | Its params |
| `peer` | integer | | Rewind to the server tick this peer shows |
| `tick` | number | now | Or rewind to this server tick |

Needs: `read`. A raycast where player 2 saw the target:

```json
{"peer": 2, "command": "physics.raycast", "params": {"from": [30, 0], "to": [30, 200]}}
```

```json
{"result":{"hit":{"fraction":0.475,"id":"target","normal":[0,-1],"point":[30,95]}},"tick":52.4}
```

A command that changes the world fails at `/command`, and a client fails, since only the server
keeps what to rewind.

### net.close

Closes the connection and goes back offline; with `peer`, a server drops that peer instead, as
`disconnect_peer`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `peer` | integer, 2 or more | | A connected peer for the server to drop |

Needs: `run`, `network`.

### net.http

Returns game code's [HTTP requests](networking.md#http-requests): those in flight (`pending`)
and the last 32 finished, oldest first, with their method, URL, status, error, the ticks they
started and finished at and the reply's size; and the fakes answering them. No params.

Needs: `read`. From [examples/http-requests](../../examples/http-requests/):

```json
{"fakes":[{"bytes":89,"method":"GET","status":200,"url_prefix":"https://scores.example.com/v1/scores"},{"bytes":10,"method":"POST","status":201,"url_prefix":"https://scores.example.com/v1/scores"}],"requests":[{"bytes":89,"finished_tick":1,"id":1,"method":"GET","started_tick":0,"status":200,"url":"https://scores.example.com/v1/scores?top=3"},{"bytes":10,"finished_tick":2,"id":2,"method":"POST","started_tick":1,"status":201,"url":"https://scores.example.com/v1/scores"}]}
```

### net.http_fake

Answers game code's HTTP requests whose URL starts with `url_prefix` with a canned reply, so
playtests need no server. The latest fake that matches answers; requests none answers go over
the network only in a session with the `network` capability, and otherwise fail with `no fake
for <method> <url>`. Returns how many fakes there are.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `url_prefix` | string | | The URLs it answers |
| `method` | `GET`, `POST`, `PUT`, `PATCH`, `DELETE` or `HEAD` | any | Only this method |
| `status` | integer, 100 to 599 | `200` | The reply's status |
| `headers` | object of strings | none | The reply's headers |
| `body` | any JSON value | `""` | A string as it is; other JSON written as JSON, with `Content-Type: application/json` |
| `clear` | boolean | `false` | Drop every fake first; alone, just drops them |

Needs: `run`.

```json
{"url_prefix": "https://scores.example.com/v1/scores", "method": "POST", "status": 201, "body": {"rank": 3}}
```

```json
{"fakes":2}
```

```json
{"peer": 2087416063}
```

```json
{"dropped":2087416063}
```

Without `peer`: `{"transport":"offline"}`.

[`examples/network-sessions`](../../examples/network-sessions/) plays a game on three sessions
with these commands.

## XR

A session's world has an XR server ([XR](scene-format.md#xr)), with a
test headset in place of a real one: a head and two hand controllers that `xr.set` moves and
presses as a player would. It starts when project.json's
[`xr.openxr.enabled`](project-format.md#xr) is set, or when `xr.set` starts it; `xr.set`'s
`interface` switches to the machine's OpenXR runtime instead, as games use. What `xr.set`
changes reaches the server's trackers, the XR nodes and their events at the next tick, as a
headset's runtime delivers them; a failed command or a dry run puts the headset back.

### xr.state

Returns the interfaces (each one's capabilities, play area, blend mode, `view_count` and
`render_target_size` when it is initialized; OpenXR's adds `openxr`: the runtime and its
version, the API version, the system, the session's state, whether it is `running` and
`headless`, the reference space, the frames it has waited for and, when it draws into the headset, the `graphics` driver it draws with), the world scale, origin and reference frame when they aren't the defaults, the
trackers with their poses (position, and rotation when it turns; `tracking` only when lost) and
inputs, the XR nodes with their tracker and whether they are tracked, the test headset's last
haptic pulses and the XR configuration and node problems.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `trackers` | array of strings | all | Only these trackers, and the nodes following them |

Needs: `read`.

```json
{"trackers": ["right_hand"]}
```

```json
{"interfaces":[{"capabilities":["stereo","vr","ar"],"environment_blend_mode":"opaque",
  "initialized":true,"name":"Test","play_area":[[-1,0,-1],[1,0,-1],[1,0,1],[-1,0,1]],
  "play_area_mode":"roomscale","primary":true,"tracking_status":"normal"}],
 "nodes":{"right":{"pose":"grip","tracker":"right_hand","tracking":true}},
 "trackers":{"right_hand":{"hand":"right","inputs":{"trigger":1,"trigger_click":true},
  "poses":{"aim":{"position":[0.3,1.9,-0.4],"rotation":[1.2,0,0]},...},"type":"controller"}}}
```

### xr.set

Moves the test headset's trackers, presses their inputs and sets its play area. Each tracker's
`position` and `rotation` (in Transform3D's Euler angles) move every one of its poses; `poses`
moves them one by one. A tracker the headset doesn't have needs a `type` to be added, as an
anchor the headset found. Returns the tick the server has the changes at.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `interface` | `"test"` or `"openxr"` | | Switches to the test headset or to the machine's OpenXR runtime, which then moves the trackers as a headset does. Only on its own; a runtime that can't start says why at `/interface` |
| `initialize` | boolean | | Starts or stops the test headset, which adds or takes away its trackers |
| `trackers` | object | | Changes by tracker name: `type`, `hand`, `profile`, `position`, `rotation`, `tracking`, `poses` (by name, each with `position`, `rotation`, `linear_velocity`, `angular_velocity`, `tracking` and `confidence`), `inputs` (by action name: a boolean button, a number trigger or an `[x, y]` thumbstick), `blend_shapes` (a face tracker's weights by face shape name, Unified Expressions' or ARKit's; see [Face tracking](scene-format.md#face-tracking)) and `remove` |
| `play_area_mode` | `"sitting"`, `"roomscale"` or `"stage"` | | The play area the headset tracks in |
| `play_area_size` | `[x, z]` | `[2, 2]` | Meters |
| `environment_blend_mode` | `"opaque"`, `"additive"` or `"alpha"` | | How the picture blends with the world: `opaque` for VR, the others for AR |
| `ipd` | number, 0 to 0.2 | `0.064` | Meters between the eyes |
| `render_target_size` | `[width, height]`, 1 to 4096 | `[1024, 1024]` | Each view's image, in pixels |
| `center_on_hmd` | `"reset_full_rotation"`, `"reset_but_keep_tilt"` or `"dont_reset_rotation"` | | Makes where the head is now the play space's center; nothing on a stage |
| `keep_height` | boolean | `true` | With `center_on_hmd`: leaves the head's height alone |

Needs: `run`.

```json
{"trackers": {"right_hand": {"position": [0.3, 1.9, -0.4], "inputs": {"trigger": 1.0}}}}
```

```json
{"tick":1}
```

```
/trackers/right_hnd: the test headset has no tracker "right_hnd"; give its type to add one, or did you mean "right_hand"?
```

[`examples/xr-tracking`](../../examples/xr-tracking/) raises a sword, loses a hand and centers
the play space, and [`examples/xr-stereo-views`](../../examples/xr-stereo-views/) draws what
each eye sees, and [`examples/openxr-runtime`](../../examples/openxr-runtime/) runs a session
on an OpenXR runtime.

## Storyboard

The game's facts as typed entries in `storyboard/*.json`; see the
[storyboard format](storyboard-format.md). Examples run against a copy of `tests/data/game`.

An agent calls `storyboard.brief` before a task, so it works from the game's recorded facts
instead of guessing them, records what it decides with `storyboard.edit`, and calls
`storyboard.check` after the task.

### storyboard.query

Finds storyboard entries. Filters combine; with none, every entry is returned. Each result has the
entry's ID, its version (which `storyboard.edit` needs) and its name and summary, or every field
with `"full": true`. `seq` is the journal's line count.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of IDs | all | Only these entries. An unknown ID fails with `-32001` and a "did you mean" hint |
| `kind` | string | all | Only entries of this kind, e.g. `"character"` |
| `text` | string | | Only entries with this text in a field, ignoring case |
| `linked` | string | | Only entries whose `links` name this project path or a folder it is in, or whose references name this ID |
| `full` | boolean | `false` | Return every field, not only `name` and `summary` |

Needs: `read`.

```json
{"linked": "scenes/main.scene.json"}
```

```json
{"entries":[{"fields":{"name":"Pilot","summary":"The player: a courier pilot on her first run."},"id":"character/pilot","version":"f6ce5b73"},{"fields":{"name":"Landing pad","summary":"Where every run starts."},"id":"place/landing_pad","version":"4bdb955e"}],"seq":0}
```

### storyboard.brief

The facts a task needs, in one call: name the scenes, entities, files or entries it touches.
Returns, each with every field:

- the entries named, and the entries named by the `StoryRef` components in those scenes or on
  those entities;
- entries whose `links` name those files, those scenes, the prefabs their entities extend, or a
  folder one of them is in;
- rules, tones, palettes, budgets and loudness targets that apply everywhere (those with no
  `links` or `refs`);
- the theme of each cue among those, since its key, tempo, instruments and mood are what the
  cue's music is made from;
- open tasks and live decisions that link to those files or name those entries.

`related` lists the other entries those name, with name and summary only. With `since`, `changed`
maps each entry changed after that journal `seq` to its new version, or `null` if it was removed,
so an agent that briefed earlier rereads only what moved.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `scenes` | array of paths | | Scene files, e.g. `["scenes/main.scene.json"]`. The open scene is read as it is now |
| `entities` | array of IDs | | Entities in the open scene |
| `files` | array of paths | | Other project files: assets, prefabs, source |
| `ids` | array of IDs | | Storyboard entries |
| `since` | integer | | Also list entries changed after this journal `seq` |

An unknown entity or entry, or a scene that does not exist, fails with `-32001` and a "did you
mean" hint. Needs: `read`.

```json
{"scenes": ["scenes/main.scene.json"]}
```

```json
{"entries":[{"fields":{"links":["scenes/main.scene.json"],"name":"Pilot","summary":"The player: a courier pilot on her first run."},"id":"character/pilot","version":"f6ce5b73"},{"fields":{"links":["prefabs/marker.prefab.json","scenes/main.scene.json"],"name":"Landing pad","summary":"Where every run starts."},"id":"place/landing_pad","version":"4bdb955e"},{"fields":{"name":"One hit","summary":"Any hazard ends the run; there is no health bar."},"id":"rule/one_hit","version":"7b97241a"}],"related":[],"seq":0}
```

After another agent's edit:

```json
{"files": ["prefabs/marker.prefab.json"], "since": 0}
```

```json
{"changed":{"character/pilot":"80d23357","term/courier":"d1f7edb3"},"entries":[{"fields":{"links":["prefabs/marker.prefab.json","scenes/main.scene.json"],"name":"Landing pad","summary":"Where every run starts."},"id":"place/landing_pad","version":"4bdb955e"},{"fields":{"name":"One hit","summary":"Any hazard ends the run; there is no health bar."},"id":"rule/one_hit","version":"7b97241a"}],"related":[],"seq":1}
```

### storyboard.check

Checks the storyboard against itself and the project. Errors: a storyboard file that is invalid,
a reference to an entry that does not exist or is of the wrong kind, a word a glossary `term`
says to `avoid` (as a whole word, ignoring case), and a `StoryRef` ID in a scene or prefab that
names no entry, a texture (`.png` or `.bmp`) that breaks the style: larger on a side than a
`budget`'s `texture_size`, or with pixels in colors a `palette` doesn't have, and a model with
more triangles than a `budget`'s `triangles` or an image inside it larger than its
`texture_size` (see the [storyboard format](storyboard-format.md#checks)). Every
`.scene.json`, `.prefab.json`, texture and model file in the project is read, except those in `build/` and in folders whose names start
with `.`; the open scene is checked as it is now. Warnings: a link to a file that does not exist,
since open work can link files still to be made, and, once the storyboard has a `cue`, each scene
no cue plays in and each story beat no cue plays during (see
[`soundtrack.plan`](#soundtrackplan)). `slash-cli project validate` runs the same check.

Takes no params. Needs: `read`.

```json
{}
```

```json
{"errors":[{"file":"storyboard/world.json","message":"uses \"driver\", which term/courier says to avoid; write \"courier\"","path":"/entries/character~1pilot/summary"},{"file":"scenes/main.scene.json","message":"unknown storyboard entry \"character/pilto\"; did you mean \"character/pilot\"?","path":"/entities/player/components/StoryRef/ids/0"},{"file":"art/crate.png","message":"has 12 pixels in 1 color not in palette/pico: #ff0000 at (3, 4), nearest \"red\" #ff004d","path":""}],"valid":false}
```

`errors` and `warnings` are left out when empty, so a clean project returns `{"valid":true}`.

### storyboard.review

Asks a model whether new material contradicts the storyboard: a line of dialogue, a scene's
interface text, a description, an image or entries just written. `storyboard.check` catches what
rules can (broken references, words to avoid, colors off the palette); this catches what only
reading can, such as a character called by the wrong relationship or a place she has never been.
The model comes from the project's [`providers.json`](providers.md), as for `ai.complete`.

The model reads the facts `storyboard.brief` would return for the material (the entries its
scenes' `StoryRef` components name, entries linked to its files, global rules and live work),
plus every entry whose name or alias the text mentions as a whole word, and the entries those
name. Findings are advisory: each quotes the material and names the entry it contradicts, and
one whose quote is not in the material, whose entry does not exist or whose item is out of
range is dropped and counted in `unverified`, so a finding never invents a fact. When no entry
applies to the material, no model is asked.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string | | New text, such as a line of dialogue |
| `paths` | array of paths | | Project files: scenes and prefabs (each control's `text`, `placeholder_text` and `tooltip_text`), other `.json` files (their strings with a space in them), text files (whole, up to 64 KiB) and images (`.png`, `.jpg`, `.gif`, `.webp`) for a model that sees them. The open scene is read as it is now |
| `entries` | array of IDs | | Storyboard entries to review against the rest, such as ones just written |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `max_tokens` | integer | the role's, then the provider's | The most tokens to reply with |

At least one of `text`, `paths` and `entries` is needed. Needs: `read`, `network`. It changes
nothing.

```json
{"paths": ["scenes/tavern.scene.json", "dialogue/act1.txt"]}
```

```json
{"advisory":true,"facts":4,"findings":[{"confidence":"high","entry":"character/oren","path":"/entities/greeting/components/Label/text","problem":"Oren is Mira's brother, not her sister.","quote":"My sister Oren","source":"scenes/tavern.scene.json"},{"confidence":"high","entry":"character/mira","problem":"Mira has never left Lowtown.","quote":"I took the ferry up to Hightown","source":"dialogue/act1.txt"}],"items":2,"model":"llama3.2","unverified":1,"usage":{"input_tokens":420,"output_tokens":96}}
```

Each finding has the `source` (`text`, a project path, or an entry's storyboard file), the JSON
Pointer `path` inside it where there is one, the `quote`, the `entry`, the `problem` in one
sentence and the model's `confidence` (`high`, `medium` or `low`). `facts` counts the entries
the model read and `items` the pieces of material; `"replayed": true` marks a reply from the
replay file. With no entry to check against, the reply has no `model` or `usage` and says why
in `note`.

Errors: no material, or a storyboard file that is invalid (run `storyboard.check`), with
`-32602`; a missing file or unknown entry with `-32001` and, for an entry, the closest ID; a path
outside the project, a file that is not text or an image, a text file over 64 KiB or invalid
JSON with `-32002`, each with `data.path` at the param; and the provider's errors as for
[`ai.complete`](#aicomplete).

### storyboard.edit

Creates, changes or removes entries, all in one step: every edit applies or none does. It writes
the files in canonical form, appends a line to the journal, and records an undo step.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `edits` | array | required | 1 to 1000 edits, at most one per entry |
| `edits[].id` | string | required | The entry's ID |
| `edits[].version` | string or `null` | required | The version `storyboard.query` returned, or `null` to create the entry |
| `edits[].set` | object | | Fields to set; a `null` value removes a field |
| `edits[].remove` | boolean | `false` | Remove the entry; give this or `set` |
| `why` | string | | Why, for the journal |
| `by` | string | the MCP client's name | Who, for the journal |

Needs: `edit`, `filesystem`. Takes `dry_run`.

```json
{"why": "Give the pilot a rival", "by": "claude-code", "edits": [
  {"id": "character/vex", "version": null, "set": {"name": "Vex", "summary": "A rival courier."}},
  {"id": "character/pilot", "version": "f6ce5b73", "set": {"refs": ["character/vex"]}}]}
```

```json
{"changes":{"character/pilot":"45b24094","character/vex":"a77d1847"},"seq":1}
```

`changes` holds each entry's new version, or `null` for a removed one. Fields are checked against
the entry's kind, and every entry a set field names must exist, with the right kind:

```json
{"error":{"code":-32602,"data":{"path":"/edits/0/set/home"},"message":"/edits/0/set/home: unknown storyboard entry \"place/landing_pd\"; did you mean \"place/landing_pad\"?"}}
```

An edit with an old version fails with `-32005`, changes nothing, and returns the entry as it is
now in `data.current`; edit that version instead:

```json
{"error":{"code":-32005,"data":{"current":{"fields":{"links":["scenes/main.scene.json"],"name":"Pilot","refs":["character/vex"],"summary":"The player: a courier pilot on her first run."},"id":"character/pilot","version":"45b24094"},"path":"/edits/0/version"},"message":"/edits/0/version: \"character/pilot\" changed since version f6ce5b73 was read; it is now 45b24094 (see current), so edit that version"}}
```

Removing an entry that another entry still names fails; change both in one call. `undo` and
`redo` apply the reverse edit and the edit again, with the same version checks, so an undo that
would overwrite someone else's later change is refused.

### style.mark

Keeps a look the game must hold to as the storyboard entry `style/<name>`, a
[`style`](storyboard-format.md#style-references) reference, so agents working weeks later can
check their work against it. It captures a scene, the open world, an image, a model or a material
the way [`style.check`](#stylecheck) will, writes the frame as `storyboard/style/<name>.png`,
and records in the entry what was captured (`capture`), the settings that made the look
(`settings`: the scene's environment, camera attributes, lights, cameras, probes, GI and fog
volumes, `AmbientTint2D`, `Surface3D`s and material files with their params, the
transforms of those entities, and project.json's `rendering`) and its `fingerprint`: the palette
(at most 8 colors with their shares), luma at the 5th, 50th and 95th percentiles (`value`), RMS
`contrast`, mean HSV `saturation`, `warmth` (red less blue), the share of pixels on an edge
(`edges`), how many pixels wide edges are (`line_weight`), the share of pixels the same as their
neighbors (`flat`: high for cel shading and pixel art) and, for a model, its albedo texels per
meter (`texel_density`). The measures use integer math and correctly rounded square roots, so a
frame measures the same on every machine.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string | required | Lowercase letters, digits, `-` and `_`; the entry is `style/<name>` |
| `scene` | path | | A scene file, captured through its current camera (or `camera`) after `ticks` |
| `image` | path | | An image, or a `.texture.json` file |
| `model` | path | | A model, drawn on a gray stage from three quarters |
| `material` | path | | A `.standard_material.json` on a sphere, or a canvas `.material.json` on a sprite |
| `camera` | entity ID | the current camera | The camera to see a scene through |
| `size` | `[width, height]` | the window's shape, at most 320 wide; 160 square for models and materials | The frame's size in pixels |
| `ticks` | integer | 0 | Ticks to step a scene before capturing it |
| `summary` | string | "The look of ..." | One line on the look |
| `text` | string | | What to keep about it, in words: what `storyboard.brief` gives agents and what asset generators' prompts are told |
| `links` | array of paths | | More files and folders it governs; its own file always is |
| `tolerances` | object | | The drift each measure may show before a check fails, by measure |
| `why` | string | | Why, for the storyboard's journal |

Give at most one of `scene`, `image`, `model` and `material`; with none, the open world is marked
as it is now, and checks open its scene at the same tick. Marking a name again replaces its
reference. The entry is written through [`storyboard.edit`](#storyboardedit), so `undo` takes the
entry and its frame away again. Needs: `edit`, `filesystem`.

```json
{"name": "harbor-dusk", "scene": "levels/harbor.scene.json", "links": ["levels"],
 "text": "Every level is the harbor at dusk: a low warm sun under a blue-gray sky, walls of warm stone."}
```

```json
{"fingerprint":{"contrast":0.0635,"edges":0.0151,"flat":0.938,"line_weight":2.3243,"palette":{"#59668c":0.4124,"#664637":0.5176,"#b77150":0.0687},"pixels":5184,"saturation":0.4251,"value":[0.2824,0.349,0.4902],"warmth":0.0399},"frame":"storyboard/style/harbor-dusk.png","id":"style/harbor-dusk"}
```

### style.check

Holds what style references govern to them: each reference's own file, and the files of its kind
(scenes, images, models or materials) that its `links` cover, captured as the reference was
(its size, ticks and camera). For each, `drift` gives each measure's distance from the
reference's: for the palette, half the sum over both palettes of each color's share times its
distance to the nearest color of the other, in RGB over 255; for `value`, the largest change of
the three percentiles; for `texel_density`, the change over the reference's; for the rest, the
change. `over` names the measures past their tolerance, the reference's `tolerances` or the
defaults (palette 0.1, value 0.08, contrast 0.05, saturation 0.08, warmth 0.05, edges 0.05,
line weight 0.75 pixels, flat 0.1, texel density half the reference's), each as the reference's
value, the value now, the drift and the tolerance. `changed` lists the settings that differ from
the reference's, by JSON Pointer (at most 12): in a file other than the reference's own, only
those of entities both have. `creeping` names measures that drifted further at each of the last
3 recorded checks, still under tolerance: slow drift no single check fails. A frame that can't
be captured has an `error` and counts as drifted.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `references` | array of IDs | every `style` entry | The references to check against |
| `paths` | array of paths | each reference's own file and those its links cover | Files to hold to the references instead |
| `record` | boolean | `false` | Append each fingerprint to `storyboard/style_journal.jsonl`, the history `creeping` reads |
| `review` | boolean | `false` | Also write each frame to `.slash/style/<name>/` and ask a vision model through [`storyboard.review`](#storyboardreview) where it strays from the reference's frame |

At most 32 frames a call. `record` and `review` need `filesystem`; `review` also `network`.
Needs: `read`. [`test.run`](#testrun) with no paths runs it and fails each frame that drifted, at
the reference's entry.

```json
{"references": ["style/harbor-dusk"]}
```

```json
{"checked":[{"changed":["/entities/environment/Environment3D/background_color","/entities/sun/SunLight3D/light_color","/entities/sun/SunLight3D/light_energy"],"drift":{"contrast":0.0517,"edges":0.0172,"flat":0.059,"line_weight":0.0078,"palette":0.3003,"saturation":0.0081,"value":0.2039,"warmth":0.157},"over":{"contrast":"0.0635 -> 0.1152 (drift 0.0517, tolerance 0.05)","palette":"#664637 52%, #59668c 41%, #b77150 7% -> #886e5d 50%, #73b3ff 41%, #daa98d 7%, #a9846b 1% (drift 0.3003, tolerance 0.1)","value":"[0.2824, 0.349, 0.4902] -> [0.4275, 0.5294, 0.6941] (drift 0.2039, tolerance 0.08)","warmth":"0.0399 -> -0.1171 (drift 0.157, tolerance 0.05)"},"reference":"style/harbor-dusk","target":"levels/pier.scene.json"}],"drifted":1}
```

The reply above leaves out the harbor's own frame, which has no drift.

## Components

### component.set

Sets component fields on an entity, adding components it lacks. Returns only the fields whose
values changed.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | Entity ID |
| `components` | object | required | Fields to set, keyed by component type. Fields left out are unchanged; missing components are added |

Needs: `edit`. Takes `dry_run`.

```json
{"id": "player", "components": {"Transform2D": {"rotation": 1.0, "position": [64, 32]}}}
```

```json
{"changed":{"Transform2D":{"rotation":1.0}},"id":"player"}
```

`position` was already `[64, 32]`, so only `rotation` is reported. A misspelled component name
gets a suggestion:

```json
{"code":-32001,"data":{"path":"/components/Transfrom2D"},"message":"/components/Transfrom2D: unknown component \"Transfrom2D\"; did you mean \"Transform2D\"?"}
```

### component.remove

Removes components from an entity. Returns the ones it had.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | Entity ID |
| `components` | array of strings | required | Component types to remove (at least one) |

Needs: `edit`. Takes `dry_run`.

```json
{"id": "player", "components": ["Transform2D"]}
```

```json
{"id":"player","removed":["Transform2D"]}
```

## Query

### world.query

Finds entities by the components they have and their field values. Returns IDs unless `include`
asks for components, plus the total count.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `with` | array of strings | | Only entities with all of these components |
| `without` | array of strings | | Only entities with none of these components |
| `where` | array of conditions | | Field conditions; an entity must meet all of them |
| `include` | `true` or array of strings | | Components to return with each entity: `true` for all. Left out, only IDs are returned, which is cheapest |
| `omit_defaults` | boolean | `false` | Leave out fields equal to their defaults |
| `limit` | integer, 1 to 10000 | `100` | Most entities to return; `count` still covers all |

Each `where` condition is an object:

| Key | Type | Meaning |
| --- | --- | --- |
| `component` | string | Component type, e.g. `"Transform2D"` (required) |
| `field` | string | Field name. Add `.x`, `.y`, `.z`, `.w` or `.<index>` for one element of a vector, e.g. `"position.y"` (required) |
| `op` | `==`, `!=`, `<`, `<=`, `>`, `>=` | Comparison; `==` if left out. Ordering operators compare numbers or strings |
| `value` | any | Value to compare against (required) |

Needs: `read`.

```json
{"where": [{"component": "Transform2D", "field": "position.x", "op": ">", "value": 10}]}
```

```json
{"count":1,"entities":["player"],"truncated":false}
```

With components, and with defaults dropped:

```json
{"with": ["Transform2D"], "include": ["Transform2D"], "omit_defaults": true}
```

```json
{"count":1,"entities":[{"components":{"Transform2D":{"position":[64.0,32.0],"rotation":0.5}},"id":"player"}],"truncated":false}
```

`truncated` is `true` when `limit` cut the list short:

```json
{"limit": 1}
```

```json
{"count":3,"entities":["camera"],"truncated":true}
```

## Snapshots

### world.snapshot

Saves a copy of every entity under a name, to compare against with `world.diff` or go back to
with `world.restore`. A name in use is replaced. A session keeps up to 100 snapshots, and they
last as long as the session.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string, 1 to 64 characters | `"default"` | Snapshot name |

Needs: `read`.

```json
{}
```

```json
{"entities":3,"name":"default"}
```

### world.diff

Lists the entities added, removed or changed since a snapshot, by ID. `changed` holds every added
or changed entity with the new value of each field that differs: from the snapshot, or from its
default for a component the entity did not have (`{}` when every field is at its default). A
removed component is `null`. Empty sections are left out, so no changes give `{}`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `from` | string | `"default"` | Snapshot to compare from |
| `to` | string | the world now | Snapshot to compare to |

Needs: `read`. After a snapshot, moving `player` and destroying `spawn_point`:

```json
{}
```

```json
{"changed":{"player":{"Transform2D":{"position":[80.0,32.0]}}},"removed":["spawn_point"]}
```

An unknown name fails with `-32001` and the closest name:
`/from: no snapshot is named "defualt"; did you mean "default"?`.

### world.restore

Puts every entity back as it was in a snapshot. Undo reverts it; the tick counter keeps counting.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `name` | string | `"default"` | Snapshot to restore |

Needs: `edit`. Takes `dry_run`.

```json
{}
```

```json
{"entities":3,"restored":"default"}
```

## Run

### step

Advances the simulation by running every system once per tick, and lists the music clips that
started. Undo reverts the entities to how they were before.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ticks` | integer, 1 to 100000 | `1` | Ticks to run |
| `tick_seconds` | number, above 0 and at most 1 | `1/60` | Seconds per tick |

Needs: `run`. Takes `dry_run`.

```json
{"ticks": 120}
```

```json
{"tick":120,"ticks":120}
```

`tick` is the world's tick counter after the step. Undo restores entities but not the counter.

When music started a clip during the ticks, `music` lists each, oldest first, as a
[`clip_changed`](scene-format.md#clip-changes) event: the `tick` it started in, the player's
`id`, the `clip`, the clip `from` before it, the `transition` it followed, `filler` and
`automatic` when they hold, and the seconds it `waited` for its beat or bar. A `clip` of `""`
means the music stopped. At most 100 are listed, then `music_truncated` is true. From
[examples/music-timeline](../../examples/music-timeline/), as the victory sting goes back to
explore at its end by itself:

```json
{"music":[{"automatic":true,"clip":"explore","from":"victory","id":"music","tick":389,"transition":2,"waited":1.003}],"tick":420,"ticks":90}
```

### run.until

Steps the simulation until an entity matches a condition, or until none does, or the tick limit
passes, then returns once. Use it instead of stepping and querying after every tick: "when does
the ball reach the floor?", "do all enemies die within ten seconds?". Undo reverts the entities to
how they were before.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `with`, `without`, `where` | as in [`world.query`](#worldquery) | | The entities to wait for. At least one is required |
| `until` | `"any"` or `"none"` | `"any"` | Stop when any entity matches, or when none does |
| `ticks` | integer, 1 to 100000 | `600` | Most ticks to run |
| `tick_seconds` | number, above 0 and at most 1 | `1/60` | Seconds per tick |
| `include`, `omit_defaults`, `limit` | as in [`world.query`](#worldquery) | | What to return about the matching entities |

Needs: `run`. Takes `dry_run`.

The condition is checked before each tick, so one that already holds runs no ticks. The result is
`world.query`'s for the entities that match when it stops, plus `matched` (whether the condition
held), `ticks` (how many ran) and `tick` (the world's tick counter). With `"until": "none"` a
match means nothing is left, so `entities` is empty. `music` lists the clips music started, as
[`step`](#step)'s does, so one call says whether the music followed the game: "does the boss
music start within a bar of the boss arriving?".

From [examples/run-until](../../examples/run-until/), where a `gravity` system makes `ball` fall
and a `despawn` system removes bodies below y = 1000:

```json
{"with": ["Body"], "include": ["Transform2D", "Body"], "omit_defaults": true, "tick_seconds": 0.015625,
 "where": [{"component": "Transform2D", "field": "position.y", "op": ">", "value": 600}]}
```

```json
{"count":1,"entities":[{"components":{"Body":{"velocity":[0.0,1104.0]},"Transform2D":{"position":[40.0,603.75]}},"id":"ball"}],"matched":true,"tick":69,"ticks":69,"truncated":false}
```

```json
{"with": ["Body"], "until": "none", "tick_seconds": 0.015625}
```

```json
{"count":0,"entities":[],"matched":true,"tick":89,"ticks":10,"truncated":false}
```

When the limit passes first, `matched` is `false`:

```json
{"with": ["Body"], "ticks": 10, "tick_seconds": 0.015625,
 "where": [{"component": "Transform2D", "field": "position.x", "op": "!=", "value": 40}]}
```

```json
{"count":0,"entities":[],"matched":false,"tick":79,"ticks":10,"truncated":false}
```

In a running game it runs between frames, so the game waits for it, as it does for `step`.

### play

Starts the game ticking in real time, running every system each tick. No params. Needs: `run`.
Only a running game (`slash-cli run --serve`, or `slash-mcp --live` connected to one) has `play`
and `pause`; other sessions advance the world with `step`. A running game starts playing.

```json
{"playing":true,"tick":123}
```

### pause

Stops the game ticking, so the world holds still while you inspect or edit it. The game keeps
serving requests, and `step` still advances it. No params. Needs: `run`.

```json
{"playing":false,"tick":123}
```

`play` and `pause` change nothing in the world, so there is nothing to undo.

## Replays

A replay is a run recorded into a [`.replay.json`](scene-format.md#replays) file: the entities it
started from, then each tick the host stepped, the input it queued and the commands that changed
the world, in order. Playing it back in any session lands on the same world, so a player's bug
report or an agent's play session can be stepped through again, queried at any tick and kept as
a test. [examples/replays](../../examples/replays/) records a run, plays it back and seeks the
moment something happened.

Recording starts the world afresh, as playback does: held input, focus, hover, particles,
physics contacts and playing sounds start over, and the entities are stored again in the order a
replay puts them back. Gameplay systems that keep state outside components add a reset with
`World::add_reset` so they replay exactly. What a recording leaves out: commands that only read,
dry runs, failed commands, `play`, `pause`, `display.set` and `storyboard.edit`. `undo`, `redo`,
`world.restore`, `scene.open`, `scene.new`, hot-reloaded prefabs and batches holding any of these
are kept as the entities they left, since playback has neither the history nor the files.
Text pasted from the system clipboard in a window is not kept.

### replay.record

Starts recording the session's world to a `.replay.json` file, written by `replay.stop`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The file, inside the project, ending in `.replay.json` |

Needs: `read`, `filesystem`. One recording runs at a time, and not inside a batch.
`slash-cli run --record <file>` records a whole played run the same way.

```json
{"path": "replays/run.replay.json"}
```

```json
{"recording":"replays/run.replay.json","tick":0}
```

### replay.stop

Stops recording and writes the file. No params. Needs: `filesystem`. Returns the path and how
many ticks, kept commands and input events it holds.

```json
{"commands":0,"inputs":6,"path":"replays/run.replay.json","ticks":150}
```

### replay.run

Plays a replay back: puts back the entities it started from with its tick counter and next
generated ID, starts the world afresh, then steps the same ticks with the same input and
commands, to its end or to `tick`. It replaces the world, like `scene.open`, and clears the undo
history.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The `.replay.json` file |
| `tick` | integer | the end | Stop here instead: everything recorded before this tick's step has happened. A command that steps past it, such as `step`, stops where it did |

Needs: `edit`, `run`, `filesystem`. Takes `dry_run`. Refused while a recording runs.

The result holds `tick` (the world's tick now), `start` and `end` (the recording's first and last
ticks) and `matched`:
whether every hash the recording took on the way matched, and at its end the entities too. A
hash is taken after each kept command and before every 60th tick the host stepped. When the run
went another way, `diverged` is the first tick where a hash differed, `changes` (at the end) is
what differs from the recorded end in the form of [`world.diff`](#worlddiff), and `failed`
names a command that failed, where playback stopped. A file that is not a valid replay is
refused with every error's JSON Pointer in `file_errors`.

From [examples/replays](../../examples/replays/):

```json
{"path": "replays/run.replay.json", "tick": 55}
```

```json
{"end":150,"matched":true,"start":0,"tick":55}
```

With a lower jump in the game's code, the hero no longer clears the crate:

```json
{"changes":{"added":["coin"],"changed":{"coin":{...},"hero":{"Transform2D":{...}}}},"diverged":60,"end":150,"matched":false,"start":0,"tick":150}
```

### replay.seek

Moves a replay's playback to a tick, by a number of ticks, or to the first tick where an entity
matches a condition, so a bug can be looked at the moment it happens and the ticks around it.
Going forward goes on from where the last `replay.run` or `replay.seek` left the world, which is
exact and costs only the ticks between. Going back plays the run again from its start, since
physics contacts and other state outside the components can't be put back. So does going
forward after anything else changed the world: a command other than a query, ticks the host
stepped or input it queued. It replaces the world, like `replay.run`, and clears the undo
history.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | the one playing | The `.replay.json` file |
| `tick` | integer | | Go to this tick. With a search, the last tick to search |
| `ticks` | integer | | Move this many ticks from where the playback is; negative goes back |
| `with`, `without`, `where` | as in [`world.query`](#worldquery) | | Search for the first tick where an entity matches |
| `until` | `"any"` or `"none"` | `"any"` | Find a tick where any entity matches, or where none does |
| `from` | integer | the start | Where a search starts |
| `include`, `omit_defaults`, `limit` | as in [`world.query`](#worldquery) | | What to return about the matching entities |

Needs: `edit`, `run`, `filesystem`. Takes `dry_run`. Refused while a recording runs. Give
`tick`, `ticks` or a search; `tick` and `ticks` can't go together, nor `ticks` and a search.

The world at a tick has had everything recorded at that tick happen, as in `replay.run`: a
command that steps, such as `step`, takes the playback to where it stopped. A search checks
each tick from `from` up to `tick` (the end if left out) and stops at the first that holds. The
result is `replay.run`'s, plus, for a search, `world.query`'s for the entities that match and
`found`.

From [examples/replays](../../examples/replays/), the first tick with no `Zone2D` left (the coin
taken), then the tick before:

```json
{"with": ["Zone2D"], "until": "none"}
```

```json
{"count":0,"end":150,"entities":[],"found":true,"matched":true,"start":0,"tick":96,"truncated":false}
```

```json
{"ticks": -1}
```

```json
{"end":150,"matched":true,"start":0,"tick":95}
```

## Tests

### test.run

Runs the project's [`.test.json` tests](scene-format.md#tests) headless and returns only the
checks that failed, so checking a change takes one call and no logs or screenshots. Each test
opens its scene file in a session of its own and runs its steps; it fails at the first step
whose command fails, whose reply doesn't hold what the step expects, or during which a warning
or an error is logged. The session that runs `test.run` keeps its world and history, and tests
can't write files. Tests start from scene files, so save a scene before testing an edit.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `paths` | string array | every `.test.json` file | Test files and folders in the project; `build/` is skipped |
| `tests` | string array | all | Run only the tests with these names |

Needs: `run`, `filesystem`. With neither `paths` nor `tests`, it also runs
[`storyboard.check`](#storyboardcheck) and adds its errors, runs
[`soundtrack.check`](#soundtrackcheck) where the soundtrack's commands are registered (as in
`slash-cli` and `slash-mcp`) and adds its errors, runs [`l10n.check`](#l10ncheck) on a project
that lists translations and adds its errors, runs [`quest.check`](#questcheck) and adds its
errors, runs [`texture.check`](#texturecheck) on the project's texture graphs and adds its
errors, runs [`style.check`](#stylecheck) and adds a
failure at the reference's entry for each frame that drifted from its look, and, where the session may, runs
[`asset.check`](#assetcheck) on the files the project took from the asset library, which
records what it sees as their feedback: its problems come back as `assets` without failing a
test, but for a model that fails the checks it was kept with, which fails at its `check` in
`library.json`. A name in `tests` that no test has fails with `-32001` and the closest name.

The result counts the tests run and those that passed, and lists each failed check:

| Field | Meaning |
| --- | --- |
| `file` | The test file, or for a storyboard, music, quest or dialogue error the file it is in |
| `test` | The test's name |
| `path` | JSON Pointer into the file: the expected value that didn't match, the bad param of a command that failed (`/tests/<name>/steps/<i>/params/...`), the step during which something was logged, or the scene that didn't open |
| `message` | What was wrong, quoting long values cut short |
| `tick` | The test's world's tick when it failed, after the step |
| `log` | The warning or error logged, as its log line's fields |

A test file that doesn't parse or match the schema is a failed check too, with `file`, `path`
and `message`, and the other files still run.

From [examples/headless-tests](../../examples/headless-tests/), with the floor's shape disabled
so the crate falls forever:

```json
{"tests": ["crate_lands"]}
```

```json
{"failed":[{"file":"tests/main.test.json","message":"expected 1 item, got 0 items: []","path":"/tests/crate_lands/steps/0/expect/entities","test":"crate_lands","tick":600}],"passed":0,"tests":1}
```

With every check passing:

```json
{"failed":[],"passed":3,"tests":3}
```

### playtest.run

Runs many headless copies of the game at once and sums them up, for tuning values and
playtesting: "how high must the jump be to clear the pit?", "how often does the bot die with
enemy speed 120?". Each run is a session of its own started from the session's world as it is
now (unsaved edits included), or from `scene`, with one combination of the `vary` values set.
A scripted bot presses input actions before each tick, and the run stops at the first `end`
condition it meets or after `ticks`. Runs step on the job system's threads at the same time, and
the session's own world doesn't change. The game's systems come from its gameplay code (its
`SLASH_GAME_MODULE`), which every run gets.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `vary` | object of value arrays | | Values to try by `"<entity>/<Component>/<field>"`, with a part as in `"player/Transform2D/position/y"`. `"*/<Component>/<field>"` sets every entity with the component; a `.prefab.json` path in place of the entity sets the prefab, and so its instances, those spawned while the game runs too. Every combination runs, at most 8 keys |
| `runs` | integer, 1 to 64 | `1` | Runs of each combination. Combinations times runs is at most 256 |
| `seed` | integer | `0` | Run *n* of a combination presses by `chance` with seed + *n*, so runs differ and every call repeats |
| `bot` | array of presses | none | The input actions the bot presses, below |
| `end` | object of conditions | none | Conditions that end a run, by name, checked before each tick in name order: `with`, `without` and `where` as in [`world.query`](#worldquery), and `until` (`"any"` or `"none"`) as in [`run.until`](#rununtil). `"timeout"` is taken |
| `ticks` | integer, 1 to 100000 | `600` | Most ticks a run lasts |
| `tick_seconds` | number, above 0 and at most 1 | `1/60` | Seconds per tick |
| `count` | string array | every event gameplay code emits | Event kinds to count, such as `"entity.destroyed"` |
| `measure` | string array | none | Values to read when each run ends, as `vary`'s keys; `"*/<Component>"` counts the entities with it |
| `scene` | string | the open world | The scene file each run opens instead |

Each press in `bot` is an object with an `action` (an input action of the project's, with
"did you mean" when misspelled) and when to press it. With no trigger it is held from `from`
to `to`; otherwise it presses when every trigger it gives holds and lasts `for` ticks:

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `action` | string | | The input action |
| `from`, `to` | integer | `0`, the end | The ticks it may press in, counted from the run's start |
| `every` | integer | | Presses every this many ticks from `from` |
| `chance` | number, above 0 and at most 1 | | Presses at random with this chance each tick |
| `when` | condition | | Presses while entities match it, a condition as `end`'s |
| `for` | integer | `1`, or until `to` with no trigger | Ticks each press lasts |
| `strength` | number, above 0 and at most 1 | `1` | How far the action is pressed |

Needs: `run`. Runs can't write files, export or call models (they answer from the replay file).

The result has `runs`, the number made, and `results`, one per combination in order (the first
`vary` key's values change slowest), each with:

| Field | Meaning |
| --- | --- |
| `values` | The combination's values, by `vary` key |
| `ends` | With `end`: how many runs met each condition, and `timeout` for those that met none |
| `ticks` | `min`, `mean` and `max` of the ticks the runs lasted |
| `events` | Each event kind counted, per run on average |
| `measure` | Each `measure` key's value at the end: `min`, `mean` and `max` for numbers, otherwise how many runs ended with each value (as JSON text); `missing` counts runs whose entity or component was gone |
| `music` | When music started clips: by player ID, each clip's `runs` (how many runs it started in) and `first_tick` (`min`, `mean` and `max` of when it first did, in ticks from the run's start), and `transitions`, each `"<from> -> <to>"` per run on average |

Means are rounded to three decimals. A bad key, value, action or condition fails before anything
runs, with its JSON Pointer, such as `/vary/runner~1Runner~1jump_speed/1`.

From [examples/playtest](../../examples/playtest/), a runner and a 120-pixel pit, with a bot that
holds `move_right` and jumps at random:

```json
{"bot":[{"action":"move_right"},{"action":"jump","chance":0.04}],"end":{"cleared":{"where":[{"component":"Transform2D","field":"position.x","op":">=","value":600}],"with":["Runner"]},"fell":{"where":[{"component":"Transform2D","field":"position.y","op":">","value":64}],"with":["Runner"]}},"measure":["runner/Runner/coins"],"runs":16,"tick_seconds":0.015625,"ticks":400,"vary":{"runner/Runner/jump_speed":[400,500,600]}}
```

```json
{"results":[{"ends":{"cleared":0,"fell":16,"timeout":0},"events":{"coin_collected":0.75,"jumped":1.75},"measure":{"runner/Runner/coins":{"max":6,"mean":1.5,"min":0}},"ticks":{"max":143,"mean":123.313,"min":110},"values":{"runner/Runner/jump_speed":400}},{"ends":{"cleared":2,"fell":14,"timeout":0},"events":{"coin_collected":0.375,"jumped":1.688},"measure":{"runner/Runner/coins":{"max":5,"mean":1.125,"min":0}},"ticks":{"max":200,"mean":135.5,"min":109},"values":{"runner/Runner/jump_speed":500}},{"ends":{"cleared":6,"fell":10,"timeout":0},"events":{"coin_collected":0.5,"jumped":1.813},"measure":{"runner/Runner/coins":{"max":6,"mean":1,"min":0}},"ticks":{"max":200,"mean":153.25,"min":118},"values":{"runner/Runner/jump_speed":600}}],"runs":48}
```

## History

### undo

Reverts the last change to the scene or the storyboard. No params. Needs: `edit`.

```json
{"can_redo":1,"can_undo":2,"undone":"entity.destroy"}
```

With nothing to undo, it fails with `-32002` and the message `nothing to undo`. Undoing a
`storyboard.edit` whose entries changed since fails with `-32005` and changes nothing.

### redo

Reapplies the last change that `undo` reverted. No params. Needs: `edit`.

```json
{"can_redo":0,"can_undo":3,"redone":"entity.destroy"}
```

### history.get

Lists the changes `undo` and `redo` would revert or reapply, by command name. The last `undo`
entry and the first `redo` entry are next. No params. Needs: `read`.

```json
{"redo":[],"undo":["batch","component.remove","entity.destroy"]}
```

### history.log

The project's [history](history.md) changes newest first: each change's short `id`, `writer`
(`<machine>/<session>`), `machine` (human-readable machine name when recorded, else the 8-hex
machine ID prefix), first entry's `time`, last entry's `until`, `client`, `label`, number of
`entries`, entities `added`, `removed` and `changed` (distinct entity IDs over the change), and up
to 20 `entities` and `files` touched, sorted, with `file_count` giving how many files when there
are more than 20. The scanning session's waiting outside edits are recorded first. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `client` | string | every client | Only changes from this client, such as `claude-code`, `editor` or `outside` |
| `entity` | string | every entity | Only changes that added, removed or changed this entity |
| `path` | string | every file | Only changes that touched this project file path |
| `since` | string | | Only changes whose last entry is at or after this duration (`45s`, `90m`, `3h`, `2d`) or UTC time (`2026-11-22T13:05:00Z`) |
| `limit` | integer, 1 to 200 | `20` | The most changes to return |
| `before` | string | | A change ID (or, with `snapshots`, a snapshot ID or any unique prefix of 4 or more hex digits, or `start`) from a previous reply's `next`, to page past it |
| `snapshots` | boolean | `false` | List [snapshots](history.md#snapshots) and dropped worlds instead of changes |

```json
{"changes":[{"added":0,"changed":0,"client":"outside","entities":[],"entries":1,"files":["notes.txt"],"id":"2bffa3b4","label":"outside","removed":0,"time":"2026-11-22T13:05:06.000Z","until":"2026-11-22T13:05:06.000Z"},{"added":1,"changed":1,"client":"claude-code","entities":["crate"],"entries":3,"files":[],"id":"bd2eedbe","label":"entity.create","removed":0,"time":"2026-11-22T13:05:01.000Z","until":"2026-11-22T13:05:02.500Z"}]}
```

`next` is present when more changes match after this page: pass it as `before` to get the older
ones. Without a recorder for the session it fails with `history is off for this session`.

With `snapshots: true` it returns `{"snapshots": [...]}` instead, newest first (ties by ID): each
item has its short `id`, `label`, `time`, `client` (left out when empty, as for `start`), the
number of `files`, `frame` (whether it keeps a picture), `scene` and `unsaved` when it keeps a
world, `dropped: true` for a world a session threw away (its `label` is `dropped: <scene>`, or
`dropped: unsaved world`), and `checkpoint` (`{"session", "n"}`) for a checkpoint. `limit` and
`since` apply. When there are more, `more: true` comes with `next`, the short ID of the last
snapshot listed: pass it as `before` to list the older ones. A `before` that names no snapshot, or
more than one, fails with `-32002` at `/before`. `client`, `entity` and `path` filter changes, so
with `snapshots` they fail with `-32002` at their own pointer.

### history.show

One change (all its entries) or one entry, by its ID or any unique prefix of 4 or more hex
digits. `change` is the change summary as `history.log` gives it; each entry has its `id`, `n`,
`time`, `command`, `params`, `world` changes (with stored `{"$object": h}` values read back and,
over 4,096 bytes, cut to 4,096 bytes ending in `…(<n> bytes)`; one whose object is gone from the
store becomes `{"missing": "<hash>"}` and the rest still shows) and `files`: each path's unified
`diff` with 3 lines of context, or `"binary"` (a NUL byte or non-UTF-8), `"too_large"` (over
256 KiB) or `"missing"` (a side's stored bytes are gone), and `before_bytes` and `after_bytes`
(null for a side that doesn't exist, as for a file created or removed). The sides themselves are
left out: a diff of a text file holds every changed line, and a recorded image or model would
fill the reply with bytes. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | A change's or entry's ID, or any unique prefix of 4 or more hex digits; exactly one of `id` and `snapshot` |
| `snapshot` | string | | A snapshot's ID, unique prefix, `start` or exact label, named as `history.restore` names it (a dropped world too); gives the snapshot instead of a change |
| `frame` | boolean | `false` | With `snapshot`: also its picture as a base64 PNG `png` (MCP sends it as an image), with `frame.width` and `frame.height`; `frame: true` with `id` fails with `-32002` at `/frame` |
| `values` | boolean | `true` | Read large values back and give each file's diff and sizes; `false` leaves `$object` references and makes `files` a sorted array of paths |
| `full` | boolean | `false` | Also give each file's `before` and `after` text, only for a side that is UTF-8 with no NUL and at most 256 KiB; any other side stays out (its `*_bytes` says how big it is) |

```json
{"change":{"added":0,"changed":0,"client":"outside","entities":[],"entries":1,"files":["notes.txt"],"id":"2bffa3b4","label":"outside","removed":0,"time":"2026-11-22T13:05:06.000Z","until":"2026-11-22T13:05:06.000Z"},"entries":[{"command":"outside","files":{"notes.txt":{"after_bytes":30,"before_bytes":23,"diff":"--- before\n+++ after\n@@ -1,2 +1,2 @@\n first line\n-second line\n+second line edited\n"}},"id":"2bffa3b4","n":4,"params":{},"time":"2026-11-22T13:05:06.000Z"}]}
```

An unknown or ambiguous ID fails with `-32002`, listing up to 5 matching IDs. Showing an entry
returns the same change summary and only that entry; showing the change's ID returns all its
entries.

With `snapshot`, the reply is the snapshot instead of a change: `snapshot` is its `history.log`
item (with `snapshots: true`), `files` its first 100 paths sorted and `file_count` how many it
holds (0 for a dropped world, which keeps no files). With `frame: true` and a frame kept, `png` is
the picture and `frame` its `width` and `height`; when the frame's object is gone from the store,
`frame` is `{"missing": "<hash>"}` and there is no `png`. A snapshot with no frame (files only, or
a dropped world) gives neither. `id` and `snapshot` together, or neither, fail with `-32002` at
`/snapshot` or `/id`; an unknown snapshot fails with `-32001` at `/snapshot` with "did you mean"
over the labels, an ambiguous prefix with `-32002`. `full: true` and `values: false` apply to a
change only: with `snapshot` they fail with `-32002` at `/full` and `/values`. A snapshot's ID given
as `id` fails as an unknown ID that says to pass it as `snapshot`.

```json
{"file_count":10,"files":["AGENTS.md","CLAUDE.md","notes.txt","opencode.json","project.json","scenes/main.scene.json","src/game.cpp","storyboard/glossary.json","storyboard/work.json","tests/main.test.json"],"frame":{"height":270,"width":480},"png":"iVBORw0KGgo…","snapshot":{"client":"agent","files":10,"frame":true,"id":"7cb54bc0","label":"before cleanup","scene":"main.scene.json","time":"2026-12-16T22:50:02.174Z","unsaved":false}}
```

### history.diff

Compares two [history](history.md#diff) snapshots, or two history entries or changes.

`from` is resolved as a snapshot name first (full ID, unique prefix of 4 or more hex digits,
`start` or exact label, newest label wins) and then as a change or entry ID (any unique prefix of
4 or more hex digits). A hex-looking label resolves as a snapshot before entry IDs, and a prefix
that matches both a snapshot and a change or entry fails with `-32002` listing both. A name that
matches no snapshot, change or entry fails with `-32001` at its pointer ("no snapshot, change or
entry is named or numbered ...") with "did you mean" over the labels when one is close; an
ambiguous prefix stays `-32002`. `to` is the other side; a snapshot's default is the project now
(`"now"` is accepted explicitly too), and an entry's default is the newest entry (`"now"` is
refused for entries with `-32002` at `/to`). Comparing a snapshot with an entry fails with
`-32002` at `/to` ("compare a snapshot with a snapshot, or an entry with an entry"), and an
entry older than `from` fails with `-32002` at `/to`. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `from` | string, required | | A snapshot's ID, prefix, `start` or label, or a change's or entry's ID or prefix |
| `to` | string | now, or the newest entry | The other side, of the same kind (for snapshots `"now"` too) |
| `values` | boolean | `false` | For entries only, give each changed pointer's `[before, after]` values instead of only the pointer |

Between two snapshots the reply has `from` and `to` (short IDs, or `"now"`), and `files` with
`added`, `removed` and `changed` path lists (`changed` entries are `{"path", "lines"}`, where
`lines` is `"+a -b"`, `"binary"`, `"too_large"` or `"missing"`), or `null` when either side is a
dropped world (which holds no files). `files.counts` gives the totals; only the first 100 changed
paths (sorted) are read. `world` gives each side's `{"scene", "unsaved"}` or null, with
`"missing"` on a side whose world object is gone (and then no `entities`); when both hold a world
and differ, `entities` has `added`, `removed` and `changed` (`{id: {Component: [pointers]}}`, no
values) plus `counts`; a component only one side's entity has is listed as `[""]`. A snapshot
whose stored file list object is missing fails the diff. Between entries the reply has `from`,
`to`, `entries` (how many entries were summed), `files` as above, `scenes` and `scene_count`;
each scene has `added` and `removed` entity IDs, `changed` entity IDs by component and pointers,
and `counts` of its entity totals; each component is netted from its edits and whole-component
adds and removes (an entity whose needed object is missing is `{"missing": "<hash>"}` in place of
its components), and with `values: true` a component is an object mapping each pointer to
`[before, after]` instead of an array of pointers. Every list and map is cut to 100 items, with
counts or `scene_count` giving the totals.

```json
{"files":{"added":[],"changed":[{"lines":"+1 -2","path":"notes.txt"}],"counts":{"added":0,"changed":1,"removed":0},"removed":[]},"from":"75ec0b49","to":"now","world":{"entities":{"changed":{"crate":{"Transform2D":["/position"]}},"counts":{"added":0,"changed":1,"removed":0}},"from":{"scene":"main.scene.json","unsaved":true},"to":{"scene":"main.scene.json","unsaved":true}}}
```

### history.status

What the project's history store holds: `mode` (`local` or `shared`), the project-relative store
folder `dir`, this machine's name `machine` (from `machine.json` or the short 8-hex ID) and
machine ID `machine_id`, counts of
`writers`, `changes`, `entries` and `snapshots`, `bytes` the store holds,
`teammates_waiting` (teammates' unapplied entries in shared mode, always `0` in local mode),
`open_conflicts` (unresolved shared conflicts, always `0` in local mode), `remote` (configured
`history.server` URL or folder path, or null), `remote_error` (last remote sync error message, or
null), `last_sync` (UTC timestamp of the last successful remote sync, or null), and `open_change`
(`id`, `label`, `entries`) or null when the session has no open change. No params. Needs: `read`. In
`slash-cli call`, whose calls share one writer, `open_change` is that writer's change while its
last entry is under 3 seconds old.

```json
{"bytes":2107,"changes":2,"dir":".slash/history","entries":4,"last_sync":null,"machine":"m1","machine_id":"m1","mode":"local","open_change":{"entries":1,"id":"2bffa3b4","label":"outside"},"open_conflicts":0,"remote":null,"remote_error":null,"snapshots":1,"teammates_waiting":0,"writers":1}
```

### history.label

Names the calling client's latest change in this session (the client that sent the command, or
`agent`), open or closed, 1 to 200 characters; the last label wins. A pending outside edit is
recorded first, as its own change, and is not the one named. Needs: `edit`. Fails with `-32002`
when the client has recorded nothing in this session (in `slash-cli call`, in the writer its
calls share).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string, required | | The change's new label, 1 to 200 characters |

```json
{"change":"bd2eedbe","label":"crate placed"}
```

### history.snapshot

Keeps the whole project in the [history](history.md#snapshots) under a label: every tracked file,
the open world and, unless `frame` is false, a picture of it drawn on the CPU that fits in a
480 by 480 px box (1920x1080 gives 480x270, 1080x1920 gives 270x480). The world is kept when a
scene is open or the world has edits (even when it was never saved); a session with no scene and
no edits keeps files only, and the reply has no `scene` or `unsaved`. Waiting outside edits are
recorded first, as their own entry, and the open change is closed. It writes only to the history
store: no entry, no undo step and no file in the project, and a snapshot of an unchanged project
adds no objects (`stored` is 0; only its manifest is written). It fails with `-32002` inside a `batch`, while the editor plays, and without
a recorder (`history is off for this session`). Needs: `edit`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `label` | string, required | | What the snapshot is for, 1 to 200 characters |
| `frame` | boolean | `true` | Keep a picture of the world |

```json
{"files":3,"frame":{"height":270,"width":480},"id":"75ec0b49","label":"before cleanup","scene":"main.scene.json","stored":2,"unsaved":true}
```

`id` is the shortest form of the snapshot's SHA-256 that no other snapshot shares (8 hex digits or
more), `files` how many tracked files it holds, `stored` how many objects it added to the store
(files, world and frame), `scene` the open scene's path (`""` for an unsaved world; absent when no
world was kept) and `frame` its size, or null.

### history.restore

Puts a [history](history.md#restore) snapshot back, its files and its world, as one history entry
(`restores` names the snapshot) and one undo step. The snapshot is named by its ID, a unique prefix
of 4 or more hex digits, `start` or an exact label (the newest wins); a dropped world from
`history.log` with `snapshots` opens unsaved and writes no file. Every tracked file that differs
is written back, added again or removed; the snapshot's world is opened unless `paths` limits the
restore, when the open world is reloaded only if the restore writes its scene file. Undo puts back
the world, the scene path and the unsaved flag. It fails with `-32001` and "did you mean" for an
unknown name, `-32002` for an ambiguous prefix, a bad path (at `/paths/<i>`), `paths` with a
dropped world, an empty `paths` list (`-32602`), a call inside a `batch`, a snapshot whose world
names a scene path that isn't a restorable `.scene.json` file (at `/snapshot`) and a call while the
game plays (restores wait until it stops), and `-32005` with `{"scene", "session", "client"}` when
another live session has open a scene file it would write or remove (a dry run too). A dry run
returns the same reply and changes nothing. Needs: `edit`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `snapshot` | string, required | | A snapshot's ID or unique prefix, `start`, or its exact label |
| `paths` | array of strings, 1 to 1,000 | all files | Put back only these files and folders |

```json
{"files":{"paths":["notes.txt"],"removed":0,"written":1},"label":"before cleanup","snapshot":"75ec0b49","world":{"reopened":true,"scene":"main.scene.json","unsaved":true}}
```

`snapshot` is the snapshot's short ID, `files` counts the files written and removed with the first
50 paths, and `world` is null when the world was left alone.

### history.revert

Reverses a [history](history.md#revert) change or entry on the project as it is now, as one undo
step. A change's ID reverts every entry of the change; an entry's ID reverts that entry (`entry: true`
takes the ID as an entry's even where it is also its change's). The
world edits go to the session's open scene (`""` for an unsaved world) or to the scene files,
which are rewritten in canonical form; file edits are merged three ways and staged with undo.
A revert is recorded as one history entry whose `reverts` names the reverted entries' full IDs
newest first, and as one undo step. When an edit can't be reverted, the command fails with
`-32005` and `data.conflicts`: each conflict has `entry` (short ID), `kind` (`field`, `added`,
`removed`, `file`, `missing` or `scene`), the non-empty `scene`, `id`, `component`, `pointer`,
`path`, `expected`, `now` (large values cut to 4,096 bytes) and `at` fields, and `later` (the
later entries that touched the same thing, newest first, each `{"id", "client", "label"}`); a
scanned outside edit of a file is an ordinary entry and is listed; only `scene` conflicts (an
outside edit, or a closed scene that a restore and world edits would put back differently: open
it and revert again), and a file or scene that can't be read, name no later entry. A dry run
leaves the project unchanged and succeeds with `"conflicts"` in its result when it found some. It
refuses with `-32005` and `{"scene", "session", "client"}` when a scene it must change is open in
another live session (the open scene's file included, when it would be rewritten), with `-32005`
when the scene this session has open has unsaved edits, the batch's own included, and would be
rewritten as a file (without unsaved edits the file is written and the open world replaced), with
`-32005` when the reverted open world would not load, and with `-32005` when it follows a
`scene.new`, `scene.open`, `replay.run` or `replay.seek` in the same batch. The conflicts message
suggests `include_later` only when a conflict has later entries. Needs: `edit`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string, required | | A change's or entry's ID, or any unique prefix of 4 or more hex digits |
| `include_later` | boolean | `false` | Also revert the later entries that block this one, newest first |
| `entry` | boolean | `false` | Treat id as one entry's, even where it is also its change's |

```json
{"files":[],"reverted":["619e93b2","306839a6"],"scenes":["main.scene.json"]}
```

`reverted` lists the reverted entries' short IDs newest first, `scenes` the scene paths changed
(`""` for the session's unsaved world) and `files` the other project paths written or removed.
Reverting a revert puts the change back.

### history.conflicts

Open shared-history conflicts and superseded resolutions for the project. Empty in local mode or
when no conflicts exist; fails with `"history is off for this session"` when history is off. Large
`base`, `mine` and `theirs` values are cut to 4,096 bytes. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | Only conflicts for this project file path |

```json
{"conflicts":[],"superseded":[]}
```

Each item in `conflicts` has `id`, `kind` (`field`, `json`, `text`, `binary` or `delete`), `path`,
`scene`, `entity`, `component`, `pointer`, `at`, `base`, `mine`, `theirs`, `mine_entry`,
`theirs_entry`, `mine_client`, `theirs_client`, `mine_machine` and `theirs_machine`. Each item in
`superseded` has `conflict`, `winner_entry`, `winner_writer`, `winner_time`, `loser_entry`,
`loser_writer` and `loser_time`.

### history.resolve

Resolves an open shared-history conflict using `mine`, `theirs`, or an explicit value, recording a
resolution entry that covers both conflicting sides so teammates converge. Give `take` or `value`,
not both: `take` treats `"mine"` and `"theirs"` as choices and any other JSON value as an explicit
replacement, while `value` always treats its argument as a literal value (so a string field can be
resolved to `"mine"` or `"theirs"`). Text conflicts accept `"mine"`, `"theirs"`, or a string;
binary and delete conflicts accept only `"mine"` or `"theirs"`. Unknown or ambiguous conflict IDs
fail with `-32002` (with `matches` on ambiguity). Supports `dry_run`. Needs: `edit`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `conflict` | string, required | | The open conflict's ID, or any unique prefix of 4 or more hex digits |
| `take` | any | | `"mine"`, `"theirs"`, or an explicit JSON/string replacement value |
| `value` | any | | An explicit literal value (mutually exclusive with `take`), so string values like `"mine"` or `"theirs"` are unambiguous |

```json
{"choice":"theirs","conflict":"0123…","entry":"abcd…","kind":"json","path":"config.json","remaining_conflicts":0}
```

`choice` is `"mine"`, `"theirs"` or `"value"`; `entry` is the recorded resolution entry's ID (or
`null` when nothing was recorded, such as on a dry run).

### history.sync

Pushes local shared-history entries and pulls teammates' entries from the configured
`history.server` (an HTTP/HTTPS history server or a shared folder outside the project), then
applies pulled entries to disk and merges/reloads the open scene without losing unsaved edits.
Bypasses the background failure cooldown and clears `history.status`'s `remote_error` on success.
Returns `pushed_lines`, `pushed_objects`, `pulled_lines`, `pulled_objects`, `applied_entries`,
`open_conflicts`, and `remote` (the configured URL or folder path). Fails with `-32002` when
history is off, `history.mode` is not `"shared"`, or `history.server` is unset, and fails with an
error when the remote cannot be reached. No params. Needs: `read`, `filesystem`, `network`.

```json
{"applied_entries":1,"open_conflicts":0,"pulled_lines":1,"pulled_objects":1,"pushed_lines":0,"pushed_objects":0,"remote":"http://127.0.0.1:49152"}
```

## Work

What agents' sessions did, from the project's [work journals](watching-agents.md). MCP clients
load these with `tools_load`'s `work` group.

### work.feed

Lines of a session's journal: each edit with its changes and files, runs of reads, failures, and
tests and checks with their results. Writes the calling session's waiting reads first. Needs:
`read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | the newest live session, else the newest journal | The session's ID |
| `after` | integer | | Only lines after this number, oldest first (a reply's `next`); without it, the last lines |
| `limit` | integer, 1 to 500 | `20` | The most lines to return |
| `text` | boolean | `false` | Lines in plain words rather than as JSON |

```json
{"lines":["13:05:03  claude-code  entity.create {\"id\":\"crate\"}  +crate"],"live":true,"more":false,"next":7,"session":"20261122-130500-4f2a"}
```

`more` says lines after these are waiting; call again with `after` set to `next`. A session
with no journal fails with `-32001`.

### work.digest

A summary of the project's sessions' work over a stretch: sessions and their clients, commands,
reads and failures, the scenes and files changed, the entities added, removed and changed, the
last result of each test command and each check's state (`started_failing` when it passed
earlier in the stretch), with the same in a dozen plain `lines`. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `since` | string | `"3h"` | A duration (`45s`, `90m`, `3h`, `2d`) or a UTC time (`2026-11-22T13:05:00Z`) |
| `session` | string | every session | Only this session |

```json
{"checks":{"storyboard.check":{"gist":"ok","ok":true,"runs":1,"time":"2026-11-22T13:05:09.000Z"}},"commands":4,"entities":{"added":2,"changed":1,"removed":0},"failed":1,"files":["main.scene.json"],"from":"2026-11-22T13:05:01.000Z","last_failure":{"command":"entity.get","message":"/id: no entity has the id \"crat\"; did you mean \"crate\"?","time":"2026-11-22T13:05:08.000Z"},"lines":["1 session: 20261122-130500-a1b2 (slash-mcp, claude-code)","4 commands and 2 reads from 13:05:01 to 13:05:11 UTC; 1 failed.","..."],"reads":2,"scenes":["main.scene.json"],"sessions":[{"clients":["claude-code"],"commands":4,"host":"slash-mcp","id":"20261122-130500-a1b2","live":false}],"since":"2026-11-22T13:00:00.000Z","tests":{},"until":"2026-11-22T13:05:11.000Z"}
```

### work.checkpoint

Marks a checkpoint in the calling session's work, as `scene.save` and a `test.run` with no
failures do by themselves: a [project history](history.md) snapshot of the files, the world and a
frame drawn on the CPU, so a person can [compare](#workcompare) it and go back to it
([checkpoints](watching-agents.md#checkpoints)). `files` and `removed` are the paths the session
wrote and deleted since its previous checkpoint; `snapshot` is the snapshot's full ID. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `label` | string, at most 200 characters | | What the work has reached, in a few words |

```json
{"files":[],"frame":true,"label":"crate placed","line":5,"n":2,"reason":"work.checkpoint","session":"20261122-150646-d839","snapshot":"3f1c9a52e07b84d6a1c3f5e8b920d47c6a1e3b5f7d9024c8e6a4b2f0d8c6e4a2","time":"2026-11-22T15:06:47.358Z"}
```

It fails in a session that keeps no checkpoints (no journal, or `project.json`'s
`work.checkpoints` off), for watchers, inside a [`batch`](#batch) (as `history.snapshot` does:
the snapshot would hold a world the batch may undo) and, with `project history is off;
checkpoints are kept in it`, when the session has no history recorder. The snapshot's label is
`checkpoint <n> of <session ID>: <label or reason>`, cut to 200 characters, so a label names
one checkpoint of one session.

### work.checkpoints

A session's checkpoints, oldest first: each one's number, time, reason (the command that took
it), label, journal line, `files`, the files the session wrote since the previous checkpoint
(`removed` lists those it deleted), the snapshot ID that keeps it and whether it has a frame.
The files are read from the history logs of every machine the session wrote from. Checkpoints
come from the history store; with history off the command fails with `project history is off;
checkpoints are kept in it`, as `work.compare` and `work.timeline` do. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | the newest live session, else the newest journal | The session's ID |
| `after` | integer | | Only checkpoints after this number |
| `image` | boolean | `false` | Each one's frame as a base64 PNG, as `png` |

```json
{"checkpoints":[{"files":["main.scene.json"],"frame":true,"line":8,"n":3,"reason":"scene.save","snapshot":"b7d2e9014a6c3f58d1e0a92b4c7f6385e1d0a9b8c7f6e5d4a3b2c1d0e9f8a7b6","time":"2026-11-22T15:06:47.360Z"}],"session":"20261122-150646-d839"}
```

### work.compare

What changed between two of a session's checkpoints, as the two snapshots differ
([`history.diff`](#historydiff)): the files added, removed and changed (with the lines added and
removed), and the entities as [`history.diff`](#historydiff) gives them when both checkpoints hold
a world: the IDs added and removed, and for each changed entity the JSON Pointers of the changed
fields of each component (no values), with `counts`. `from` and `to` say each checkpoint's number,
time, reason, label, journal line and whether it has a frame, not its snapshot. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | the newest live session, else the newest journal | The session's ID |
| `from` | integer | the checkpoint before `to` | The checkpoint to compare from |
| `to` | integer | the last checkpoint | The checkpoint to compare to |
| `image` | boolean | `false` | Both frames as base64 PNGs, as `from.png` and `to.png`, to set side by side |

```json
{"entities":{"changed":{"crate":{"Transform2D":["/position"]}},"counts":{"added":0,"changed":1,"removed":0}},"files":{"added":[],"changed":[{"lines":"+1 -1","path":"main.scene.json"}],"counts":{"added":0,"changed":1,"removed":0},"removed":[]},"from":{"frame":true,"line":8,"n":3,"reason":"scene.save","time":"2026-11-22T15:06:47.360Z"},"session":"20261122-150646-d839","to":{"frame":true,"line":11,"n":4,"reason":"scene.save","time":"2026-11-22T15:06:47.362Z"}}
```

A checkpoint the session doesn't have fails with `-32001` and the path of the param that named
it.

### work.view

A session as it is now, in one call, for an agent a person asks how the work is going: its world
drawn on the CPU, its plan, whether it is paused, its last lines in plain words and its last tests
and checks ([remote viewing](watching-agents.md#remote-viewing)). Another live session's view goes
through that session's watch server, between its own commands; once a session has ended, it comes
from its files, with its last checkpoint's frame as kept (`frame.checkpoint`) and `live` false.
Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | this session, else the newest | The session's ID |
| `image` | boolean | `true` | The frame as a base64 PNG, as `png`; MCP sends it as an image |
| `width` | integer, 160 to 1280 | `640` | The frame's width at most, in pixels |
| `lines` | integer, 0 to 50 | `8` | The last lines of the feed to include |

```json
{"frame":{"height":180,"width":320},"live":true,"paused":{"why":"Crates go by the gate"},"plan":{"status":"working","steps":[{"done":true,"text":"Lay the floor"},{"done":false,"text":"Stack the crates"}],"task":"Build the yard"},"png":"iVBORw0...","recent":["14:00:11  checkpoint 2: first crate"],"session":"20261122-140000-y4rd"}
```

A session that isn't running and has no journal here fails with `-32001`.

### work.timeline

A session's checkpoints' frames in one picture, oldest first, in rows of `columns`, with each
one's number, reason, label, time and how many files the session wrote since the previous
checkpoint: the way the work went, for a person far away. With history off it fails with `project
history is off; checkpoints are kept in it`. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | this session, else the newest | The session's ID |
| `after` | integer | | Only checkpoints after this one |
| `limit` | integer, 1 to 48 | `12` | The most checkpoints in the picture |
| `width` | integer, 64 to 480 | `192` | Each frame's width, in pixels |
| `columns` | integer, 1 to 8 | `4` | Frames in a row |

```json
{"checkpoints":[{"files":1,"n":1,"reason":"scene.save","time":"2026-11-22T14:00:06.000Z"},{"files":0,"label":"first crate","n":2,"reason":"work.checkpoint","time":"2026-11-22T14:00:10.000Z"}],"more":true,"next":2,"png":"iVBORw0...","session":"20261122-140000-y4rd"}
```

`more` says checkpoints after these are waiting; call again with `after` set to `next`. A session
with no checkpoints after `after` fails with `-32001`.

### work.report

Writes one self-contained HTML page of a session's work, to hand on as an artifact or a file in a
chat: its plan, a summary with its tests and checks, each checkpoint's frame and what changed
since the one before, and its feed. It goes in `.slash/work/reports/<session>.html`. Needs:
`read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | this session, else the newest | The session's ID |
| `since` | string | the whole session | A duration (`45s`, `90m`, `3h`, `2d`) or a UTC time |

```json
{"bytes":48211,"path":".slash/work/reports/20261122-140000-y4rd.html","session":"20261122-140000-y4rd"}
```

A `since` that is neither fails with `-32602` at `/since`.

### work.plan

The agent's plan: what it is doing and its steps, which people watching see beside its commands
([steering](watching-agents.md#steering)). Set the `task` and `steps` at the start of a task, tick
steps with `done` as they finish and set `status` to `blocked` when a person is needed. With
none of those, it returns the plan (another session's with `session`), and watchers may only
read it. Each change is a line of the journal; the reply is the whole plan. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `task` | string, at most 200 characters | | What the agent is doing, in a few words |
| `steps` | array of up to 50 | | Every step, replacing the list: its text, or `{"text", "done", "story"}` |
| `done` | array of integers | | Steps to tick, by number from 1 |
| `status` | `"working"`, `"blocked"` or `"done"` | `"working"` | How the task stands |
| `session` | string | this session | Read this session's plan instead |

A step's `story` names a storyboard `task/...` entry it finishes. Ticking it while the task is
still open hands back the [`storyboard.edit`](#storyboardedit) edit that closes it, in
`story_edits`; pass them on as they are.

```json
{"task": "Build the boss room", "steps": ["Lay out the floor",
  {"text": "Place the boss", "story": "task/boss_room"}, "Run the tests"]}
```

```json
{"done": [1, 2]}
```

```json
{"status":"working","steps":[{"done":true,"text":"Lay out the floor"},{"done":true,"story":"task/boss_room","text":"Place the boss"},{"done":false,"text":"Run the tests"}],"story_edits":[{"id":"task/boss_room","set":{"status":"done"},"version":"79769a08"}],"task":"Build the boss room"}
```

A step number past the list fails with `-32002` and the param's path; a `story` that names no
task fails with `-32001` and the closest ID.

### work.pause

Pauses the agent's edits, for a person watching: until [`work.resume`](#workresume), every
command a watcher couldn't run (anything that changes the world or files, or needs more than
`read`) fails with `-32006`, its message carrying `why` and its `data.paused` the pause. Reads
still work, so the agent can look around and say what it was doing. Only watchers may call it:
through the session's watch server (`slash-cli work pause` or the watch page), or from another
session with `session`, which goes through that watch server
([remote viewing](watching-agents.md#remote-viewing)); the agent's own call fails with `-32003`.
Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `why` | string, 1 to 500 characters | required | Why, for the agent |
| `session` | string | | Another running session to steer, as named in `.slash/work/sessions.json` |

```json
{"paused":{"why":"Wrong level: use level_2"}}
```

```json
{"error":{"code":-32006,"data":{"paused":{"why":"Wrong level: use level_2"}},"message":"a person watching paused this session's edits: \"Wrong level: use level_2\"; reads still work, and edits will once they resume"}}
```

### work.resume

Lets the agent edit again after [`work.pause`](#workpause); `resumed` says whether it was paused.
Only watchers may call it, or another session with `session`, as `work.pause`. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `session` | string | | Another running session to steer |

```json
{"resumed":true}
```

### work.note

Leaves the agent a note, for a person watching. Nothing stops: the agent's next reply, success
or error, carries the notes waiting in `notes` (`[{"text"}]`), once. Notes are words for the
agent to weigh, never commands the engine runs. Only watchers may call it, or another session
with `session`, as `work.pause`. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string, 1 to 2000 characters | required | The note |
| `session` | string | | Another running session to steer |

```json
{"waiting":1}
```

## Several at once

### batch

Runs several commands in one call. If any fails, none of their changes to the scene are kept and
the error names the failing command. One undo reverts the whole batch.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `commands` | array of 1 to 1000 `{"command", "params"}` objects | required | Commands to run in order |

Needs no capability itself; each command inside it is checked as usual. Takes `dry_run`, which
the commands inside it cannot. A batch cannot contain another `batch`, `undo` or `redo`.

```json
{"commands": [
  {"command": "entity.create", "params": {"id": "enemy_01", "components": {"Transform2D": {"position": [200, 40]}}}},
  {"command": "component.set", "params": {"id": "player", "components": {"Transform2D": {"rotation": 1.0}}}}
]}
```

```json
{"results":[{"id":"enemy_01"},{"changed":{"Transform2D":{"rotation":1.0}},"id":"player"}]}
```

When one command fails, the error gives its index, its name and the JSON Pointer of the bad value
inside the batch:

```json
{"code":-32002,"data":{"command":"entity.create","index":1,"path":"/commands/1/params/id"},"message":"/commands/1 (entity.create) failed, so nothing was changed. /id: entity id \"a\" is already in use"}
```

## Observe

### events.subscribe

Starts queueing world events for `events.read`, so an agent learns what happened without
re-querying the world. A session keeps up to 16 subscriptions, each with up to 1000 queued
events; when a queue is full the oldest event is dropped.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `kinds` | array of strings | all | Only these kinds of event (below) |
| `ids` | array of strings | all | Only events about these entity IDs |

| Kind | When | Fields |
| --- | --- | --- |
| `entity.created` | An entity with an ID is created, by a command or a system | `id` |
| `entity.destroyed` | An entity with an ID is destroyed | `id` |
| `command` | A command changed the world, including `step`, `undo` and `redo`, or a prefab reload (`"command": "asset.reload"`) or new gameplay code (`"command": "gameplay.reload"`) did | `command`, and `changes` as [`world.diff`](#worlddiff) returns them |
| `asset.reloaded` | A loaded asset or prefab file changed on disk, or a file an asset read as it loaded did (both are reported) | `data`: `path`, `type`, and `version`, or `error` if it no longer loads |
| `gameplay.reloaded` | The game's code was rebuilt and swapped in, or failed to load | `data` as [`gameplay.build`](#gameplaybuild)'s `reload` |
| anything else | Gameplay code called `World::emit`, e.g. `"coin_collected"` | `id` and `data`, if the game gave them |

Every event also has `seq`, which counts up across the session, and `tick`, the world's tick when
it happened. A failed command or a dry run queues nothing. Opening or creating a scene, `undo`,
`redo` and `world.restore` queue one `command` event instead of an event per entity. An unknown kind starting with `entity.` fails
with "did you mean". Needs: `read`.

```json
{}
```

```json
{"subscription":"events_1"}
```

### events.read

Returns and removes a subscription's queued events, oldest first.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `subscription` | string | required | Name from `events.subscribe` |
| `limit` | integer, 1 to 1000 | `100` | Most events to return |

Needs: `read`. After creating `enemy_01` and turning `player`:

```json
{"subscription": "events_1"}
```

```json
{"dropped":0,"events":[{"id":"enemy_01","kind":"entity.created","seq":1,"tick":0},{"changes":{"added":["enemy_01"],"changed":{"enemy_01":{"Transform2D":{"position":[200.0,40.0]}}}},"command":"entity.create","kind":"command","seq":2,"tick":0},{"changes":{"changed":{"player":{"Transform2D":{"rotation":1.0}}}},"command":"component.set","kind":"command","seq":3,"tick":0}],"more":false}
```

`dropped` counts the events lost since the last read because the queue was full, and `more` is
`true` when `limit` left events in the queue.

### events.unsubscribe

Stops a subscription and drops its queued events.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `subscription` | string | required | Name from `events.subscribe` |

Needs: `read`.

```json
{"unsubscribed":"events_1"}
```

### log.tail

Returns the most recent engine log lines as JSON objects, oldest first.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `lines` | integer, 1 to 1000 | `50` | How many lines |
| `level` | `"debug"`, `"info"`, `"warn"` or `"error"` | all | Only lines at this level or above |

Needs: `read`.

```json
{"lines": 2, "level": "warn"}
```

The result is `{"lines": [...]}`, each line an object such as
`{"level":"info","msg":"server listening","url":"http://127.0.0.1:34467"}`. A session captures
only the lines logged while it is open, so a fresh one returns `{"lines":[]}`.

### frame.capture

Draws the frame the window shows now, on the CPU: the 3D world through its current `Camera3D`
([scene-format.md](scene-format.md#3d-nodes)), then the world's sprites, tile maps, particles and
lights, then the collision shapes if asked, then the controls, over the project's
`rendering.clear_color` (or a `Environment3D`'s background), at the window size
(`window.width` and `height` in `project.json`). The software device that draws it shades with
the same code as the GPU device's shaders, so the pixels are the same on every machine and with
no GPU. Nothing changes. [examples/frame-capture](../../examples/frame-capture/) calls it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `points` | array of `[x, y]`, 1 to 256 | | Window pixels to return the colors of |
| `region` | `[x, y, width, height]` | the whole window | Only this part of the window, in window pixels |
| `scale` | number, 0.05 to 4 | `1` | Image pixels per window pixel |
| `image` | boolean | `false` | Return the image as a base64 PNG in `png` |
| `path` | string | | A `.png` file to write, relative to the project |
| `time` | number | the tick's | Seconds of game time for materials' `time` nodes and [animated tiles](scene-format.md#animated-and-large-tiles) |
| `collisions` | boolean | `false` | Draw every `Collider2D` and `PolygonCollider2D` over the world |
| `frames` | integer, 1 to 120 | `1` | Draw the frame this many times and return the last, for [temporal antialiasing](project-format.md#temporal-antialiasing), which builds up over frames |
| `path_trace` | object | | Path trace the 3D world instead of drawing it live: `samples` paths a pixel (1 to 4096, default 16) and `bounces` after the first surface (0 to 32, default 4) |
| `xr_view` | integer | | Draw what this view of the [XR](scene-format.md#xr) headset sees instead (`0` the left eye, `1` the right), at its render target size; points and the region are that image's pixels |

Needs: `read`, and `filesystem` with `path`. A HUD with a health bar at 75%:

```json
{"points": [[80, 30], [20, 14], [68, 14]]}
```

```json
{"colors":[[0.2,0.4,0.8,1],[0.502,0.584,0.753,1],[0.169,0.31,0.588,1]],"drawn":{"controls":3},"height":90,"width":160}
```

`width` and `height` are the image's, after `region` and `scale`. `drawn` counts what was drawn
(`sprites`, `tiles`, `particles`, `lights`, `controls`, `shapes`, 3D `meshes` and, of those,
`lods`: the meshes drawn at a coarser [LOD](scene-format.md#mesh-lods)), `clusters`, the
clusters [virtualized](virtualized-geometry.md) meshes were cut into and drawn, `culled`, the
clusters of those cuts the camera [culled](virtualized-geometry.md#culling), `occluded`, the 3D
meshes [occluders](scene-format.md#occlusion-culling) hid, `out_of_range`, those their
[`VisibilityRange3D`](scene-format.md#visibility-ranges-and-hlods) hid, `virtual_tiles`, the
[virtual texture](scene-format.md#runtime-virtual-textures) tiles terrains drew from, and with
[streaming](virtualized-geometry.md#streaming), `pages`, the cluster pages loaded, and
`pending_pages`, those the cuts asked for that haven't loaded yet, and `distortions`, the
[screen distortions](scene-format.md#screen-distortion) that bent the world's picture, leaving
out zeros. When the
project's `rendering.scaling` ([project-format.md](project-format.md#render-scale)) draws the
world at another size, `upscaler` names what scaled it and `render_size` is the world's size in
pixels, `[width, height]` (with `fsr2`, `fsr3` or a game's temporal upscaler, the 3D world's). `colors` are
`[r, g, b, a]` from 0 to 1, one per point, read from the whole window whatever `region` says.
Over MCP, `png` is sent as an image content block rather than as text. A point or region outside
the window is an error at its path, and so is a `path` that doesn't end in `.png`. In a dry-run
`batch`, `path` writes nothing. Captures keep TAA's, FSR 2's and FSR 3's history from one to the next,
as a running game's frames do, so a still world's edges smooth out over captures and a moved
mesh's history follows it.

`path_trace` renders a reference still of the 3D world, for comparing the live frame with the
light it only estimates. Each path meets the nearest triangle (every mesh at full detail, with
no occlusion culling), shades it with the same `Surface3D` and light code the live
frame draws with, adds each light it can see (shadows traced by ray for lights with shadows on),
then bounces off the surface as its roughness and metallic say, `bounces` times. A bounce that
meets nothing takes the `Environment3D`'s ambient light, or its sky's when meshes are lit by
the sky; with `bounces` 0 only the lights shine. Emission lights what is near it. The still is
post-processed as the live frame is, without TAA or FSR. The reply's `path_samples` says how
many paths each pixel holds: captures at the same size of a world that looks the same add their
samples up, so the noise fades call by call, and any change to the meshes, materials, lights,
camera, environment or `path_trace` starts over. Paths are traced on the CPU's threads, and the
pixels are the same on every machine and any number of threads. A running game traces the same
paths in its window on the GPU with `display.set`'s `path_trace`.
[examples/path-tracing](../../examples/path-tracing/) calls it.

### frame.summary

Says what the window shows now, as data instead of an image: what `frame.capture` would draw,
read thing by thing. Each sprite, tile map layer, `Emitter2D`, `GpuEmitter2D` and
control that shows is listed in drawing order, bottom first, with how much of it shows when not
all of it does, and what doesn't show is listed by why. Costs far fewer tokens than an image and needs no vision.
Nothing changes. [examples/frame-summary](../../examples/frame-summary/) calls it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of entity IDs | all | Only these entities in the lists |
| `region` | `[x, y, width, height]` | the whole window | Only this part of the window, in window pixels |
| `map` | `[columns, rows]`, each 1 to 160 | | Add a text picture of the window (or region) |
| `contrast` | boolean | `false` | Add how much each thing stands out from what is around it, and list those hard to see |
| `limit` | integer, 1 to 1000 | `100` | At most this many entries in each list |

Needs: `read`. A player half behind a bush, a coin past the right edge, a ghost faded out and a
pause button with focus:

```json
{"ids": ["player", "coin", "ghost", "pause"]}
```

```json
{"clear":["ghost"],"drawn":[{"id":"player","kind":"Sprite2D","rect":[82,136,16,24],"shown":0.54},{"focused":true,"id":"pause","kind":"Button","rect":[130,4,60,30],"text":"Pause"}],"offscreen":["coin"],"viewport":[320,180]}
```

With `"map": [40, 12]` over the whole frame, the reply adds:

```json
{"map":{"legend":{"P":"player","b":"bush","g":"ground","h":"health","p":"pause","s":"score"},
        "rows":["................pppppppp................",
                ".sssss..ss......pppppppp...hhhhhhhhhhhh.",
                "........................................",
                "...",
                "...........bbbbb........................",
                "..........Pbbbbbb.......................",
                "gggggggggggggggggggggggggggggggggggggggg"]}}
```

- `drawn` lists what shows: `id`, `kind` (`Sprite2D`, `TileLayer2D`, `Emitter2D`,
  `GpuEmitter2D`,
  `PopupList` for an open popup menu, named by the entity it belongs to, `Tooltip` for the
  tooltip shown, named by its control, or the control's type,
  such as `Label` or `Button`) and `rect`, its bounds in window pixels to a
  tenth, `[x, y, width, height]`, not cut to the window: a control's rect as
  [`ui.layout`](#uilayout) places it (only the part its clip leaves, inside a
  `ScrollBox` or a parent with `clip_children`), else the bounds of what it drew. `shown`,
  from 0.01 to 0.99, is the share of its pixels that show when not all of them do: the rest are
  outside the window (or region), under something drawn after it or cut off by a clip.
- What each shows: an `Flipbook2D`'s `animation` and `frame`, a sprite sheet's `frame`, a
  layer's `tiles` and an emitter's `particles` (how many drew), and a control's `text` as laid
  out (lines joined with `\n`, cut short with its ellipsis, only the characters
  `visible_characters` shows), a button's `draw_mode` when it isn't `"normal"`, a slider's or
  scroll bar's `value`, a scroll container's `scroll` and `focused`, and a popup menu's `items`
  (their texts), `focused_item` and `scroll`, and the tooltip's `text`.
- `layer` names the [`ScreenLayer`](scene-format.md#canvas-layers-and-parallax) a thing draws
  in, when it is in one. Things in layers under the world come first in `drawn`, those over it
  last. A repeating `Parallax2D`'s children are listed once, their `rect` round every copy.
- `covered` lists what is in the window but wholly under what was drawn after it, `offscreen`
  what drew only outside the window (left out with a `region`) and `clear` what drew no pixel
  that can be seen, such as a sprite whose `modulate` alpha is below 0.25. `clipped` lists
  controls cut off entirely by a clip, such as the rows a `ScrollBox` is scrolled past.
  Each is left out when empty.
- `problems` lists what can't draw as written, with the JSON Pointer of the field in the entity:
  a missing texture, material or tile set, a frame outside its sheet, and the mistakes
  [`ui.layout`](#uilayout) reports.
- `map` is `{"legend": {...}, "rows": [...]}`, like a `TileLayer2D`'s cells: each row is
  `columns` keys, each key what shows at the cell's center, `.` for nothing (the clear color).
  Keys are the start of each ID where that is free, one character while there are few enough
  things on the map, else two.
- With `contrast`, each entry in `drawn` has `contrast`: how much its edge stands out from what
  is around it, as [WCAG's contrast ratio](https://www.w3.org/TR/WCAG21/#dfn-contrast-ratio)
  of the two colors' lightness, from 1 (the same) to 21 (black on white), to a tenth. It is
  left out when nothing around the thing shows in the window, as for a background that fills
  it. `hard_to_see` lists those under 1.5: a dark sprite on a night sky, pale text on a pale
  panel. The frame is drawn for it as [`frame.capture`](#framecapture) draws it, lights and
  materials included, so it costs more. Along the thing's edge, each pixel where it makes at
  least three quarters of the color is compared with the nearest pixel across, down, left or
  right that it adds nothing to, past its smoothed edge, on the same grid as `shown`; the
  median of those is its contrast.
- `truncated` is `true` when `limit` left entries out.
- `camera`, when a [`Camera2D`](scene-format.md#2d-camera) is current, is `{"id": ..., "rect":
  [x, y, width, height]}`: the camera and the world rect the window shows through it, to a
  tenth. Rects in the other fields are in window pixels, as the camera draws them.

A thing's pixels are those where its alpha (its texture's there times its color's) is at least
0.25, and it shows at a pixel when at least a quarter of the pixel's color comes from it, as
blending mixes it under what was drawn after it: a sprite under a panel of alpha 0.6 still
shows, one under a panel of alpha 0.9 is covered. The map shows the last thing drawn that shows
at each cell's center. Materials and lights aren't run, so a sprite a material makes clear, or
one in the dark, still counts as showing. The part of each thing in the window (or region) is
read at every pixel up to 64 pixels across and down, and at evenly spaced pixels beyond, so
`shown` is exact for small things and close for large ones. A `region` outside the window is an error at its path, and so is an unknown ID, with the
closest one.

### canvas.convert

Turns points between window pixels and the world, through the current
[`Camera2D`](scene-format.md#2d-camera): where a click lands in the level, or where a thing in
the level shows in the window. With an `id`, uses the canvas that entity draws in instead: its
[`ScreenLayer`](scene-format.md#canvas-layers-and-parallax)'s, or the window itself for a
control in no layer. Nothing changes. [examples/canvas-layers](../../examples/canvas-layers/)
calls it.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `points` | array of `[x, y]`, 1 to 256 | required | The points to turn |
| `to` | `"world"` or `"screen"` | required | `"world"`: from window pixels into the canvas; `"screen"`: from the canvas into window pixels |
| `id` | entity ID | the world | Use the canvas this entity draws in |

Needs: `read`. A click in the middle of a 320x180 window and one on the ground, with the camera
over the level at x 440:

```json
{"points": [[160, 90], [100, 165]], "to": "world"}
```

```json
{"points":[[600,90],[540,165]]}
```

- `points` are in the same order, to four decimals. With no camera, the world's pixels are the
  window's.
- `layer` names the `ScreenLayer` whose canvas was used, when `id` draws in one.
- An unknown `id` is an error at `/id`, with the closest ID.

## Display

A game served with `slash-cli run --serve` (or reached through `slash-mcp --live`) also has these
four, for its displays, how it presents frames, how evenly they arrive and its debug overlay.
Other sessions have no window or loop, so they leave them out.
[examples/frame-pacing](../../examples/frame-pacing/) calls the first three.

### display.list

Lists the displays, primary first, with the game's V-Sync mode, frame cap, render scale, frame
generation and path tracing. A headless game has no displays.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `modes` | boolean | `false` | Also list each display's fullscreen modes (`width`, `height`, `refresh_rate`, `pixel_density`) |

Each display has its `id`, `name`, whether it is `primary` and whether the game's `window` is on
it, its `bounds` (`[x, y, width, height]` in screen coordinates), its UI `scale`, the current
mode's `refresh_rate` and `pixel_density`, and `refresh_rates`: every rate its fullscreen modes
offer, fastest first, for an options menu. A refresh rate of `0` means the system doesn't say.
`scaling` is the render scale's settings, as `rendering.scaling` in
[project-format.md](project-format.md#render-scale), with `in_effect`, the upscaler the game's last
frame used (`none` when the world drew at full size), and its `render_size`. `frame_generation`
says whether it is `enabled` (`rendering.frame_generation` in
[project-format.md](project-format.md#frame-generation)), whether the last frame showed a made
frame first (`in_effect`) and how many `frames` have been made; with a game's frame generator
named (`rendering.frame_generator`), its `generator` and `generated_frames`, and
`generator_in_effect`, the one the last frame used (`fsr3` where the game's doesn't run).
`path_trace` is
`null` while the game draws its world live, and while `display.set` has it path traced, its
`samples` and `bounces` with `path_samples`, the paths each pixel of the last frame held: `0` on
a device that doesn't trace rays (`slash-cli run` leaves `path_trace` out of games that can't).
Needs: `read`. On SDL's offscreen video driver, which has one display and reports no refresh
rate:

```json
{}
```

```json
{"displays":[{"bounds":[0,0,1024,768],"id":1,"name":"1","pixel_density":1.0,"primary":true,"refresh_rate":0.0,"refresh_rates":[],"scale":1.0,"window":true}],"frame_generation":{"enabled":false,"frames":0,"in_effect":false},"max_fps":120,"path_trace":null,"scaling":{"sharpness":0.2,"in_effect":"fsr","mode":"fsr","render_size":[512,384],"scale":0.5},"vsync":"mailbox"}
```

### display.set

Changes the V-Sync mode, the frame cap, the render scale, frame generation or path tracing from
the next frame, as a game's options menu would, and returns the settings in effect.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `vsync` | `"disabled"`, `"enabled"`, `"adaptive"` or `"mailbox"` | unchanged | How frames wait for the display; see [project-format.md](project-format.md) |
| `max_fps` | integer, 0 to 1000 | unchanged | Frames per second at most; `0` means no cap |
| `scaling` | object | unchanged | The render scale: any of `mode`, `scale`, `sharpness` and `upscaler`, as `rendering.scaling` in [project-format.md](project-format.md#render-scale); fields left out stay as they are |
| `frame_generation` | boolean | unchanged | Show a frame made between each two drawn ones, as `rendering.frame_generation` in [project-format.md](project-format.md#frame-generation) |
| `frame_generator` | string | unchanged | The game's frame generator that makes them, as `rendering.frame_generator`; `""` or `"fsr3"` for the engine's own |
| `generated_frames` | integer, 1 to 3 | unchanged | Frames the game's frame generator makes between each two drawn ones, as `rendering.generated_frames` |
| `path_trace` | object or `null` | unchanged | Path trace the 3D world in the game's window: `samples` paths a pixel each frame (1 to 4096, default 16) and `bounces` (0 to 32, default 4), fields left out staying as they are; `null` draws it live again |

The old names `vsync_mode` and `scaling.fsr_sharpness` still work ([renamed names](renamed-names.md#command-params)).

A mode the GPU or window lacks falls back to `enabled`, which every GPU has, and the result
shows the mode in effect. SDL's GPU API has no adaptive mode yet, so `adaptive` always falls back
on a window. Needs: `run`. It changes nothing in the world, so there is nothing to undo. Here
Mesa's software Vulkan on an offscreen window has no mode that skips V-Sync:

```json
{"vsync": "disabled", "max_fps": 0}
```

```json
{"frame_generation":{"enabled":false,"frames":0,"in_effect":false},"max_fps":0,"path_trace":null,"scaling":{"sharpness":0.2,"mode":"bilinear","scale":1.0},"vsync":"enabled"}
```

A scaling `mode` that isn't `bilinear`, `fsr`, `fsr2`, `fsr3`, `metalfx_spatial` or
`metalfx_temporal` is an error at `/scaling/mode`, and an `upscaler` the game hasn't added is a `-32001`
error at `/scaling/upscaler` that lists the ones it has. Either way nothing changes.

`path_trace` turns the game's frames into the progressive still `frame.capture`'s `path_trace`
makes, traced on the GPU: each frame adds `samples` paths a pixel to the frames before it while
the world looks the same, so a person watching the window, or an agent reading `path_samples`,
sees the noise fade, and anything that moves starts it over. Devices that trace rays
(`RenderDevice::ray_tracing`: Vulkan where the GPU has ray queries, Metal where it supports ray
tracing, Direct3D 12 where it has DXR 1.1) trace the paths with the
same code and random numbers as the software device, so the still matches `frame.capture`'s to a
level or two; elsewhere the window keeps drawing the live frame and `path_samples` stays `0`. A
game whose frames can't be path traced refuses it at `/path_trace`.
[examples/render-scale](../../examples/render-scale/) changes the render scale while the game
runs.

### perf.stats

How long the world's ticks and systems took over the last 120 ticks, in milliseconds, the slowest
systems first, and with `memory`, what each part of the engine holds in memory. In a running game
it also reports frame pacing over the last 120 frames, with the settings that shape it, and the
renderer's GPU textures. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `top` | integer | `10` | How many of the slowest systems to list, by average time, and of each memory part's items, by bytes; `0` for none |
| `memory` | boolean | `false` | Also report memory in bytes: the process's and each part of the engine's |

```json
{"top": 3}
```

In any session:

```json
{"systems":[{"avg":0.412,"max":0.951,"name":"physics2d","stage":4},{"avg":0.088,"max":0.204,"name":"cpu_particles_2d","stage":8},{"avg":0.031,"max":0.07,"name":"gui","stage":1}],"tick_ms":{"avg":0.598,"max":1.302}}
```

In a running game (`slash-cli run --serve`):

```json
{"catch_up_frames":0,"fps":120.0,"frame_generation":{"enabled":false,"frames":0,"in_effect":false},"frame_ms":{"avg":8.33,"max":8.67,"min":7.99},"frames":932,"max_fps":120,"renderer":"vulkan","scaling":{"sharpness":0.2,"in_effect":"none","mode":"bilinear","scale":1.0},"systems":[{"avg":0.412,"max":0.951,"name":"physics2d","stage":4}],"tick_hz":60.0,"tick_ms":{"avg":0.598,"max":1.302},"ticks":465,"vsync":"mailbox"}
```

`tick_ms` is how long `World::step` took, systems and all. A system's times are its own run with
the events and deferred calls it left; threaded systems in the same `stage` run at once, so their
times can add up to more than the tick's. Times are real time, so they vary from run to run and
machine to machine, and a system that hasn't run yet reports zeros. For a timeline of every
thread, build with the `tracy` preset and connect the Tracy profiler
([Profiling](profiling.md)).

With `memory`:

```json
{"memory": true, "top": 2}
```

```json
{"memory":{"parts":[{"bytes":3528000,"counts":{"buses":1,"players":2,"streams":2},"items":[{"bytes":3528000,"count":441000,"name":"history Master"}],"name":"audio"},{"bytes":1210552,"counts":{"assets":3},"items":[{"bytes":1048624,"count":1,"name":"texture"},{"bytes":161880,"count":2,"name":"sound"}],"name":"assets"},{"bytes":95232,"counts":{"components":1242,"types":9},"items":[{"bytes":41984,"count":600,"name":"Transform2D"},{"bytes":24576,"count":600,"name":"Sprite2D"}],"name":"components"},{"bytes":30912,"counts":{"bodies":12,"contacts":4,"joints":0,"shapes":14},"name":"physics2d"},{"bytes":8448,"counts":{"entities":601,"events":2,"prefabs":0},"name":"world"},{"bytes":0,"counts":{"emitters":0,"particles":0,"slots":0},"name":"cpu_particles_2d"}],"process":{"peak":96468992,"resident":94371840}},"systems":[{"avg":0.412,"max":0.951,"name":"physics2d","stage":4},{"avg":0.031,"max":0.07,"name":"gui","stage":1}],"tick_ms":{"avg":0.598,"max":1.302}}
```

`process` is the operating system's count of the process's memory in RAM (`resident`) and the
most it has been (`peak`): the resident set on macOS, Linux and Android, the working set on
Windows and the WebAssembly heap on the web. `parts` are the engine's own, the largest first,
each with its `bytes`, what it holds (`counts`) and, where it says, what the bytes are made of
(`items`, the largest first). Bytes are counted from the containers' capacities, so they are close
to what the allocator handed out but not exactly it, and they vary by platform.

| Part | Holds |
| --- | --- |
| `world` | Entity IDs, the event queues and the prefabs instances share |
| `components` | Each component type's storage and what its fields hold on the heap, one item per type |
| `assets` | Loaded assets (see `asset.list`'s `bytes`), one item per type |
| `physics2d` | What Box2D allocated, and its bodies, shapes, contacts and joints |
| `audio` | Each bus's last ten seconds for `audio.capture` (an item per bus) and the mixing buffers |
| `cpu_particles_2d`, `cpu_particles_3d`, `gpu_particles_2d`, `gpu_particles_3d` | Each emitter's particles, or the steps GPU particles replay |
| `text` | The glyph atlas pages text draws from |
| `csg` | The meshes CSG roots keep (`meshes`) and their `triangles` |
| `gridmap` | The octant meshes and shapes `BlockMap3D`s keep (`gridmaps`, `octants`, `cells` and `triangles`) |
| `terrain` | The heights and range maps `Terrain3D`s keep (`terrains` and `cells`) |
| `model_collision` | The collision shapes kept for models that collide (`models` and `shapes`) |

A part that grows from one report to the next while the game keeps doing the same thing is the
place to look for a leak, and its items name what grew
([examples/memory-report](../../examples/memory-report/)). Parts keep memory they have grown
into, as EnTT keeps a storage's pages and a vector its capacity, so bytes don't fall back when
things go. Modules and games add parts with `World::add_memory_source`. In a running game,
`memory.gpu` adds the renderer's textures (`textures`, and the `bytes` their texels take).

`frame_ms` is the time from one frame's start to the next: a `max` far above `avg` is a hitch.
`catch_up_frames` counts, since the game started, frames that ran more than one fixed tick
because the frame before was late. `frames` and `ticks` also count from the start, and
`renderer` names the render device (`null` when nothing is drawn). A headless game runs one tick
per frame and never waits, so its frame times only show how long its ticks take.

On a device that builds its frames as a graph of passes (the GPU and WebGPU devices, for their
post-processing, SSAO, SSR and subsurface scattering passes), `frame_graph` says what the last frame's graph did: the `passes` it ran and those
it left out (`culled`, as nothing kept read what they wrote), the device passes they were
recorded in (`groups`; compute passes next to each other that touch nothing another writes share
one), and its transient textures' bytes, each alone (`transient_bytes`) and as allocated
(`allocated_bytes`), since textures whose uses don't overlap share one:

```json
{"frame_graph":{"allocated_bytes":12902400,"culled":0,"groups":9,"passes":9,"transient_bytes":19353600}}
```

### debug.overlay

Shows or hides the debug panel of a game run with `slash-cli run`, and the collision shapes it
draws, for the person watching the window. The panel shows the frame rate and frame time, the
tick and whether the game plays, the entity count and what the last frame drew, and the mouse's
position with the IDs of the bodies and areas whose shapes are under it. Its Pause, Step and
Shapes buttons run `pause`, `play` and `step` through the session, as an agent would, and toggle
the shapes. F3 shows and hides it too, and `--debug-overlay` and `--debug-collisions` turn it and
the shapes on from the start ([cli.md](cli.md)). An agent sees the same shapes with
`frame.capture`'s `collisions`. [examples/debug-overlay](../../examples/debug-overlay/) uses
both.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `visible` | boolean | unchanged | Show the panel |
| `collisions` | boolean | unchanged | Draw the collision shapes, whether or not the panel shows |

Needs: `read`; it changes nothing in the world, and a recording leaves it out.

```json
{"collisions": true}
```

```json
{"collisions":true,"visible":false}
```

## Editor

The [editor](editor.md) (`slash-cli edit`) adds these to its session, so an agent connected to it
(`--serve`, `slash-mcp --live`) sees and drives the editor a person is using. Headless Mode has no
editor and none of them but `editor.open`. Each returns what `editor.state` returns, except
`editor.open`, `editor.pick` and `editor.camera`.

### editor.open

Opens the editor on this session for the person at the machine, as `slash-cli edit --attach`
does ([from Headless Mode](editor.md#from-headless-mode-any-time)): it shows the world as it is
now and follows the agent's commands as they land, and the person's edits come into this session
as the `editor` client's, in the journal. Headless Mode's hosts have it: `slash-mcp` (a core
tool), `slash-cli rpc`, `serve` and `run --serve`. A second call while the window is open opens
no other. The window is a program of its own, which stays open after the host ends. Fails with
`-32602` when the session has no [watch server](watching-agents.md#watch-servers)
(`project.json`'s `work.serve` off), and with `-32603` when `slash-cli` can't be started
(`SLASH_CLI` names another one). No params. Needs: `read`, `build`.

```json
{"already_open":false,"session":"20261207-120000-claude-code"}
```

### editor.state

What the editor shows: `mode` (`edit` or `play`), whether the game is `playing` (false while
paused in play mode), the `selection` (the first is the one the inspector shows), the
`viewport`'s position and size in window pixels, how many `entities` the scene panel lists, the
viewport's `tool`, the editor `camera` while it is active (as `editor.camera` returns it, without
`active`), the `inspector`'s fields by component, each as the text it shows, and the `console`'s
last line, the `code` panel's (whether it is `shown`, its file's `path`, whether it is `dirty` with
unsaved changes, and the last check's `errors` and `warnings`), the `prompt` panel's: whether a
prompt is `running` and its `last` line, the `palette`'s while it is open (its `query`, how many
`matches` it lists, the `command` picked, and the last run's `result` or `error`), and the
`assets` tab's while it shows or an asset waits to be placed (whether it is `shown`, how many
assets it has `listed` and the `armed` one's ID). `camera`, `inspector`, `console`, `code`,
`prompt`, `palette` and `assets` are left out while empty. No params. Needs: `read`.

```json
{"console":"{\"id\":\"crate\"}","entities":2,"inspector":{"Transform2D":{"children":"[]","position":"[64.0,32.0]","rotation":"0.0","scale":"[1.0,1.0]","skew":"0.0","top_level":"false"}},"mode":"edit","playing":false,"selection":["crate"],"tool":"select","viewport":{"position":[240.0,40.0],"size":[680.0,500.0]}}
```

### editor.select

Selects entities, as clicking them in the scene panel does. An ID no entity has fails with
`-32001` and its JSON Pointer, selecting nothing new.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `ids` | array of strings | required | The entities to select, the first in the inspector; `[]` selects none |

Needs: `read`; it changes nothing in the world.

```json
{"ids": ["crate"]}
```

### editor.tool

Picks the viewport's tool, as its toolbar and the Q, W, E and R keys do: what a press in the
viewport does in edit mode.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `tool` | string | required | `select`; or `move`, `rotate` or `scale`, which also draw handles on the selection to drag |

Needs: `read`; it changes nothing in the world.

### editor.pick

The entity the viewport shows at a point, as a click there selects it: the 2D item drawn last
that covers the point (sprites, tiles, polygons, particles and controls, by their triangles), else
the nearest 3D entity whose shapes cover it on the screen, else an entity whose origin is within
6 pixels. Entities with no ID take no part. It reads the last frame the editor drew, so it fails
with `-32002` before one is drawn, as in `slash-cli edit --headless`. Returns `{"id": ...}`, with
`null` for nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `at` | [x, y] | required | A point of the viewport in its pixels, from its top left (`editor.state`'s `viewport.size`) |
| `select` | bool | false | Also select what is there, or nothing when nothing is |

Needs: `read`; it changes nothing in the world.

```json
{"at": [200, 90], "select": true}
```

```json
{"id":"crate"}
```

### editor.camera

Reads or moves the editor camera, which shows the world in edit mode in place of the game's
cameras once it is moved, until it is reset: the 2D world centered on a point at a zoom, and the
3D world from an orbit round a target. Setting any field, or `focus`, makes it active, starting
from where the game's cameras showed the last frame. With no params it reads it. Returns the
camera: `active`, `center`, `zoom`, `target`, `yaw`, `pitch` and `distance`. A `focus` ID no
entity has fails with `-32001`. Play shows the game's cameras; Stop goes back to the editor's.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `center` | [x, y] | | The 2D world's point at the viewport's middle |
| `zoom` | number | | Viewport pixels per 2D world pixel, 0.01 to 100 |
| `target` | [x, y, z] | | The 3D point the view orbits and looks at |
| `yaw` | number | | Radians round y; 0 looks along -z |
| `pitch` | number | | Radians above level, looking down when positive, up to ±1.55 |
| `distance` | number | | Meters from the target |
| `focus` | string | | An entity's ID: centers both views on its origin, as the F key does |
| `reset` | bool | false | Back to the game's own cameras, as the Game view button does |

Needs: `read`; it changes nothing in the world.

```json
{"center": [0, 0], "zoom": 2}
```

```json
{"active":true,"center":[0.0,0.0],"distance":10.0,"pitch":0.45,"target":[0.0,0.0,0.0],"yaw":0.6,"zoom":2.0}
```

### editor.prompt

Sends a prompt from the editor's prompt panel, as the person would: the model
`providers.json`'s `assistant` role names edits the world with the engine's commands until it
replies, and what it changed is then one undo step ([prompts](editor.md#prompts)). It runs in the
background; `editor.state`'s `prompt` says whether it is still `running`, and its `last` line.
Fails with `-32002` while a prompt runs, while the game plays and with no model; an image it
can't send fails with `-32001` and the image's JSON Pointer.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string | required | What to change; `@path.png` in it sends that project image too |
| `images` | array of strings | `[]` | Project images to send: `.png`, `.jpg`, `.gif` or `.webp` |
| `view` | bool | false | Also send a picture of the viewport as the next frame draws it; ignored in Headless Mode |

Needs: `read`, `edit`, `filesystem`, `network`.

```json
{"text": "Put a lamp beside this crate", "view": true}
```

### editor.code

Opens a C++ file in the editor's code panel, which shows in the viewport's place, or shows or
hides the panel, as its Code button and file list do ([code](editor.md#code)). A file
[`code.read`](#coderead) can't read fails with `-32001` and `/path`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | | A file to open, as `code.list` names it; opening shows the panel |
| `discard` | bool | false | Open `path` even though the open file has unsaved changes, dropping them; without it that fails |
| `shown` | bool | | Show the code panel, or the game again |

Needs: `read`.

### editor.place

Places a library asset as the editor's Assets tab does ([assets](editor.md#assets)): copies it
into the project's `assets` folder with [`asset.use`](#assetuse), named from its description and
ID, and for an image makes an entity with a `Sprite2D` of it at that point of the 2D world, for a
model one with a `Model3D` of it on the ground (`y = 0`) under the point. The copy and the entity
are one undo step, and the entity is selected. Fails with `-32002` while the game plays, while a
prompt runs, or when the library has no such asset.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The asset, or the start of its ID |
| `at` | number[2] | the viewport's middle | Where, in the viewport's pixels from its top left |

Needs: `read`, `edit`, `filesystem`.

```json
{"id": "19b7f428", "at": [120, 80]}
```

```json
{"editor":{"entities":3,"mode":"edit","playing":false,"selection":["entity_3"],"tool":"select","viewport":{"position":[240.0,40.0],"size":[680.0,500.0]}},"entity":"entity_3","path":"assets/red-heart-icon-19b7f4.png"}
```

### editor.play

Plays the game from the world as it is, as the Play button does: it takes the snapshot
`editor.play` and runs `play`. Fails with `-32002` while already playing. No params. Needs:
`run`.

### editor.stop

Stops the game, as the Stop button does: it pauses and puts the world back as it was when it
started playing (`world.restore` of `editor.play`), as one undo step. Fails with `-32002` in edit
mode. No params. Needs: `run`, `edit`.

## Import

### project.import

Converts a Godot 4, Unity or Unreal Engine 5 project, in a folder inside this project, into this
project, as [`slash-cli import`](cli.md#import) does. A Godot project's scenes become `.scene.json` files
beside the originals, its `SpriteFrames` `.frames.json` files, each `Animator`'s
animation libraries a `.anim.json` file, its tile sets `.tileset.json` files, its themes
`.theme.json` files, its bus layouts `.bus_layout.json` files and its settings and input map
`project.json`. A Unity project's scenes and prefabs become `.scene.json` files beside the
originals (prefabs that scenes instance), its sprites, tile maps, animation, cameras, 2D physics,
joints, 2D lights, shadow casters and sounds components measured in pixels, its uGUI and
TextMesh Pro UI controls, the sprites its tile maps show a `.tileset.json` file, each Animator
controller a `.anim.json` file, its audio mixers a `.bus_layout.json` file,
and its player, time, physics and input settings `project.json`. Textures, sounds and fonts are used
where they are. Each script, and each Animator controller's state machine, becomes a storyboard task to port
it to C++, and each GDScript and C# file a C++ skeleton in the gameplay sources
([Godot](godot-import.md#scripts), [Unity](unity-import.md#scripts)) whose component the scenes
fill in; in a session with a
gameplay host, as slash-cli's and slash-mcp's have, those components are stand-ins that keep
their values until the code is built. A game exported with Godot 4, its `.pck` file or its executable with the pack inside,
is first unpacked back into the Godot project it was made from, then converted the same way, and
so is a game built with Unity, whose project AssetRipper rebuilds
([Unity builds](unity-import.md#unity-builds)). An Unreal project's levels become `.scene.json`
files beside the `.umap` files, read through the project's own Unreal Editor, which runs in the
background and exports them, with its static meshes as `.glb` files and its sounds as WAV files
([unreal-import.md](unreal-import.md#how-it-reads-the-project)); each Blueprint and C++ class
becomes a storyboard task, and each C++ class a C++ skeleton. [godot-import.md](godot-import.md),
[unity-import.md](unity-import.md) and [unreal-import.md](unreal-import.md) say what converts to
what. Registered by `slash-cli` and
`slash-mcp`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `source` | string | required | The folder holding the Godot project's `project.godot`, the Unity project's `Assets/` and `ProjectSettings/`, or the Unreal project's `.uproject` file (or that file); a game exported with Godot 4: its `.pck` file or executable; or a game built with Unity: its folder, executable, `.app`, `.apk` or `.ipa` file or web build |
| `unpack_to` | string | | For an exported or built game, a folder of this project to write the Godot or Unity project unpacked from it to; the import then uses its assets there. Left out, only the assets come along, under the paths they had in the game |
| `dry_run` | boolean | `false` | Return the report and the files it would write; write nothing |

Needs: `read`, `filesystem`, and `build` for a Unity build or an Unreal project, since
AssetRipper and Unreal's editor run as programs of their own; a game served with
`slash-cli run --serve` refuses both. The Unreal Editor is `SLASH_UNREAL_EDITOR`, else one the
Epic Games Launcher installed. It writes files and changes no scene, so there is nothing to undo;
importing again rewrites the converted files, keeps each task's status and leaves skeletons
that exist as they are. The result counts what converted, lists each script's task (and, for a
skeleton, its `code` file and `component`; `module` is the game module it wrote, if any), and
lists what didn't convert, once per kind with how
many, the first place it was seen, up to eight other places it was seen (`also`) and why. The full report, with the values scripts need, is
written to `import/godot.json`, `import/unity.json` or `import/unreal.json`. The settings it writes to `project.json`
(the window, physics, input and audio) apply to the session at the next command.

From [examples/import-godot](../../examples/import-godot/):

```json
{"source": "godot"}
```

```json
{"converted":{"animation_libraries":1,"animation_trees":0,"assets":8,"audio_streams":2,"bus_layouts":1,"input_actions":3,"mesh_libraries":0,"navigation_meshes":0,"procedural_textures":0,"process_materials":0,"scenes":2,"sprite_frames":2,"themes":1,"tile_sets":1},"engine":"godot","files":18,"main_scene":"godot/main.scene.json","module":"src/game.cpp","project":"Coin Run","report":"import/godot.json","scripts":[{"code":"src/imported/game_state.cpp","component":"GameState","entities":0,"script":"godot/game_state.gd","task":"task/port-game-state"},{"code":"src/imported/main.cpp","component":"Main","entities":1,"script":"godot/main.gd","task":"task/port-main"},{"code":"src/imported/player.cpp","component":"Player","entities":2,"script":"godot/player.gd","task":"task/port-player"}],"unsupported":[{"count":1,"what":"autoload","where":"project.godot: GameState","why":"autoloads are gameplay code; see the storyboard task"},{"count":1,"what":"file type .svg","where":"icon.svg","why":"textures are PNG, JPEG or BMP files; save it as PNG"},{"count":1,"what":"node type Timer","where":"main.tscn: Timer","why":"timers are gameplay code: count the ticks in a C++ system"}]}
```

From [examples/import-unity](../../examples/import-unity/), where `pixels_per_unit` is the
scale Unity's units convert at:

```json
{"source": "unity"}
```

```json
{"converted":{"animation_libraries":1,"assets":9,"bus_layouts":1,"input_actions":12,"prefabs":3,"scenes":1,"tile_sets":1},"engine":"unity","files":18,"main_scene":"unity/Assets/Scenes/Pond.scene.json","module":"src/game.cpp","pixels_per_unit":32.0,"project":"Pond Hop","report":"import/unity.json","scripts":[{"code":"src/imported/camera_follow.cpp","component":"CameraFollow","entities":1,"script":"unity/Assets/Scripts/CameraFollow.cs","task":"task/port-camera-follow"},{"code":"src/imported/coin.cpp","component":"Coin","entities":6,"script":"unity/Assets/Scripts/Coin.cs","task":"task/port-coin"},{"code":"src/imported/frog.cpp","component":"Frog","entities":2,"script":"unity/Assets/Scripts/Frog.cs","task":"task/port-frog"},{"code":"src/imported/hud.cpp","component":"Hud","entities":1,"script":"unity/Assets/Scripts/Hud.cs","task":"task/port-hud"}],"unity_version":"2022.3.20f1","unsupported":[{"count":1,"what":"component EventSystem","where":"Assets/Scenes/Pond.unity: EventSystem","why":"not needed: SlashEngine's gui system sends input to controls itself"},{"count":1,"what":"component StandaloneInputModule","where":"Assets/Scenes/Pond.unity: EventSystem","why":"not needed: SlashEngine's gui system sends input to controls itself"},{"count":1,"what":"exposed mixer parameters","where":"Assets/Audio/Pond.mixer","why":"MusicVolume: scripts that set them set buses with audio.set_bus or gameplay code instead"},{"count":1,"what":"inactive object","where":"Assets/Scenes/Pond.unity: Coin (2)","why":"converted hidden, with its shapes disabled; there is no inactive state, so its other components still run"},{"count":1,"what":"input axis Mouse X","where":"ProjectSettings/InputManager.asset","why":"mouse movement axes: read the mouse's motion in code"},{"count":1,"what":"input binding","where":"Assets/Input/Controls.inputactions: Player/Croak","why":"\"<XRController>/trigger\": XRController bindings"},{"count":1,"what":"input interaction","where":"Assets/Input/Controls.inputactions: Player/Croak","why":"Hold: gameplay code times holds and taps"}]}
```

From [examples/import-unreal](../../examples/import-unreal/), where `log` is the editor's log
and `tasks` the task of each Blueprint and C++ class:

```json
{"source": "unreal"}
```

```json
{"classes":[{"class":"ACoinPickup","code":"src/imported/coin_pickup.cpp","component":"CoinPickup","entities":2,"header":"unreal/Source/CrateRun/CoinPickup.h","task":"task/port-coin-pickup"}],"converted":{"animation_trees":1,"animations":2,"blueprints":5,"classes":1,"input_actions":10,"landscapes":1,"material_variants":1,"meshes":4,"scenes":1,"sounds":1},"engine":"unreal","engine_version":"5.4.4-35576357+++UE5+Release-5.4","files":21,"log":".slash/import/unreal/unreal.log","main_scene":"unreal/Content/Maps/Main.scene.json","module":"src/game.cpp","project":"Crate Run","report":"import/unreal.json","tasks":[{"source":"unreal/Content/Blueprints/BP_Coin.uasset","task":"task/port-bp-coin"},{"source":"unreal/Content/Blueprints/BP_CrateRunMode.uasset","task":"task/port-bp-crate-run-mode"},{"source":"unreal/Content/Blueprints/BP_Hero.uasset","task":"task/port-bp-hero"},{"source":"unreal/Content/Characters/ABP_Guard.uasset","task":"task/port-abp-guard"},{"source":"unreal/Content/UI/WBP_Hud.uasset","task":"task/port-wbp-hud"},{"source":"unreal/Source/CrateRun/CoinPickup.h","task":"task/port-coin-pickup"}],"unsupported":[{"count":1,"what":"Animation Blueprint","where":"/Game/Maps/Main: Guard","why":"its graph doesn't convert: an AnimationGraph plays its sequences as a state machine's states with no transitions, which its task adds"},{"count":1,"what":"landscape material","where":"/Game/Maps/Main: Hills","why":"an Terrain3D shades as Terrain3D's Classic4 shader; give it textures"},{"count":1,"what":"static light","where":"/Game/Maps/Main: Lamp","why":"baked in Unreal; it lights the scene as it runs here, or bake it into a BakedLighting3D"}]}
```

(`unsupported` shortened here.) For an exported game, `unpacked` says what came back out of it: the pack's format and the
Godot version that exported it, whether it was inside an executable, the folder `unpack_to`
wrote, counts of scenes, resources, scripts (`scripts_from_tokens` of them from binary tokens),
textures, sounds and fonts, `renamed` for files that came back under another extension, and its
own `unsupported`. From [examples/unpack-godot](../../examples/unpack-godot/):

```json
{"source": "shipped/jumper.pck", "unpack_to": "godot"}
```

```json
{"converted":{"animation_libraries":0,"animation_trees":0,"assets":2,"audio_streams":0,"bus_layouts":0,"input_actions":1,"mesh_libraries":0,"navigation_meshes":0,"procedural_textures":0,"process_materials":0,"scenes":1,"sprite_frames":0,"themes":0,"tile_sets":0},"engine":"godot","files":15,"main_scene":"godot/main.scene.json","module":"src/game.cpp","project":"Jumper","report":"import/godot.json","scripts":[{"code":"src/imported/player.cpp","component":"Player","entities":1,"script":"godot/player.gd","task":"task/port-player"}],"unpacked":{"files":8,"folder":"godot","fonts":0,"pack":{"embedded":false,"files":10,"format":3,"godot":"4.5.0"},"resources":0,"scenes":1,"scripts":1,"scripts_from_tokens":1,"sounds":1,"textures":1,"unsupported":[]},"unsupported":[]}
```

For a Unity build, `unpacked` names the build's `platform`, scripting `backend` and `unity`
version, AssetRipper's version, the folder `unpack_to` wrote, counts of scenes, prefabs, scripts,
`package_scripts` and files, the `log` of AssetRipper's run and its own `unsupported`. From
[examples/unpack-unity](../../examples/unpack-unity/):

```json
{"source": "shipped/Hopper", "unpack_to": "unity"}
```

```json
{"converted":{"animation_libraries":0,"assets":1,"bus_layouts":0,"input_actions":0,"prefabs":0,"scenes":1,"tile_sets":0},"engine":"unity","files":20,"main_scene":"unity/Assets/Scenes/Main.scene.json","module":"src/game.cpp","pixels_per_unit":16.0,"project":"Hopper","report":"import/unity.json","scripts":[{"code":"src/imported/hopper.cpp","component":"Hopper","entities":1,"script":"unity/Assets/Scripts/Assembly-CSharp/Hopper.cs","task":"task/port-hopper"}],"unity_version":"2022.3.20f1","unpacked":{"assetripper":"2.0.0","build":{"backend":"il2cpp","platform":"linux","unity":"2022.3.20f1"},"files":5,"folder":"unity","log":".slash/import/unity/assetripper.log","package_scripts":4,"prefabs":0,"scenes":1,"scripts":1,"unsupported":[{"count":1,"what":"script without its code","where":"Assets/Scripts/Assembly-CSharp/Hopper.cs","why":"the build's code couldn't be read back (IL2CPP builds keep it compiled), so only the script's name and the objects using it came back"}]},"unsupported":[{"count":1,"what":"component EventSystem","where":"Assets/Scenes/Main.unity: EventSystem","why":"not needed: SlashEngine's gui system sends input to controls itself"},{"count":1,"what":"component StandaloneInputModule","where":"Assets/Scenes/Main.unity: EventSystem","why":"not needed: SlashEngine's gui system sends input to controls itself"}]}
```

With `dry_run`, `files` lists the paths it would write instead of counting them (a Unity build
is still unpacked into `.slash/import/unity/`). A missing folder fails with `-32001`; a folder
that is neither a Godot nor a Unity project, a Godot 3 project or a project from before Unity
2018.3, and a file that holds no Godot 4 pack, with `-32002`; a pack whose file list is encrypted
with the game's own key, a Unity build with encrypted bundles, a Unity build in a session without
`build` (`data.capability` is `"build"`) or in a running game, and a path outside the project,
with `-32003`; AssetRipper failing to start or to rebuild the project, with `-32004` and the end
of its output. An Unreal project with no Unreal Editor to export it fails with `-32001`, and an
editor that doesn't run or writes no export (the export script failing, or its plugins missing)
with `-32004` and the script's error or the end of the editor's log; an Unreal project in a
session without `build`, or in a running game, with `-32003`. `data.path` is `/source`, or `/unpack_to` for an `unpack_to` outside the project.

## Export

### data.list

Capabilities: `network`, `build`. Lists pinned datasets from `cmake/data.json`, whether each is
installed in `SLASH_DATA_DIR` (default `~/.slash/data`), and whether `stand_in` mode is active.

### data.install

Capabilities: `network`, `build`. Downloads, verifies (archive and license SHA-256), and installs
pinned datasets. Pass `packages: ["face"]` (or omit `packages`) to install all face datasets, or
name specific packages; `force: true` reinstalls already-present packages.

### export.run

Builds the project with an export preset, as [`slash-cli export`](cli.md#export) does, and
returns the same result. Registered by `slash-cli` and `slash-mcp`; a game served with
`slash-cli run --serve` leaves it out, because an export would stall its loop.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `preset` | string | required | A preset from `export_presets.json`, or a platform (`macos`, `windows`, `linux`, `web`, `android`, `ios`) for its defaults |
| `debug` | boolean | `false` | Debug build instead of Release |
| `test` | boolean | `false` | Run the exported game headless afterwards, where this machine can |

Needs: `filesystem`, `build`. It changes no scene, so there is nothing to undo.

```json
{"preset": "linux", "test": true}
```

```json
{"bytes":5335403,"executable":"build/export/linux/mygame","icon":"default","linux":{"arch":"x86_64"},"log":".slash/export/linux/export.log","output":"build/export/linux","platform":"linux","preset":"linux","seconds":66.6,"test":{"entities":0,"passed":true,"ticks":60}}
```

A bad preset name fails with `-32002` before anything is built; any other failure, including a
failed headless test, fails with `-32004`. Either way `data` carries the export's error details:
the failed `step`, the validation `errors` or the end of the build log in `tail`, and the `log`
path.

```json
{"code":-32002,"data":{"step":"options"},"message":"no preset or platform called \"macso\"; did you mean \"macos\"?"}
```

### publish.run

Plans or uploads a game's exports to a store, as [`slash-cli publish`](cli.md#publish) does, and
returns the same result: itch.io through butler, Steam through steamcmd, the Epic Games Store
through BuildPatchTool, GOG through its Pipeline Builder. Registered next to
`export.run`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `store` | string | required | `itch`, `steam`, `epic` or `gog` |
| `presets` | array of strings | `stores.itch.channels`, else every preset but iOS ones; `stores.steam.depots`; `stores.epic.artifacts`; `stores.gog.presets`, else every Windows and macOS preset | Presets, or platforms for their defaults, to publish |
| `upload` | boolean | `false` | Export and upload the builds. Players can see an upload, so ask the user first. `false` returns the plan |
| `build` | boolean | `true` | Export each preset before uploading it; `false` uploads what an earlier export left |
| `version` | string | `project.json`'s | The version the store shows |

Needs: `read`, `filesystem`; an upload also needs `build` and `network`. It changes no scene, so
there is nothing to undo. Credentials come from the environment (`BUTLER_API_KEY`,
`STEAM_USERNAME`, `EPIC_CLIENT_ID` and `EPIC_CLIENT_SECRET`, `GOG_USERNAME` and
`GOG_PASSWORD`), never from params or files.

```json
{"store": "itch", "presets": ["windows"]}
```

```json
{"build":true,"builds":[{"channel":"windows","command":["butler","push","build/export/windows","player/star-courier:windows","--userversion","1.4.0","--if-changed"],"output":"build/export/windows","platform":"windows","preset":"windows","target":"player/star-courier:windows"}],"needs":["butler on PATH or in SLASH_BUTLER_PATH","BUTLER_API_KEY"],"project":"player/star-courier","store":"itch","upload":false,"version":"1.4.0"}
```

For Steam, the plan is one app build for every depot: each build's `depot`, the `script` an upload
writes (`path` and `text`) and the steamcmd `command` that runs it.

```json
{"store": "steam", "presets": ["windows"], "version": "1.4.1-beta"}
```

```json
{"app":"1234560","branch":"beta","build":true,"builds":[{"depot":"1234562","output":"build/export/windows","platform":"windows","preset":"windows"}],"command":["steamcmd","+login","$STEAM_USERNAME","+run_app_build",".slash/publish/steam/app_build_1234560.vdf","+quit"],"needs":["steamcmd on PATH or in SLASH_STEAMCMD_PATH","STEAM_USERNAME"],"script":{"path":".slash/publish/steam/app_build_1234560.vdf","text":"\"AppBuild\"\n{\n\t\"AppID\" \"1234560\"\n\t\"Desc\" \"1.4.1-beta\"\n\t\"ContentRoot\" \"../../../\"\n\t\"BuildOutput\" \"output/\"\n\t\"SetLive\" \"beta\"\n\t\"Depots\"\n\t{\n\t\t\"1234562\"\n\t\t{\n\t\t\t\"FileMapping\"\n\t\t\t{\n\t\t\t\t\"LocalPath\" \"build/export/windows/*\"\n\t\t\t\t\"DepotPath\" \".\"\n\t\t\t\t\"recursive\" \"1\"\n\t\t\t}\n\t\t}\n\t}\n}\n"},"store":"steam","upload":false,"version":"1.4.1-beta"}
```

For the Epic Games Store, each build has its `artifact`, the `build_version` it goes up as (the
version and its platform), the `app_launch` program and its BuildPatchTool `commands`: the upload,
then the label when `stores.epic.label` is set.

```json
{"store": "epic", "presets": ["windows"], "version": "1.4.1"}
```

```json
{"build":true,"builds":[{"app_launch":"StarCourier.exe","artifact":"4a7d1c0e9b2f4e6a8c3d5b1f7e9a2c4d","build_version":"1.4.1-Windows","commands":[["BuildPatchTool","-OrganizationId=o-7rq2xk9mzw3c","-ProductId=b81e5f3a0c6d4792a1e8f4b7c2d9e605","-ArtifactId=4a7d1c0e9b2f4e6a8c3d5b1f7e9a2c4d","-ClientId=$EPIC_CLIENT_ID","-ClientSecretEnvVar=EPIC_CLIENT_SECRET","-mode=UploadBinary","-BuildRoot=build/export/windows","-CloudDir=.slash/publish/epic/cloud","-BuildVersion=1.4.1-Windows","-AppLaunch=StarCourier.exe","-AppArgs="],["BuildPatchTool","-OrganizationId=o-7rq2xk9mzw3c","-ProductId=b81e5f3a0c6d4792a1e8f4b7c2d9e605","-ArtifactId=4a7d1c0e9b2f4e6a8c3d5b1f7e9a2c4d","-ClientId=$EPIC_CLIENT_ID","-ClientSecretEnvVar=EPIC_CLIENT_SECRET","-mode=LabelBinary","-BuildVersion=1.4.1-Windows","-Label=Live","-Platform=Windows","-SandboxId=e3c9a7f1b5d2486e9a0c7f3b1d5e8a24"]],"output":"build/export/windows","platform":"windows","preset":"windows"}],"label":"Live","needs":["BuildPatchTool on PATH or in SLASH_BUILDPATCHTOOL_PATH","EPIC_CLIENT_ID","EPIC_CLIENT_SECRET"],"organization":"o-7rq2xk9mzw3c","product":"b81e5f3a0c6d4792a1e8f4b7c2d9e605","sandbox":"e3c9a7f1b5d2486e9a0c7f3b1d5e8a24","store":"epic","upload":false,"version":"1.4.1"}
```

For GOG, each build has the Pipeline Builder `project` an upload writes (`path` and `json`) and
the `command` that builds and uploads it.

```json
{"store": "gog", "presets": ["windows"], "version": "1.4.1"}
```

```json
{"branch":"staging","build":true,"builds":[{"command":["GOGGalaxyPipelineBuilder","build-game",".slash/publish/gog/windows.json","--username","$GOG_USERNAME","--password","$GOG_PASSWORD","--version","1.4.1","--branch","staging"],"output":"build/export/windows","platform":"windows","preset":"windows","project":{"json":{"project":{"baseProductId":"1207658924","clientId":"","clientSecret":"","dependencies":[],"installDirectory":"Star Courier","name":"Star Courier","platform":"windows","products":[{"depots":[{"folder":"build/export/windows","languages":["en-US","de-DE"],"name":"Star Courier (windows)"}],"name":"Star Courier","productId":"1207658924","tasks":[{"category":"game","isHidden":false,"isPrimary":true,"languages":["*"],"name":"Star Courier","path":"StarCourier.exe","type":"FileTask"}]}],"scriptInterpreter":true,"version":"1.4.1"}},"path":".slash/publish/gog/windows.json"}}],"needs":["GOGGalaxyPipelineBuilder on PATH or in SLASH_GOG_PIPELINE_BUILDER_PATH","GOG_USERNAME","GOG_PASSWORD"],"product":"1207658924","store":"gog","upload":false,"version":"1.4.1"}
```

A request or presets it can't publish, or a machine without the store's tool or credentials,
fail with `-32002`; a failed export or upload fails with `-32004`. `data` carries the failed
`step`, the `preset`, the export's error or the tool's `exit_code` and `tail`, and, for itch.io,
`pushed`: the targets uploaded before it.

```json
{"code":-32002,"data":{"step":"options"},"message":"\"phone\" builds for ios, which itch.io doesn't take"}
```

### texture.forms

Makes the [forms](project-format.md#texture-forms) exports ship the project's textures as, as
`project.json`'s `rendering.textures` says, and reports them: BC7 or ASTC 4x4 blocks, or RGBA8
texels, each in a KTX2 file. Forms are made once and kept in the asset library's cache, where
exports find them. Registered next to `export.run`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `platforms` | array | every platform | Platforms to ship for: `macos`, `windows`, `linux`, `web`, `android`, `ios` |
| `paths` | array | every texture | Textures, or folders ending in `/`, to report |

Needs: `read`, `filesystem`. It changes no scene, so there is nothing to undo.

```json
{"platforms": ["linux", "android", "web"]}
```

```json
{"made":2,"platforms":{"android":{"bytes":2100,"gpu_bytes":2192},"linux":{"bytes":2100,"gpu_bytes":2192},"web":{"bytes":3284,"gpu_bytes":2192}},"textures":[{"bytes":2882,"forms":[{"bytes":1184,"cached":false,"format":"bc7","gpu_bytes":1024,"psnr":39},{"bytes":1184,"cached":false,"format":"astc_4x4","gpu_bytes":1024,"psnr":40}],"mode":"vram_compressed","path":"sprites/hero.png","size":[32,32]},{"bytes":174,"forms":[],"mode":"vram_compressed","note":"its sides, 6x6, aren't multiples of 4, as BC7 and ASTC 4x4 blocks need, so it ships as it is","path":"sprites/spark.png","size":[6,6]},{"bytes":742,"forms":[],"mode":"lossless","path":"ui/icon.png","size":[16,16]}]}
```

Each texture has its compress `mode`, `size`, file `bytes` and its `forms`: each format's KTX2
file `bytes`, what it takes on the GPU in `gpu_bytes`, how close its colors stay in `psnr`
(decibels; left out when the texels are exact, and above about 40 is hard to tell apart) and
whether it came from the cache. A texture that ships as it is has no forms; one whose sides
aren't multiples of 4 says so in `note`, as does a terrain's splat or color map and a particle
flow field's texture, which always ship as they are, and a file that isn't an image has an
`error`. Each
platform's `bytes` and `gpu_bytes` total what it ships and what the textures take on its GPU,
the files shipped as they are counted at 4 bytes a texel. `made` counts the forms made rather
than read from the cache. A path outside the project fails with `-32002` and the JSON Pointer of
the bad one in `data.path`. [examples/texture-forms](../../examples/texture-forms/) makes a
project's forms and reads them as a game does.

### sdk.check

Checks the project's [SDK packages](sdk-format.md#sdk-check): each `sdk.json`, the presets'
`sdks`, the keys in the environment and that every file a platform links exists, for each
architecture the presets build. Registered next to `export.run`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `platform` | string | every platform | Check only this platform's builds: `macos`, `windows`, `linux`, `web`, `android` or `ios` |
| `fetch` | boolean | `false` | Download the files not fetched yet, so they are checked too |

Needs: `read`, `filesystem`; `fetch` also needs `build` (`-32003` without it, with `data.path`
`/fetch`).

```json
{"platform": "linux"}
```

```json
{"ok":false,"problems":[{"message":"set the environment variable HELLO_APP_ID: The game's ID on the Hello dashboard; any text does for the stand-in.","path":"/keys/HELLO_APP_ID","sdk":"sdks/hello"}],"sdks":[{"folder":"sdks/hello","license":"MIT","name":"hello","platforms":["android","ios","linux","macos","web","windows"],"version":"1.0.0"}]}
```

Problems don't fail the command: `ok` says whether there were any. Each names the package's
folder in `sdk` (or `export_presets.json` for a preset's `sdks`), the JSON Pointer into its file
in `path` and the `message`. A package's downloads not fetched yet are listed in its `unchecked`,
with `maven` when files its `sdk.lock.json` pins aren't fetched yet; its `maven` is the number
of files the lock pins. A package with Maven dependencies and no up-to-date lock is a problem at
`/platforms/android/maven`.

### sdk.add

Adds an [SDK package](sdk-format.md#sdk-add) to `project.json`'s `sdks`. A folder in the project
is listed where it is; one of the engine's [store packages](services.md#stores) (`storekit`,
`play-billing`, `steamworks`, `eos`, `galaxy`), a git repository or an `https://` `.zip` or `.tar` archive is copied into
`sdks/<name>`. Listing a package twice does nothing.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `source` | string | required | A package folder in the project, `storekit`, `play-billing`, `steamworks`, `eos` or `galaxy`, a git repository URL, or an archive's `https://` URL |
| `name` | string | the package's name | Folder under `sdks/` for a copied package |
| `ref` | string | the default branch | Git branch or tag to clone |
| `sha256` | string | not checked | The archive's SHA-256; a mismatch adds nothing |
| `dry_run` | boolean | `false` | Check the package and return what would be added; change nothing |

Needs: `read`, `filesystem`; a URL also needs `build`. It changes no scene, so there is nothing to
undo; remove the folder from `sdks` to take a package out.

```json
{"source": "vendor/greeter"}
```

```json
{"copied":false,"folder":"vendor/greeter","keys":[],"license":"MIT","name":"greeter","platforms":["linux","macos","windows"],"version":"0.3.0"}
```

`keys` lists the environment variables to set before exporting. A folder outside the project
fails with `-32003`, a missing folder with `-32001`, a folder with no `sdk.json` or an invalid
one with `-32002`, a package whose
folder under `sdks/` exists with `-32005`, and a failed clone or download with `-32004`;
`data.path` is `/source`. A package with Maven dependencies and no `sdk.lock.json` adds
`"needs_lock": true`: run [`sdk.lock`](#sdklock) next.

### sdk.lock

Resolves the [Maven dependencies](sdk-format.md#maven-dependencies) of the project's SDK packages
(`maven` in their `android` section) as Gradle resolves them, and pins every file of each graph
by SHA-256 in the package's `sdk.lock.json`, which Android exports need. Downloads POMs and files
into `maven/` in `SLASH_SDKS_DIR`, or `~/.slash/sdks`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `sdk` | string | every package with Maven dependencies | Lock only this package |
| `dry_run` | boolean | `false` | Resolve and return what would be written; change nothing |

Needs: `read`, `filesystem`, `build`. It changes no scene, so there is nothing to undo.

```json
{"sdk": "ads"}
```

```json
{"sdks":[{"artifacts":14,"changed":true,"lock":"sdks/ads/sdk.lock.json","name":"ads"}]}
```

`artifacts` is the number of files pinned and `changed` whether the lock differs from the one
before. A package name that isn't in `project.json`'s `sdks` fails with `-32001` and a "did you
mean"; a module no repository has, or a range none of its versions meets, fails with the module's
name. `data.path` is `/sdk` when `sdk` was given.

## Gameplay code

A game's own components and systems are C++ in the folders and files `project.json`'s
[`gameplay.sources`](project-format.md#gameplay-code) names, registered in one
`SLASH_GAME_MODULE` function (see [Gameplay code](gameplay-code.md)). Exports link them
in. `slash-cli`, `slash-mcp` and `slash-game` load them from the library this command builds, on
macOS, Linux and Windows, and every command first swaps in a library that changed since, so a build by
another program (such as [`slash-cli build`](cli.md#build)) goes in too.

### gameplay.build

Compiles the project's gameplay sources into `.slash/gameplay/game.so` (`game.dll` on Windows)
and swaps the new code
into the world. The world keeps its entities; each component of the game's types keeps the
fields its new type still has. Only files that changed are compiled again. Registered by
`slash-cli` and `slash-mcp`; a running game leaves it out, and picks up a library another program
built before its next tick.

No params. Needs: `filesystem`, `build`. The swap is not undone by `undo`, but steps saved before
it still undo: values that no longer fit the code are left out.

```json
{}
```

```json
{"library":".slash/gameplay/game.so","log":".slash/gameplay/build.log","reload":{"changed":["Wallet"],"dropped":["Wallet.income: no longer in the code (2 entities)"]}}
```

`reload` says what the swap did: the game's component types `added`, `removed` and `changed`
(their fields or field types), and in `dropped` each value that could not be kept, with how many
entities lost it: a field the code no longer has, a value its new type can't hold, or a component
the old code kept without registering it. A failed swap leaves the old code running and fails
the command with `-32002` and the reason in `data.error`: a name used twice, a component or
system named like one of the engine's, no `SLASH_GAME_MODULE` function, or a library built
against other engine headers or another compiler family or standard library ABI.

Compiler errors fail with `-32002`, listing at most 20 in `data.errors`, each with `file`
(relative to the project when inside it), `line`, `column` and `message`, and `fix` and `notes`
when the compiler gives them (as [`build.check`](#buildcheck) returns them); `data.log` is the
full build log. Every file is compiled, past those that fail, so all their errors come back. A project with no `gameplay.sources` fails with `-32002` and `data.step` `"options"`;
a build that fails without compiler errors, such as a link error, fails with `-32004` and the end
of the log in `data.tail`.

```json
{"code":-32002,"data":{"errors":[{"column":97,"file":"src/game.cpp","fix":[{"column":97,"end_column":102,"line":16,"text":"bonus"}],"line":16,"message":"'struct {anonymous}::Wallet' has no member named 'bonsu'; did you mean 'bonus'?"}],"log":".slash/gameplay/build.log","step":"build"},"message":"the game's code has 1 error"}
```

### build.check

Compiles the gameplay sources that changed since the last check or build, and those including a
header that changed, without linking or loading anything, and returns every error and warning as
data. Use it after each edit to the game's code: it compiles only what changed, and the objects
it compiles are the ones [`gameplay.build`](#gameplaybuild) links next. Registered by `slash-cli`
and `slash-mcp`, on macOS and Linux.

No params. Needs: `filesystem`, `build`.

```json
{}
```

```json
{"checked":["src/game.cpp"],"errors":[{"column":32,"file":"src/game.cpp","fix":[{"column":32,"end_column":37,"line":18,"text":"income"}],"line":18,"message":"'struct {anonymous}::Wallet' has no member named 'incme'; did you mean 'income'?"}],"ok":false,"warnings":[{"column":15,"file":"src/game.cpp","line":25,"message":"unused variable 'limit' [-Wunused-variable]"}]}
```

| Field | Meaning |
| --- | --- |
| `ok` | No errors |
| `checked` | The files compiled, relative to the project; `[]` when nothing changed |
| `errors`, `warnings` | At most 20 of each, left out when there are none: `file` (relative to the project when inside it), `line`, `column` and the compiler's `message` |
| `fix` | The compiler's suggested fix, when it has one, as edits: replace from `line`:`column` up to, but not including, `end_column` with `text`. Columns count bytes from 1; `end_line` and `file` appear when the edit ends on another line or is in another file |
| `notes` | At most three of the compiler's notes, such as where a name it suggests is declared: `file`, `line`, `column` and `message` |

A file that fails is compiled again by the next check until it compiles; one that compiled is
not, so its warnings come back only after it changes. An error repeated in each file that
includes a header is listed once. Checks fail as `gameplay.build` does when they can't run: a
project with no `gameplay.sources` with `-32002` and `data.step` `"options"`, a build that fails
without compiler errors with `-32004`, the end of the log in `data.tail` and the log in
`data.log` (`.slash/gameplay/check.log`).

### code.list

The game's C++ files: each `.cpp`, `.cc`, `.cxx`, `.hpp`, `.hh`, `.h` and `.inl` file under
`project.json`'s `gameplay.sources`, with its line count, and the `sources` themselves. No params.
Needs: `read`.

```json
{"files":[{"lines":3,"path":"src/game.cpp"}],"sources":["src"]}
```

### code.read

A C++ file of the project, whole or the lines asked for, with its line count (`lines`). A file a
command in the same batch changed reads as staged. A path that isn't C++ or doesn't exist fails
with `-32001` and `data.path` `/path`, as does one outside the project (`..`, an absolute path,
or a link that leads out) and a whole file over 1 MB (read it in parts). Paths are read as one
spelling: `src/./game.cpp` is `src/game.cpp`; the same holds for `code.write` and `code.edit`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The file, relative to the project, such as `src/game.cpp` |
| `from` | integer | 1 | The first line to return |
| `count` | integer | to the end | How many lines to return |

Needs: `read`.

### code.write

Writes a C++ file under `gameplay.sources`, making it if need be, as one undo step: undo puts the
old text back, or removes a file it made, unless the file changed since. Returns `path`, `lines`,
and `created` for a new file or `unchanged` when the text was the same. A path outside
`gameplay.sources`, where no build would compile it, fails with `-32001` and `/path`.
[`build.check`](#buildcheck) then compiles it and [`gameplay.build`](#gameplaybuild) swaps it in.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The file, relative to the project |
| `text` | string | required | Its whole new text |

Needs: `edit`, `filesystem`.

### code.edit

Changes a C++ file under `gameplay.sources` by replacing text, as one undo step: cheaper than
`code.write` for a small change. The edits apply in order, each to the text as the ones before
left it; a `find` that is missing or found more than once fails with `-32001` and its JSON
Pointer (`/edits/0/find`), changing nothing; when the file's lines end in `\r\n` and `find`'s
don't, the message says so. Returns what `code.write` returns.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The file, relative to the project |
| `edits` | array | required | `{"find", "replace"}` pairs: the text as it is in the file, and what goes in its place |

Needs: `edit`, `filesystem`.

```json
{"path": "src/game.cpp", "edits": [{"find": "return 1;", "replace": "return 2;"}]}
```

### api.search

Finds C++ functions, types and macros by name or by what they do, in the engine's public headers
(`engine/<module>/include/`) and the project's gameplay sources, and returns each one's
signature, its doc comment, where it is declared and lines that use it: from the engine's
[examples](../../examples/), which its tests build and run, or from the project's other files.
Use it before writing a call instead of guessing a name. The sources are read as text, as
[`project.map`](#projectmap) reads them; the engine's are those exports build from
(`SLASH_ENGINE_DIR`, an installed copy, or the checkout the tools were built from). Registered by
`slash-cli` and `slash-mcp`, running games included.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `query` | string | required | A name (`World::find`, `is_action_pressed`) or words for what it does (`play a sound`) |
| `in` | array | both | Only `engine` or `project` |
| `kind` | string | all | Only `function`, `type` or `macro` |
| `limit` | integer | 8 | Most results, 1 to 50 |
| `examples` | integer | 2 | Most example lines per result, 0 to 10 |

Needs: `read`.

```json
{"query": "emit an event", "limit": 1}
```

```json
{"results":[{"at":"engine/world/include/slash/world/world.hpp:248","doc":"Emits a gameplay event, such as emit(\"player_died\", \"player\", {{\"cause\", \"lava\"}}). Kinds starting with \"entity.\" and the kind \"command\" are the engine's own.","examples":[{"at":"examples/physics-2d/main.cpp:64","code":"world.emit(\"coin_taken\", world.id_of(coin), {});"},{"at":"examples/project-map/src/coins.cpp:37","code":"world.emit(\"coin_collected\", event.id);"}],"include":"slash/world/world.hpp","kind":"function","name":"slash::world::World::emit","signature":"void emit(std::string kind, std::string_view id = {}, json::Value data = {})"}]}
```

| Field | Meaning |
| --- | --- |
| `name` | Qualified with its namespaces and classes; a macro's is its own |
| `kind` | `function`, `struct`, `class`, `union`, `enum`, `alias` or `macro` |
| `signature` | Its declaration on one line: a function's without its body, a type's head, a macro's parameters; `overloads` has a function's others |
| `doc` | The comment above it, left out when there is none |
| `at` | Where it is declared, `path:line`; `defined` is where a project function declared there is defined |
| `include` | How code includes an engine header: `#include "slash/world/world.hpp"` |
| `fields` | A struct's or class's public data members as declared, each with the first sentence of its comment, or an enum's values |
| `members` | A type's public member functions, by name |
| `examples` | The first line of each file that uses it, `at` and `code`: a file of the engine's examples that includes its header, or another file of the project |

A name finds itself first (`World::find` before other `find`s); words find the names, then the
classes, namespaces and headers, then the docs they appear in, so `play a sound` finds
`audio::play_stream` and the `SoundPlayer` component. Words match across forms ("plays",
"playing"). A line counts as using a member function only when it calls it through its class or
on something named like it (`game_world.find` for `World::find`), so another class's `find` is
not an example. Private and protected members and `detail` namespaces are not the engine's API
and are left out. When nothing matches, `did_you_mean` names the closest name.

```json
{"did_you_mean":"chase","results":[]}
```

## AI

Language models from the project's [`providers.json`](providers.md), the same ones a game calls
through `ai::Provider`. Registered by `slash-cli` and `slash-mcp`, running games included.

### ai.providers

Lists the providers `providers.json` configures, by name, with each one's type, model and URL
(the vendor's when the file sets none), and for a provider that needs a key, the variable it
reads and whether it is set. Never returns a key. Then the roles, the asset library's
[generators](providers.md#generators) and the replay file with its mode (after
`SLASH_AI_REPLAY`). A project without the file has none.

No params. Needs: `read`.

```json
{}
```

```json
{"providers":[{"api_key_env":"ANTHROPIC_API_KEY","key_set":false,"model":"<model id>","name":"hosted","type":"anthropic","url":"https://api.anthropic.com"},{"model":"llama3.2","name":"local","type":"openai","url":"http://localhost:11434/v1"}],"replay":{"file":"tests/ai.replay.jsonl","mode":"auto"},"roles":{"default":{"provider":"local"},"dialogue":{"provider":"local"}}}
```

### ai.complete

Asks a model and returns its reply. Tool calls are returned, not run, so the caller decides what
the model may do. Needs: `read`, `network`. It changes nothing in the world.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `role` | string | the `default` role, or the only provider | A role or provider from `providers.json` |
| `prompt` | string | | What to ask, as a user message after `messages` |
| `system` | string | | Instructions, put first (after the role's own) |
| `images` | string[] | | Project paths of images sent with the prompt: `.png`, `.jpg`, `.gif` or `.webp` |
| `messages` | object[] | | The conversation so far, before the prompt: `role` (`system`, `user`, `assistant` or `tool`), `text`, and `images`, `tool_calls`, `tool_call_id`, `is_error` or `native` as the role takes them |
| `tools` | string[] | | Commands the model may ask to call, such as `world.query` |
| `output_schema` | object | | A JSON Schema the reply must match; `output` holds the parsed value |
| `max_tokens` | integer | the role's, then the provider's | The most tokens to reply with |
| `temperature`, `stop`, `seed` | | the role's | Sampling settings, where the model takes them |

A request needs `prompt` or `messages`. The reply has `text`, `stop` (`end`, `tool_calls`,
`max_tokens`, `stop_sequence`, `refused` or `other`), `usage`, the `provider` and `model` that
answered, `output` with an `output_schema`, and `"replayed": true` when it came from the replay
file:

```json
{"role": "dialogue", "prompt": "The guard, Bram: name and mood.", "output_schema": {"type": "object", "required": ["name", "mood"], "properties": {"name": {"type": "string"}, "mood": {"type": "string"}}}}
```

```json
{"model":"llama3.2","output":{"mood":"suspicious","name":"Bram"},"provider":"local","stop":"end","text":"{\"name\": \"Bram\", \"mood\": \"suspicious\"}","usage":{"input_tokens":41,"output_tokens":12}}
```

With `tools`, a reply that asks for calls lists them in `tool_calls` by `command`, and gives the
assistant `message` to pass back in `messages`, followed by a `tool` message per call with its
`tool_call_id` and the command's result as `text`:

```json
{"prompt": "Put a guard at the gate, at x 120, y 40.", "tools": ["entity.create"]}
```

```json
{"message":{"role":"assistant","tool_calls":[{"arguments":{"components":{"Transform2D":{"position":[120,40]}},"id":"guard"},"id":"call_1","name":"entity_create"}]},"model":"llama3.2","provider":"local","stop":"tool_calls","text":"","tool_calls":[{"arguments":{"components":{"Transform2D":{"position":[120,40]}},"command":"entity.create","id":"call_1"}],"usage":{"input_tokens":41,"output_tokens":12}}
```

Errors, with `data.path` pointing at the param where there is one: no `prompt` or `messages`
with `-32602`; an unknown role or command with `-32001` and the closest name, and a missing image
with `-32001`;
a provider whose key is not set with `-32003`; a request the replay file has no recording of, in
`replay` mode, with `-32001`; an image of another type, or a reply that does not match
`output_schema`, with `-32002`; and a provider's own error with its HTTP status and message,
coded as the status says (`-32002` for a bad request, `-32003` for a refused key, `-32001` for an
unknown model and `-32004` for the rest).

```json
{"code":-32001,"data":{"path":"/role"},"message":"no role or provider named \"dialog\"; did you mean \"dialogue\"?"}
```

## Asset library

Images, sounds and music kept once on the machine, so agents reuse them instead of generating
them again. The library is `~/.slash/library`, or `SLASH_LIBRARY_DIR`; every project on the machine
searches the same one. Each asset is stored by the SHA-256 of its bytes, with how it was made (the
request, generator, model and seed), its license, tags and a short description agents read
instead of the file. IDs in replies are the hash's first 12 hex digits, and any unique start of 6
or more finds an asset. Using an asset copies it into the project, so exports never depend on the
library, and records where it came from in the project's `library.json`:

```json
{
  "assets": {
    "art/slime.png": {"generator": "test", "id": "0b2fd1b5cf5a2939ad6f5c40396f95aedf766757807aea0e129ccbcaf338edc7", "license": "CC0-1.0", "model": "test"}
  }
}
```

Generators come from the project's [`providers.json`](providers.md#generators): OpenAI and
Gemini image models, a Stable Diffusion web UI on the machine, OpenAI's text to speech,
ElevenLabs' sound effects and music, and Stable Audio's music. The built-in `test` generator makes
placeholders with no model or key. Sessions that run tests write nothing
to the library. Registered by `slash-cli` and `slash-mcp`, running games included.
[examples/asset-library](../../examples/asset-library/) has two projects sharing one library.

#### Music

Music is an asset of type `music`, a `.wav`, `.ogg` or `.mp3` file kept with its `bpm`,
`beat_count`, `bar_beats` and `key`, so agents find a theme by its tempo and key and games time
transitions by its beats. The library measures each piece with [`audio.analyze`](#audioanalyze):

- Music a generator made keeps what it measures, and the tempo and key asked for only where it
  measures none, or where its tempo is twice or half the one asked for. A reply's `problems`
  says where they disagree, such as `"it measures 140 bpm, not the 100 bpm asked for"`.
- A composer's track added with [`asset.add`](#assetadd) keeps the `bpm`, `key` and
  `beat_count` its author gave, and `problems` says where the sound measures otherwise.
- A tempo whose beats nearly fill the sound is set so whole beats fill it, so the music loops on
  the beat.

Copied into a project, music gets the [`.audio.json`](scene-format.md#audio-streams) settings
that play it beside it (`music/harbor.wav` gets `music/harbor.audio.json`): its `source`, `bpm`,
`beat_count`, `bar_beats` when not 4, and with `loop`, `"loop_mode": "forward"` for a `.wav`
file or `"loop": true` for an `.ogg` or `.mp3` one. A settings file already there for the same
source keeps its other fields. The reply lists the files written in `files`.

A track can have stems, each music of its own as long as the mix, with the track's timing,
author and license, the tag `stem` and `track`, the mix's ID. [`asset.use`](#assetuse) with
`"stems": true` copies them into a folder named after the track (`music/boss/drums.wav` and
its settings), and the track's settings become a stream that plays them together, as
[`soundtrack.render`](#soundtrackrender) writes its stems:

```json
{"format": 1, "synchronized": [{"stream": "music/boss/drums.audio.json"}, {"stream": "music/boss/pads.audio.json"}]}
```

[examples/generated-music](../../examples/generated-music/) generates a theme's music and adds a
composer's track with its stems.

#### Team sharing

A team can share a library it hosts, named in [`providers.json`'s `library`](providers.md#team-library)
(or `SLASH_LIBRARY_TEAM` on one machine): a folder every teammate reaches, such as a network
share or a synced folder, or a library server that
[`slash-cli library serve`](cli.md#library-serve) runs. Each machine keeps its own library, and
the commands use the team's beside it:

- `asset.generate` and `asset.refine` answer an exact repeat from the team's library when this
  machine has none (the reply says `"reused": true, "team": true`), offer the team's close
  matches as candidates, and put what they make there, with the request that made it.
  `asset.add` puts the file there too.
- `asset.search` covers the team's assets, ranked by the team's copy of their feedback, which
  holds every teammate's.
- `asset.use`, `asset.info`, `asset.refine` and `asset.feedback` bring an asset the machine lacks
  from the team's library; `asset.info` shows the team's feedback and `shared`, whether
  teammates can find it.
- Feedback, from agents and checks, goes to the team's copy too.
- [`asset.sync`](#assetsync) shares what was made before the team was set up.

A library server needs the `network` capability. When the team's library can't be used (the
share isn't mounted, the server is down or refuses the token, or the session has no `network`),
commands work on the machine's library alone and their replies say why in `team_error`.
[examples/team-library](../../examples/team-library/) has three teammates sharing one.

### asset.search

Finds assets by words, tags and type. Words match descriptions, prompts and tags, a plural
matching its singular; `score` is the share of the words an asset matches, moved up or down 0.05
for each time it was [accepted](#assetfeedback) more than rejected (at most 0.2, and kept from 0
to 1). Results come best first, then the better received, then those whose tags matched more
words, then by ID; each shows how many times it was `accepted` and `rejected`, when it was. With
no `text`, every asset with the tags and type matches. Needs: `read`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `text` | string | | Words to find |
| `tags` | string[] | | Tags every result must have |
| `type` | string | every type | `image`, `sound`, `music` or `model` |
| `limit` | integer | 10 | Most results, up to 50 |

```json
{"text": "heart", "tags": ["ui"]}
```

```json
{"assets":[{"description":"Red heart icon, 8x8","height":8,"id":"19b7f428aefb","score":1.0,"tags":["ui","health"],"type":"image","width":8}]}
```

Music results have their `seconds`, `bpm`, `beat_count`, `bar_beats` and `key`, and a track the
names of its `stems`. Model results have their `size` (meters along x, y and z) and `triangles`.

### asset.generate

Makes an image, a sound, music, a model or a material with a generator and keeps it, or builds a
model by running a [Blender script](#blender-scripts). An exact repeat of an earlier request
(the same generator, model and params, apart from `description`, `tags`, `path`, `similar` and
`context`) returns the stored asset with `"reused": true` and calls no model. Otherwise, when the
library has assets of the type that score at least 0.75 for the prompt and were not rejected
more than accepted, they come back as `candidates` and nothing is made; pass `"similar": false`
to generate anyway. Needs: `read`, `filesystem`, `network`.

The generator gets more than the prompt, so results fit the game: the
[storyboard](storyboard-format.md)'s `tone` entries, `palette` colors (for images) and `reference`
entries that cover `path` or every asset, up to three more `reference` entries that link assets
of the same type (as [`asset.style`](#assetstyle) drafts them), the looks of the `style`
references that cover `path` ("Keep the look: ...", each its text and its fingerprint in words,
as [`style.mark`](#stylemark) keeps them), and the reasons
[feedback](#assetfeedback) gave for
assets like this one (scoring at least 0.5) and for a refine's parent: "What worked before:
..." and "Avoid what was wrong before: ...". The record keeps what was added as
`request.context`. An image copied into the project with `path` is checked against the palettes
and budgets that cover it, as `storyboard.check` would; the reply lists any `problems`, and the
result is recorded as the asset's feedback (source `storyboard.check`).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `prompt` | string | required | What to make |
| `type` | string | `image` | `image`, `sound`, `music`, `model` or `material` |
| `generator` | string | the one that makes the type | A generator in `providers.json`, or `test` |
| `width`, `height` | integer | the generator's | An image's size, 1 to 4096 pixels; one alone makes a square. What a service makes at another size is fitted to it |
| `seconds` | number | the generator's | A sound's or music's length, up to 600 |
| `bpm` | number | | Music: the tempo to ask for, 20 to 400 |
| `key` | string | | Music: the key to ask for, such as `"D minor"`, `"F# major"` or `"Bbm"` |
| `bar_beats` | integer | 4 | Music: beats per bar, 2 to 32 |
| `loop` | boolean | false | Music: ask for a loop, and loop it in the settings written beside `path` |
| `theme` | string | | Music: a storyboard [theme](storyboard-format.md#music), such as `"theme/harbor"`: its `key`, `tempo` and `bar_beats` where these params give none, its `instruments` and `mood` added to the prompt, and its ID added to the tags |
| `image` | string | | A model: the library image to make it from, required unless `script` is given (see [models](#models-from-a-concept-image)). A material: the library image to make it from instead of generating one (see [materials](#tileable-materials)) |
| `script` | string | | A model: a Blender Python script that builds it, as a `.py` file in the project or its text (see [Blender scripts](#blender-scripts)) |
| `parameters` | object | | A model built by `script`: the values its `params` holds, numbers, strings or booleans |
| `review` | integer, 1 to 5 | | A model: review each one made and make it again with what was wrong, up to this many in all |
| `seed` | integer | | For a repeatable result, where the generator takes one |
| `description` | string | the prompt | A sentence for agents to read instead of the file |
| `tags` | string[] | | Words to find it by |
| `path` | string | | Also copy it into the project here, as [`asset.use`](#assetuse) does |
| `similar` | boolean | true | `false` generates even when there are close matches |
| `context` | boolean | true | `false` sends the prompt alone, without the storyboard's style and notes from feedback |

The reply has the `id`, the image's `width` and `height` or the sound's `seconds`, and `path`
when it was copied; music's has its `bpm`, `beat_count`, `bar_beats` and `key`, and the
settings file in `files` (see [music](#music)):

```json
{"prompt": "green slime sprite", "generator": "test", "width": 32, "tags": ["enemy"], "path": "art/slime.png"}
```

```json
{"height":32,"id":"0b2fd1b5cf5a","path":"art/slime.png","width":32}
```

A close request, from another project:

```json
{"prompt": "a slime sprite, green", "generator": "test"}
```

```json
{"candidates":[{"description":"green slime sprite","height":32,"id":"0b2fd1b5cf5a","score":1.0,"tags":["enemy"],"type":"image","width":32}]}
```

Music in a storyboard theme (G major, 96 bpm, three beats to a bar):

```json
{"type": "music", "prompt": "The harbor at dawn.", "generator": "test", "theme": "theme/harbor", "seconds": 8, "path": "music/harbor.wav", "loop": true}
```

```json
{"bar_beats":3,"beat_count":12,"bpm":96,"files":["music/harbor.audio.json"],"id":"9bcb8cd89a27","key":"G major","path":"music/harbor.wav","seconds":7.5}
```

Music services take the tempo, meter, key and loop in words added to the prompt (see
[generators](providers.md#generators)).

#### Models from a concept image

A model is made concept first, as organic shapes are best made: generate a cheap image, look at
it (and record it with [`asset.feedback`](#assetfeedback)), then pass its ID as `image`. The
model is made from the image, which stays in the library as its `parent`, and the request key
holds the image, so the same image and prompt are a repeat. `width`, `height`, `seconds` and the
music params don't apply. Run [`model.cleanup`](#modelcleanup) on a generated model to fit it to
the game's scale and budgets.

With `review`, each model made is reviewed as [`asset.review`](#assetreview) does, against the
prompt and, with `path`, the budgets where it will go, and its verdict recorded. While it is
rejected and tries are left, it is made again with "The last model was rejected: ..." and the
reasons added to the prompt. The reply is the accepted model's, else the last one's, with its
`review` and, after more than one try, the `attempts` (each `id`, `verdict` and first `reason`).
It is copied to `path` only once accepted; otherwise a `note` says nothing was copied. From
[examples/concept-models](../../examples/concept-models/), where a stand-in vision model wants a
stool at least 30 cm deep:

```json
{"type": "model", "prompt": "a mushroom stool for a forest cafe", "image": "f07b29b24fe7", "generator": "test", "review": 3, "path": "props/stool.glb"}
```

```json
{"attempts":[{"id":"06bcc43c0bf8","reason":"The stool is too thin to sit on; make it thick","verdict":"rejected"},{"id":"c8d7daf109f0","verdict":"accepted"}],"id":"c8d7daf109f0","parent":"f07b29b24fe7","path":"props/stool.glb","review":{"holes":0,"recorded":true,"review":{"matches":true,"model":"vision-model","problems":[]},"size":[0.8333,0.8333,0.5],"triangles":1488,"verdict":"accepted","views":4},"size":[0.833,0.833,0.5],"triangles":1488}
```

The `test` generator draws a box, or a circle or triangle when the prompt names something round
or pointed, in the colors the prompt names, on a transparent background for a sprite, icon or
cutout; its sounds are tones whose pitch, wave and sweep follow the prompt's words. Its music is a
chord progression with a bass line, in the key asked for (A minor when the prompt has a word
such as "dark", "sad", "tense" or "boss", C major otherwise), at the tempo asked for (120 bpm by
default), in the whole bars nearest `seconds` (four by default), which loop on the beat. Its
models are reliefs of the concept image: its shape in up to 24 cells a meter across (where
pixels are opaque, or in an opaque image unlike its top left corner), standing on the ground
around the origin and pushed back into a slab of each cell's color, one cell deep when the last
word about depth is "thin" or "flat", half its width for "thick" or "deep", else a sixth. An
image whose prompt asks for a texture ("texture", "tileable" or "seamless") is rows of stones of
random shades in the prompt's color, lit from one corner, which doesn't tile as drawn. Its
license is `CC0-1.0`.

#### Blender scripts

A model that is easier to write as code than to describe, such as a shelf with a number of boards,
is built by a Blender script with `script`: a path to a `.py` file in the project, or the script's
text. The built-in `blender` generator (see [generators](providers.md#generators)) runs the
artist's own Blender in the background, found as for [`.blend` files](scene-format.md#blender-models),
on an empty scene (`read_factory_settings(use_empty=True)`), runs the script with `bpy`, `params`
(the call's `parameters`, `{}` by default) and `seed` (the call's, 0 by default) defined, and
exports what it leaves in the scene as a `.glb` file with the same glTF options as `.blend`
imports, which the library keeps. The record keeps the script's text, not its path, with the
parameters and seed, so the asset is made again the same way on any machine, and its `model` is
the Blender version that ran it. Blender is GPL, so it only ever runs as a program of its own.

Running Blender needs the `build` capability; an exact repeat, which runs nothing, doesn't. The
call takes no `width`, `height`, `seconds`, music params, `image` or `review`: the script decides
the model, and running it again makes the same one, so review it with
[`asset.review`](#assetreview) and change the script instead. Close matches aren't offered as
candidates, and no storyboard context is added, since no model reads a prompt. A script that
fails reports the end of Blender's output, and its whole log is kept in `.slash/blender/`. From
[examples/blender-scripts](../../examples/blender-scripts/):

```json
{"type": "model", "prompt": "a wooden bookshelf", "script": "tools/shelf.py", "tags": ["furniture"], "parameters": {"name": "Shelf", "width": 0.8, "depth": 0.3, "height": 1.8, "boards": 5}, "path": "props/shelf.glb"}
```

```json
{"id":"2534a95672af","path":"props/shelf.glb","size":[0.8,1.8,0.3],"triangles":12}
```

[`asset.refine`](#assetrefine) of a model a script built takes new `parameters`, merged over the
parent's, or a new `script`, or both, and runs it again with the parent's seed.

#### Tileable materials

`"type": "material"` makes a `Surface3D` that tiles, for walls, floors and roads, as a
[material file](scene-format.md#material-files) that [model recipes](scene-format.md#model-recipes)
share. Its image is generated with the prompt and words asking for a seamless texture, square at
`width` (or taken from the library as `image`, which must be an image), then measured: how much the
pixels on its opposite edges differ where it wraps, against how much neighbouring pixels inside it
differ (`seam`, about 1 or less for an image that tiles without a seam). Above 1.5 it is made to
tile, from four copies of it moved by half its width and height, blended so each counts for nothing
at its own seams, and kept as a version of the image. A normal map (its brightness taken as height,
OpenGL's convention) and a roughness map (darker places rougher) are worked out from it, wrapping
round its edges so they tile with it, with integer math only, so they are the same bytes everywhere.
The material file names the three as `albedo_texture`, `normal_texture` and `roughness_texture`; the
library keeps them as images whose `parent` is the source, and the material as an asset of type
`material` whose textures are library references and whose `uses` lists them. `height`, `seconds`,
`review` and the music params don't apply.

The reply has the material's `id`, its `image`, the `seam` of its albedo and, when the image was
made to tile, the `image_seam` it had; `maps` gives each texture's ID. With `path` (a
`.standard_material.json` file) the textures are copied beside it as `<name>_albedo.png`,
`<name>_normal.png` and `<name>_roughness.png`, listed in `parts`. From
[examples/tileable-materials](../../examples/tileable-materials/):

```json
{"type": "material", "prompt": "grey cobblestones", "generator": "test", "width": 128, "tags": ["stone"], "path": "materials/cobble.standard_material.json"}
```

```json
{"id":"f0c506382a8d","image":"29aede753ea5","image_seam":2.36,"maps":{"albedo":"5fa7a51ef047","normal":"6655fb14243d","roughness":"7f62f437bcd8"},"parts":["materials/cobble_albedo.png","materials/cobble_roughness.png","materials/cobble_normal.png"],"path":"materials/cobble.standard_material.json","seam":0.58,"type":"material"}
```

### asset.refine

Makes a new version of an asset, changed as the prompt says, with `parent` naming the one it came
from, which stays to compare and go back to. It takes `asset.generate`'s params apart from `type`
and `similar`; tags default to the parent's, and the description to the parent's followed by the
prompt. A repeat is reused as with `asset.generate`. The parent's generator is used when it was
`test`, otherwise the one that makes the type. Needs: `read`, `filesystem`, `network`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The asset to change |
| `prompt` | string | required, but for a model | What to change |
| `loop` | boolean | false | Music: loop it in the settings written beside `path` |
| `parameters` | object | | A model: new values for its [recipe's](scene-format.md#model-recipes) parameters, numbers or expressions, or for the `params` of the [Blender script](#blender-scripts) that built it |
| `script` | string | | A model a Blender script built: a new script to build it with, as a `.py` file or its text |
| `parts` | object | | A recipe: library models to make its [model parts](scene-format.md#model-recipes) of instead, by the IDs (or starts of them) of the ones they replace |
| `rig` | string | | A `.glb` figure: `"humanoid"` rigs it (see [rigging a figure](#rigging-a-figure)) |

A [model recipe](scene-format.md#model-recipes) is refined by its `parameters` instead, and no
generator is called: the new version is the recipe with those values, checked as it builds,
with the parent's description (followed by `prompt` when there is one), tags, license and
author. A name the recipe has no parameter for is reported with the closest one, and a value
that makes the recipe fail to build, or fail the parent's checks, is reported at `/parameters`. Only `description`, `tags`,
`prompt` and `path` go with it. A recipe made of other models takes `parts` too, or instead:
each model it is made of that `parts` names becomes the model it maps to, kept in the
request's `parts` by full IDs. Naming a model the recipe isn't made of, or something that isn't
a model, is reported at `/parts/<id>`. A model a [Blender script](#blender-scripts) built is made again by its script, the parent's
unless `script` gives a new one, with `parameters` merged over the parent's and the parent's
seed; one of the two is needed, and the description, tags and prompt default to the parent's:

```json
{"id": "2534a95672af", "parameters": {"width": 1.6}, "path": "props/wide_shelf.glb"}
```

```json
{"id":"d8bc491ee8d3","parent":"2534a95672af","path":"props/wide_shelf.glb","size":[1.6,1.8,0.3],"triangles":12}
```

Any other `.glb` model has no parameters and no generator refines it yet:
edit the file and [`asset.add`](#assetadd) it again, which keeps it as a new version, or rig it.

```json
{"id": "edc8a071", "parameters": {"length": 2.4}, "prompt": "long enough for four", "path": "props/long_bench.model.json"}
```

```json
{"id":"55d18dff10bf","parent":"edc8a0716505","path":"props/long_bench.model.json","size":[2.4,0.45,0.35],"triangles":36}
```

The picnic set made of the bench's deeper version, made of the long bench instead:

```json
{"id": "9552a4cb", "parts": {"193f1c58": "55d18dff"}, "description": "Pine picnic table with long benches"}
```

```json
{"id":"b74a378241a0","parent":"9552a4cbc07f","size":[2.4,0.75,1.55],"triangles":84}
```

```json
{"id": "0b2fd1b5", "prompt": "make it red", "description": "Red slime sprite", "path": "art/slime_red.png"}
```

```json
{"height":32,"id":"833c6cd1f6e5","parent":"0b2fd1b5cf5a","path":"art/slime_red.png","width":32}
```

#### Rigging a figure

`rig` makes a rigged version of a `.glb` model of a figure: a generator that rigs (`meshy-rig`, see
[generators](providers.md#generators), or `test`) gives it a skeleton and skins it, then the library
retargets the skeleton to the humanoid skeleton profile as [`model.retarget`](#modelretarget) does,
with `fix_silhouette` (so the figure stands in the profile's T-pose at rest), before keeping it, so
every animation of a retargeted humanoid plays on it. A skeleton whose bones already have the
profile's names maps by name, and others by guesses from their names and places. The figure is sent
as it is: only `prompt`, `generator`, `seed`, `description`, `tags` and `path` go with `rig`. The
version keeps the parent's [checks](scene-format.md#model-checks), and its description is the
parent's (less a closing period) followed by "; rigged as a humanoid". The reply's `rig` says how
many profile bones `mapped`, which bones the profile needs are `missing`, the skeleton's `unmapped`
bones when there are any, and its `motion_scale`. A model that isn't a `.glb` file, or is rigged
already, is refused.

```json
{"id": "4df1e210524b", "rig": "humanoid", "generator": "test", "path": "characters/knight.glb"}
```

```json
{"id":"0f00af4f49c0","parent":"4df1e210524b","path":"characters/knight.glb","rig":{"mapped":23,"missing":[],"motion_scale":0.954},"size":[1.72,1.811,0.2],"triangles":72}
```

The `test` generator places a skeleton of the profile's body bones (no fingers, eyes or jaw) by
the average proportions of a standing figure facing +z, the arms reaching for its widest point,
and weights each vertex to its two nearest bones on its side of the figure; services rig from
what they see of the figure, fingers included.

The `test` generator recolors an image to a color the prompt names, mirrors, darkens or lightens
it, and makes a sound higher, lower, shorter, longer, louder, quieter or reversed. Its own music
it makes faster or slower (by a quarter), higher or lower (by a whole tone) and longer or shorter
(twice or half the bars), keeping the meter; the music services don't refine music. A prompt it
understands none of makes a variation.

### asset.info

Returns an asset's whole record: `type`, `format`, `bytes`, size or length (`seconds`,
`channels` and `sample_rate`; a model's `size`, `triangles`, `pivot` and the names of its `parts` and attachment `points`, as [`model.inspect`](#modelinspect)'s brief form gives them), `description`, `tags`, the `request` its generator was asked,
`generator`, `model`, `seed`, `license`, `author` and `parent`; music's `bpm`, `beat_count`,
`bar_beats` and `key`, a track's `stems` (`name` and `id` each) and a stem's `track`; a recipe's
`uses`, the library models its parts are made of; an imported model's `source` (the file's
name), `source_sha256` (the start of its bytes' SHA-256) and `cleanup`; then `versions`, every
version before it,
oldest first, `children`, the versions made from it, and `used_by`, the recipes on this machine
made of it. Needs: `read`.

```json
{"id": "833c6cd1"}
```

```json
{"bytes":303,"description":"Red slime sprite","format":"png","generator":"test","height":32,"id":"833c6cd1f6e5","license":"CC0-1.0","model":"test","parent":"0b2fd1b5cf5a","request":{"parent":"0b2fd1b5cf5a","prompt":"make it red","type":"image"},"seed":0,"tags":["enemy"],"type":"image","versions":["0b2fd1b5cf5a"],"width":32}
```

### asset.use

Copies an asset into the project and records it in `library.json`. The path keeps the asset's
format: a `.png` stays a `.png`. An image is checked against the storyboard's palettes and
budgets that cover the path, as with `asset.generate`'s `path`, and the reply lists any
`problems`. Music gets its settings beside it, and with `stems` its stems as layers (see
[music](#music)). A recipe made of other models comes with them: each is copied into a `parts`
folder beside it, named by its ID (`props/parts/193f1c58e2f7.model.json`), recorded in
`library.json` and listed in the reply's `parts`, and the copy's model parts name those paths;
the material files it names go in the same folder. A material comes with its textures, copied
beside it as `<name>_albedo.png` and so on and listed in `parts`. Needs: `read`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The asset, or the start of its ID |
| `path` | string | required | Where in the project |
| `loop` | boolean | false | Music: loop it in its settings |
| `stems` | boolean | false | Music: also copy its stems into a folder named after `path`, and make the settings play them together |

```json
{"id": "19b7f428", "path": "ui/heart.png"}
```

```json
{"path":"ui/heart.png"}
```

```json
{"id": "bce0fcbc", "path": "music/boss.wav", "stems": true, "loop": true}
```

```json
{"files":["music/boss/drums.wav","music/boss/drums.audio.json","music/boss/pads.wav","music/boss/pads.audio.json","music/boss.audio.json"],"path":"music/boss.wav"}
```

```json
{"id": "9552a4cb", "path": "props/picnic.model.json"}
```

```json
{"parts":["props/parts/193f1c58e2f7.model.json"],"path":"props/picnic.model.json"}
```

### asset.add

Adds a project's `.png`, `.bmp`, `.wav`, `.ogg`, `.mp3`, `.model.json`, `.glb` or
`.standard_material.json` file to the library, with its `description`, `tags`, `license` and `author`, and records it in
`library.json`. A [model recipe](scene-format.md#model-recipes) must build as written and name no
texture files, whose paths are a project's, and a `.glb` model must hold its own buffers and
images; models are kept with what [`model.inspect`](#modelinspect)'s brief form gives: `size`,
`triangles`, `pivot`, `parts` and `points`. A file the library already holds keeps its record,
with the new tags added; a sound added again as music becomes music. A file the project took
from the library (as `library.json` says) and changed since is a new version of that asset: its
`parent` is the one it came from, and its description, tags, license and author are that one's
unless the call gives them, and the reply's `used_by` lists the recipes made of the version
before, which [`asset.refine`](#assetrefine)'s `parts` moves to it. A recipe made of other model
files ([model parts](scene-format.md#model-recipes)) goes in with them: each must be a `.glb` or
`.model.json` file, and goes in first where the library lacks it (as a new version of the asset
`library.json` says it came from, or described as a part of the recipe, with its tags, license
and author); the library's copy of the recipe names each by its library ID
(`"asset:<id>.glb"`), since the project's paths mean nothing elsewhere, and the reply's
`model_parts` gives each file's ID. The [material files](scene-format.md#material-files) a
recipe names, and a material's textures (`.png`, `.bmp` or `.jpg`), go in the same way and are
listed in `model_parts`. A model added with `checks` ([model
checks](scene-format.md#model-checks): size, pivot, triangles, materials, nodes, bones,
animations) must pass them, failing at `/checks/...`; the library keeps them, every new version
must pass them unless the call gives new ones (`/path: it fails the checks of the version
before: checks/nodes/0: ...`), and `library.json` keeps them beside the file for
[`asset.check`](#assetcheck). A recipe's own `checks` hold as well. Music is measured, keeping
the facts its author gives (see [music](#music)), and a track comes with its stems. A model in
another format is imported (see [importing models](#importing-models)). Needs: `read`,
`filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `path` | string | required | The file; a track's full mix |
| `description` | string | the last version's | A sentence for agents to read instead of the file; required for a file that isn't a new version |
| `tags` | string[] | | Words to find it by |
| `license` | string | | Its license, such as `CC0-1.0` |
| `author` | string | | Who made it |
| `type` | string | by the file | `music` for a track; `stems`, `bpm` and the rest imply it |
| `bpm` | number | measured | Music: its tempo, as its author gives it |
| `key` | string | measured | Music: its key, such as `"D minor"` |
| `bar_beats` | integer | 4 | Music: beats per bar |
| `beat_count` | integer | the whole beats in it | Music: its length in beats |
| `stems` | object | | Music: its stems by name (lowercase letters, digits, `_` and `-`), each a sound file within a second of the mix's length, such as `{"drums": "music/stems/drums.wav"}`; up to 32 |
| `checks` | object | the last version's | A model: what it and its versions must be, as a recipe's [`checks`](scene-format.md#model-checks) |
| `cleanup` | object | the last version's | A model: import it cleaned up with [`model.cleanup`](#modelcleanup)'s options (`up`, `scale`, `height`, `pivot`, `triangles`, `uvs`, `replace_uvs`, `delight`, `collision`, `max_hulls`) |
| `review` | boolean | false | A model: review it as [`asset.review`](#assetreview) does once kept, recording the verdict; the reply's `review` is its result |

```json
{"path": "ui/heart.png", "description": "Red heart icon, 8x8", "tags": ["ui", "health"], "license": "CC-BY-4.0", "author": "Mira"}
```

```json
{"height":8,"id":"19b7f428aefb","type":"image","width":8}
```

```json
{"path": "delivery/boss.wav", "description": "Boss fight, drums and pads.", "author": "Ana", "license": "CC-BY-4.0", "bpm": 140, "key": "E minor", "stems": {"drums": "delivery/boss_drums.wav", "pads": "delivery/boss_pads.wav"}}
```

```json
{"beat_count":16,"bpm":140,"id":"bce0fcbcf493","key":"E minor","seconds":6.857,"stems":["drums","pads"],"type":"music"}
```

The game's copy of a bench, its seat made deeper by hand:

```json
{"path": "props/bench.model.json"}
```

```json
{"id":"193f1c58e2f7","parent":"edc8a0716505","size":[1.2,0.45,0.45],"triangles":36,"type":"model"}
```

A picnic set made of that bench:

```json
{"path": "props/picnic.model.json", "description": "Pine picnic table with a bench on each side", "tags": ["prop"], "license": "CC0-1.0"}
```

```json
{"id":"9552a4cbc07f","model_parts":{"props/bench.model.json":"193f1c58e2f7"},"size":[1.2,0.75,1.65],"triangles":84,"type":"model"}
```

#### Importing models

Models made in other tools, bought from asset stores or drawn by a team's own artists go into
the library as generated ones do. A `.gltf`, `.obj`, `.fbx` or `.blend` file (a `.blend` file
through the artist's own Blender, with the `build` capability; see
[Blender models](scene-format.md#blender-models)), or a `.glb` file with `cleanup`, is loaded as
[`Model3D`](scene-format.md#models) loads it and kept as the self-contained `.glb` file
[`model.cleanup`](#modelcleanup) writes, cleaned up first with `cleanup`'s options (a storyboard
triangle budget covering the file's path applies unless `triangles` is given). The record keeps
the file's name as `source`, the SHA-256 of its bytes as `source_sha256` and the `cleanup`;
`library.json` keeps the hash
beside the file's path. When the file changes, [`asset.check`](#assetcheck) says so, and adding
it again keeps a new version, imported with the last one's cleanup, description, tags, license
and author unless the call gives others. The reply adds `source`, `cleanup` (what the cleanup did,
as `model.cleanup` returns it: `triangles` before and after, `pivot`, `unwrapped`, `collision`
and the rest) and, with `review`, the review. An import with no `license` lists a problem, so
an agent asks where the file came from. Errors in the options point into `/cleanup`
(`/cleanup/height: give scale or height, not both`), and a file that doesn't load at `/path`;
`cleanup` on a file that isn't a model, or on a recipe, is refused at `/cleanup`.

From [examples/imported-assets](../../examples/imported-assets/), a crate exported from a CAD
tool in centimeters with z up:

```json
{"path": "props/crate.obj", "description": "A wooden shipping crate.", "tags": ["crate", "prop"], "author": "Ana", "license": "CC-BY-4.0", "review": true, "cleanup": {"up": "z", "scale": 0.01, "pivot": [0.5, 0, 0.5], "collision": "convex"}}
```

```json
{"cleanup":{"collision":{"convex":1},"pivot":[0.5,0.0,0.5],"triangles":[12,12],"unwrapped":1},"id":"4a3332c29ac8","review":{"holes":0,"note":"no providers.json, so no model looked at the views","recorded":true,"size":[1.0,0.8,1.0],"triangles":12,"verdict":"accepted","views":4},"size":[1.0,0.8,1.0],"source":"crate.obj","triangles":12,"type":"model"}
```

After the artist makes it taller and saves over the file:

```json
{"path": "props/crate.obj"}
```

```json
{"cleanup":{"collision":{"convex":1},"pivot":[0.5,0.0,0.5],"triangles":[12,12],"unwrapped":1},"id":"58f44d35716b","parent":"4a3332c29ac8","size":[1.0,1.2,1.0],"source":"crate.obj","triangles":12,"type":"model"}
```

### asset.feedback

Records whether an asset did the job and why, from an agent, a playtest or a check. The library
keeps an asset's last 20. Checks record their own: `storyboard.check` when an image is put in a
project or [`asset.check`](#assetcheck) runs, and `asset.check` for how scenes show it, each
only when its result changes. Feedback moves the asset in [`asset.search`](#assetsearch), keeps
assets rejected more than accepted out of `asset.generate`'s candidates, and its reasons go into
later prompts for assets like it. Needs: `read`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | required | The asset, or the start of its ID |
| `verdict` | string | required | `accepted` or `rejected` |
| `reason` | string | | What worked or what was wrong, in a few words; up to 300 characters |
| `source` | string | `agent` | Who judged it, such as `playtest` |

```json
{"id": "19b7f428", "verdict": "rejected", "reason": "too small to read on a phone"}
```

```json
{"id":"19b7f428aefb","rejected":1}
```

Errors, with `data.path` pointing at the param: an unknown generator with `-32001` and the
closest name; no generator for the type, several and none named, or one that makes no such type,
with `-32001` or `-32002`; a size for a sound, `seconds` for an image, or a `path` of the wrong
type with `-32602`; an unknown or ambiguous ID with `-32001` or `-32002`; a path outside the
project with `-32003`; and, in a session that runs tests, any write to the library with
`-32003`. When `path` fails after the asset was made, the error's `data.id` names it, for
`asset.use`.

```json
{"code":-32001,"data":{"path":"/generator"},"message":"/generator: no generator named \"tset\"; did you mean \"test\"?"}
```

### asset.check

Checks the files the project took from the library (those `library.json` lists) as its scenes
show them, and records what it finds as each asset's [feedback](#assetfeedback), so search,
candidates and later prompts learn from it with no agent asking. [`test.run`](#testrun) runs it
on every whole-project run. Needs: `read`, `filesystem`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `scenes` | string array | every scene that draws one | The scenes to look at |
| `ticks` | integer, 0 to 600 | `0` | Ticks each scene runs before it is looked at |

Each scene opens in a session of its own that writes nothing, and its frame is summarized as
[`frame.summary`](#framesummary) does with `contrast`. A scene draws a library file when it
names it, or names a file that does (a prefab, sprite frames, a tile set, a theme), up to four
files deep. Where a sprite, tile map layer, particle emitter or control draws one, it is
checked:

- hard to see: its edge has less than 1.5:1 contrast with the colors around it;
- drawn at a quarter of its size or less, where a smaller image would look the same and cost
  less memory and download.

Images are also checked against the storyboard's palettes and budgets that cover their path,
models against the budgets that cover theirs, and models against the [checks](scene-format.md#model-checks) `library.json` keeps with them,
which needs no library: such a problem has the `check`'s JSON Pointer into `library.json`
(`/assets/props~1lamp.model.json/checks/nodes/0`), and `test.run` fails at it. A file
[imported](#importing-models) into the library that changed since is a problem too ("changed
since it was imported; asset.add it again to keep the change as a new version"), which
`test.run` lists as advice.
An asset with a problem is recorded `rejected`, the reason its first problem and the scene, and
one that shows clearly everywhere it shows is recorded `accepted`; an asset that doesn't show
gets nothing. A result the same as the last from that check isn't recorded again, and a session
that runs tests records nothing. Without a library on the machine, or for files from another
machine's library, it still reports.

The result counts the assets `checked` and `scenes` opened, and lists `problems`, each with the
asset's `id` and `path`, the `scene` and `entity` where it was seen (none for a storyboard
problem), and the `message`; a scene that doesn't open is a problem with its `scene` and
`message`. From [examples/asset-library](../../examples/asset-library/), a red slime with a dark
outline on a night level:

```json
{}
```

```json
{"checked":3,"problems":[{"entity":"red_slime","id":"833c6cd1f6e5","message":"hard to see: its edge has 1.2:1 contrast with the darker colors around it","path":"art/slime_red.png","scene":"levels/night.scene.json"}],"scenes":1}
```

### asset.style

Drafts edits that refine the storyboard's [style section](storyboard-format.md#refining-the-style-from-accepted-assets)
from the library assets the project uses (those `library.json` lists, each asset once) that a
person or agent last judged `accepted`; a check's verdict doesn't count. They are returned as
`edits` that [`storyboard.edit`](#storyboardedit) takes as they are, with `accepted`, the count
of assets read. Change what should differ before passing them on; nothing is written.

- Palettes: a `palette` covering an accepted image gains the colors it uses that the palette
  lacks (at most 16 a call), named in words; with no palette at all, `palette/main` takes the
  colors of images drawn in at most 16 flat colors, with `tolerance` 8, linked to their folders.
- Budgets: `triangles` and `texture_size` where no budget sets them for an accepted model or
  image, the most an accepted one has rounded up (two significant digits, a power of two), on
  the budget for everything, else a new `budget/assets`.
- References: a `reference/<file name>` for each accepted asset with a reason that no reference
  links, the description as its name and the reason as its summary.

Takes no params. Needs: `read`, `filesystem`. From [examples/asset-style](../../examples/asset-style/),
a cafe with a tone and nothing else, after a stool, a cup and a sign were accepted:

```json
{}
```

```json
{"accepted":3,"edits":[{"id":"palette/main","set":{"colors":{"dark_green":"#2a3a30","light_orange":"#e8d8b0"},"links":["art"],"name":"Main palette","summary":"The colors of the accepted images.","tolerance":8},"version":null},{"id":"budget/assets","set":{"name":"Asset budgets","summary":"What the accepted assets need at most.","texture_size":32,"triangles":96},"version":null},{"id":"reference/sign","set":{"links":["art/sign.png"],"name":"A chalkboard sign","summary":"two flat colors, a thick frame"},"version":null},{"id":"reference/cup","set":{"links":["props/cup.model.json"],"name":"A cup","summary":"reads at a glance on the counter"},"version":null},{"id":"reference/stool","set":{"links":["props/stool.model.json"],"name":"A cafe stool","summary":"eight-sided parts, flat oak and steel"},"version":null}]}
```

### asset.review

Reviews a model as a person would before it goes into a game: checks its geometry, draws it from
every side headless and asks a vision-capable model whether the views show what was asked for.
A library model's verdict is recorded as its [feedback](#assetfeedback), source
`asset.review`, so search, candidates and later prompts learn from it. Needs: `read`,
`filesystem`, `network`.

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `id` | string | | A library model, or the start of its ID |
| `path` | string | | A project model; with `id`, where the library model will go, whose budgets it is held to |
| `request` | string | what it was generated from, else its description | What it should be |
| `views` | integer, 1 to 8 | `4` | How many views round it |
| `size` | integer, 64 to 1024 | `256` | Each view's width and height in pixels |
| `out` | string | | A project folder to write the views to, as `view-1.png` and on |
| `ask` | boolean | when `providers.json` names a provider | Whether to ask a vision model |
| `role` | string | `""` | The role or provider in `providers.json` to ask |
| `record` | boolean | `true` for a library model | Whether to record the verdict as feedback |

Give `id`, `path` or both. The checks:

- errors: the storyboard's [budgets](storyboard-format.md#checks) that cover the path (triangles,
  texture size and `texel_density`, the texels a meter of its albedo textures, from half to twice
  the budget's) and the [checks](scene-format.md#model-checks) the library keeps with the asset;
- warnings: a size outside 1 cm to 100 m on its largest side, holes (loops of edges only one
  triangle uses, after corners closer than a hundred-thousandth of its size are joined) and
  triangles with no area.

The views circle the model from 20 degrees above, the first from its front's right, framed by
its bounds on a plain backdrop and lit by a key and a fill light that turn with the camera. They
are drawn on the software device, so they are the same pixels on every machine and asking again
about the same model is the same request, which a replay file answers. The model is sent the
views, the request and what the checks found (size, triangles, errors and warnings), and returns
whether the model `matches` and its `problems`, each with the view that shows it; a problem
naming no real view is counted in `unverified` and left out.

The reply has the `verdict` (`rejected` when there are errors or the model says it doesn't
match, else `accepted`), `errors` and `warnings` (left out when empty), the `size` in meters,
`triangles`, `holes`, `texel_density` (for textured models), `views` (the paths written, or the
count), `review` (`matches`, `problems`, `unverified` when not 0, the `model` that answered, and
`replayed` when a replay file answered), a `note` when no model was asked, and `recorded` when
feedback was recorded. Without `providers.json` and with no params asking for a model, it makes
the checks and the views and notes that no model looked; asking with no request to give it fails
at `/request`. From [examples/model-review](../../examples/model-review/), an oak chest asked to
have brass hinges:

```json
{"id": "ec2f563f549a", "request": "An oak chest with brass hinges on its lid", "out": "review/chest"}
```

```json
{"holes":0,"recorded":true,"review":{"matches":false,"model":"vision-model","problems":[{"problem":"The lid has no brass hinges; its back edge is plain wood.","view":2}]},"size":[1.04,0.64,0.64],"triangles":24,"verdict":"rejected","views":["review/chest/view-1.png","review/chest/view-2.png","review/chest/view-3.png","review/chest/view-4.png"]}
```

### asset.sync

Puts the assets the project's `library.json` names in the [team's library](#team-sharing)
where it lacks them, with the versions they were refined from and the requests that made them,
so teammates find them. Generated, refined and added assets go there by themselves; this is for
those made before the team was set up. Fails with `-32001` when no team is named. Needs: `read`,
`filesystem` (and `network` for a library server).

| Param | Type | Default | Meaning |
| --- | --- | --- | --- |
| `all` | boolean | `false` | Every asset in the machine's library instead |

The reply names the `team` and lists the IDs `shared`:

```json
{}
```

```json
{"shared":["9d1bc8586210"],"team":"team"}
```

## Adding a command

Register it in `engine/command/src/builtin.cpp` (or a registry of your own) with a name, a short
description, its capabilities, an `Effect` and a params schema with
`"additionalProperties": false`, add a test to `tests/test_command.cpp`, and add a section to this
page. See [protocols](protocols.md).
