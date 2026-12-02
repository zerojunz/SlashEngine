# Keyframe animation

Keyframe animation and animation trees.

Status: current · Updated: 2026-11-27

Parts of this area are ported from [Godot Engine](https://godotengine.org) (MIT); see [THIRD_PARTY.md](../../THIRD_PARTY.md).

`engine/animation` is keyframe animation. A `.anim.json` file (`$cli schema animation`) holds
animations by name: a length, a loop mode (`none`, `linear`, `pingpong`) and tracks. A value track's
`path` names a component field or part of one (`Sprite2D/modulate/a`, `Transform2D/position/y`) and
its keys are values with interpolation and easing; an event track emits a world event at
each key. The `animation_player` system (priority 900, before `animated_sprite_2d`) plays each
entity's `Animator` on its own components, through `ComponentType::assign`, so any reflected field
animates, a game's own included; a track with a `target` acts on the entity the player's `targets`
maps it to, and `animation::check_players` (run by `scene validate` and exports) catches targets
missing from `targets`. A library can also be a model file, and an animation can come `from` a
model's animation, posing the entity's model (see Rendering's skinned meshes). Keys are passed
after where playback was, up to and including where it got to. `animation.eval`
returns a track's values at given times; `examples/keyframe-animation` plays a walk cycle and a hit.
An animation `from` a model takes a `speed` and `layers` (`animation::AnimationLayer`: a weight, an
amplitude, bones' scale, shift and held angles and added waves, the pieces of a creature's motion),
which `resolve_clip` bakes into `Animation::layered`, a model of one animation keyed 60 times a
second that players and trees pose from; `animation.edit`
(`engine/command/src/animation_layers.cpp`) writes them with undo, and `animation.preview` and
`animation.tune` take a `library` in place of a creature, measuring a humanoid's gait from its feet
and tuning a layer of its own. `examples/animation-tuning` tunes a hero's walk this way too.
Cinematics use timeline tracks: a `"type": "bezier"` track eases one number along its keys'
`in` and `out` handles (`bezier_value`), an `"animation"` track
starts and stops the animations of another `Animator` it targets (`play_started` in
`src/player.cpp`, `[stop]` stopping it; trees through `play_animation_track` in
`src/tree_system.cpp`), a value track that sets `Camera3D/current` cuts to that camera
(`make_current_camera`), and an animation's `markers` name times. `animation.seek`
(`animation::seek`) moves a player to a time or marker and sets what its tracks, and the players its
animation tracks start, set there with `update_only`; events wait for playback. An `"audio"` track
starts its keys' streams on the audio player it targets
(`src/audio_tracks.cpp`: the streams each player and tree track keeps playing, and the ending
process with its blended volumes); the audio module plays them on a polyphonic voice of the player's
own through `world::set_audio_track_sound` (`slash/world/audio_tracks.hpp`), since animation doesn't
depend on audio, and `audio.state` counts them as `track_streams`. `examples/cinematics` plays an
intro and `examples/cinematic-sound` its sounds.

`AnimationGraph` is a `.animtree.json` file (`$cli schema animtree`;
`tree.hpp`) of blend tree, animation, Blend2/3, Add2/3, Sub2, OneShot, TimeScale, TimeSeek,
Transition, BlendSpace1D/2D and StateMachine nodes, played with the animations of the component's
`libraries` by the `animation_tree` system (priority 910). `src/tree_run.cpp` runs the nodes
and the state machine playback's travel, keeping what they need in the
component's `state` (a state machine's playback as an object) and reading `parameters`;
`src/tree_system.cpp` holds the caches, blending and root motion, and hands
model poses to `scene3d` through the clip source, ahead of the `Animator`'s. Weights
compare in float (`is_zero_approx(float)` in `src/internal.hpp`).
State machine transitions' `advance_expression`s are expressions (`slash/core/expression.hpp`),
reading the file's `variables` and `triggers` as parameters.
`animation.tree` lists a tree's parameters and what plays, `animation.set_parameters` sets them,
and `check_trees` backs `scene validate` and exports; `examples/animation-tree` points a waving
arm.

IK is a set of skeleton modifiers (`engine/scene3d/src/ik.cpp`: two-bone, FABRIK, CCD and Jacobian
solvers, with cone joint limits). `TwoBoneIK3D`, `FabrikIK3D`, `CcdIK3D` and `JacobianIK3D`
components on a drawing entity or its `Transform3D` children turn the model's bones after `pose_of`:
`apply_modifiers` runs them where poses are made (drawing and `skeleton.get`), with targets and
poles placed by the caller so drawing between ticks moves them smoothly. A two-bone or deterministic
modifier solves from the pose each time; the others carry their chains from tick to tick from frame
to frame, in a `ModifierState` in the world's context that the `skeleton_modifiers` system (priority
920, added by `animation::add_systems`) steps once a tick and `apply_modifiers` only shows. Angles
go through `slash::atan2` and `cos_sin` and scene3d builds with `-ffp-contract=off`, so chains
converge the same everywhere. `check_modifiers` backs `scene validate`; `examples/ik` reaches with
an arm. `BoneLookAt3D` and `BoneCopy3D` are in `src/bone_constraints.cpp` (the look-at with limits,
damping and flip detection, and `BoneConstraint3D`'s copies by axis), run after the chains; a look's
easing over `duration` is kept in the `ModifierState` and stepped with tween equations
(`slash/core/easing.hpp`, Penner's, through `slash::cos_sin`, `exp` and `ln`).

Ragdolls simulate bones with `SimulatedBone3D`
(`engine/scene3d/src/physical_bones.cpp`, `run_simulator` in `ik.cpp`, and the `Kind::Bone`
bodies and `sync_bone_joints` in `engine/physics3d`). The simulator is a skeleton modifier.
`physical_bone_links` works out each physical bone's mode (follow, simulate or off) and the body
its joint holds it to, and reaches physics3d through `world::set_physical_bone_linker`, since
physics3d doesn't depend on scene3d. The `skeleton_modifiers` system makes simulating bodies
`top_level` and moves following ones to their bones before the physics step moves them as
kinematic bodies; `apply_modifiers` puts simulating bones where their bodies are.
`examples/ragdoll` lets a waving arm go limp.

Characters' and creatures' own ragdolls are SlashEngine's, after Unreal's physics assets and
Physical Animation component: a `.ragdoll.json` profile (`slash/world/ragdoll.hpp`,
`engine/world/src/ragdoll.cpp`; `$cli schema ragdoll`) names each bone's body, joint and muscle
over its file's `defaults`, with its balance, hit reactions and getting up, and an instance's
`overrides` are a merge patch over it (`world::merge_patch`). `Ragdoll3D`'s system
(`engine/scene3d/src/ragdoll.cpp`, priority 915) keeps a simulator and a `SimulatedBone3D` per
bone, sets each body's `PhysicalBoneDrive` from its state (animated, active, limp, getting
up), weakens hit bones and those under them, makes a ragdoll that leans past its balance limp,
and once it lies still moves the entity to it and plays its get-up animation;
`skeleton_modifiers` keeps the animated pose in `world::PhysicalBoneTargets` before the
simulator replaces it, and physics3d's `apply_drives` (`src/drives.cpp`) turns and pins
simulating bodies toward it as implicit springs, a local drive pushing its parent back as hard.
`Ragdoll2D` (`engine/physics2d/src/ragdoll.cpp`, priorities 940 and 955) does the same over a
cut-out's `Transform2D` tree with `RigidBody2D`s, `Collider2D`s and `PinJoint2D`s, telling
the animation's pose from where physics left each bone. `ragdoll.generate`, `ragdoll.hit` and
`ragdoll.tune` (`engine/command/src/ragdoll.cpp`) make, hit and tune them; `generate_ragdoll`
fits a profile to a skeleton's skin or a 2D tree, or, given a character's `world::Anatomy`
(`RagdollOptions::anatomy`; `ragdoll.generate`'s `fit`), to the anatomy's bones each body's bone
carries, keeping the skin's mass. `examples/ragdoll-profiles` knocks a kid down.

Bone sockets are `BoneSocket3D` components (`engine/scene3d/src/bone_attachment.cpp`):
at the end of each `skeleton_modifiers` run, `place_attachments` poses each followed model
(`pose_of`, then `apply_modifiers`) and writes the attachment's `Transform3D`, parents first, so
bodies under it reach physics where the bone is. `check_attachments` backs `scene validate`;
`examples/bone-attachment` puts a sword in a waving hand.

## Motion matching

`MotionMatcher3D` plays a model's animations by motion matching, as Unreal's Motion Matching
(`slash/animation/motion_matching.hpp`). `build_motion_database` samples every frame of its
`animations`, 30 a second, into features: each of its `bones`' place and speed in the `root`
node's space, then for each of `trajectory_times` where the root will be and which way its +z
will face, on x and z, in its space now. Past a looping animation's end the root goes on from where
the loop left it; a frame whose path runs past the end of one that doesn't loop is left out. Each
group of numbers (a bone's places, its speeds, the path's places, its facings) is scaled by its
spread over the frames, and the pose's and the path's by how many numbers each has, so at
`pose_weight` and `trajectory_weight` 1 they count alike. `motion_query` makes the features asked
for: the pose of the frame playing, and the path of moving at `velocity` from now on, facing
`facing` (zero: the way of `velocity`, or +z standing). `motion_search` finds the nearest frames
by brute force, the sum of squares of the features' differences.

The `motion_matching` system (priority 905, between `animation_player` and `animation_tree`) moves
each active matcher's animation on, and every `search_interval` (or when nothing plays, or one
that doesn't loop ends) searches. The best frame plays on when it is the same animation within
0.2 seconds of where it is; otherwise the matcher blends to it from what played over `blend_time`
(`previous`, `previous_time`, `blend`). Its clips pose the entity's model as an `Animator`'s do,
after an `AnimationGraph`'s, with the root's weight 0, so the root stays at rest; its motion in the
tick, blended alike, is in `root_motion_position` and `root_motion_rotation` in the entity's space,
for the game to move the entity by. The database is kept for the matcher's settings and model and
built again when either changes. `motion_matching.get` shows the search, each match's cost and its
pose's part, and `examples/motion-matching` walks, runs, strafes and turns a walker. A pose that
matches its own animation closely can hold it against the path: raise `trajectory_weight`, or add
animations that go between.
