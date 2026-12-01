# Motion matching

A walker that picks its animation by motion matching, as Unreal's Motion Matching.
[models/walker.gltf](models/walker.gltf) has a box for a body, feet and hips, and six animations
whose `Root` node carries the motion: `Idle-loop`, `Walk-loop` (1.5 meters a second along +z),
`Run-loop` (4), `StrafeLeft-loop` and `StrafeRight-loop` (1.5 along +x and -x, facing +z) and
`TurnLeft`, a quarter turn that doesn't loop. [main.scene.json](main.scene.json) gives the walker a
`MotionMatcher3D` and asks for a walk:

```json
"MotionMatcher3D": {
  "bones": ["Hips", "LeftFoot", "RightFoot"],
  "library": "models/walker.gltf",
  "root": "Root",
  "velocity": [0.0, 0.0, 1.5]
}
```

The matcher samples every frame of the animations 30 times a second into a database: each bone's
place and speed in the root's space, and where the root goes and which way it faces 0.2, 0.4 and
0.6 seconds on. Every tenth of a second it searches for the frame nearest the pose it is in and the
path its `velocity` and `facing` ask for, and blends there over 0.2 seconds. The root stays at
rest; its motion is in `root_motion_position` and `root_motion_rotation` for the game to move the
entity by.

[calls.jsonl](calls.jsonl) drives it the way an agent does over MCP or JSON-RPC, and
[results.jsonl](results.jsonl) holds the replies:

- After half a second, `motion_matching.get` with `database` lists the animations and their frames
  (205 in all; `TurnLeft`'s last 0.6 seconds are left out, as their path runs past its end) and
  finds the walk going on from where it is. `frame.capture` reads the body in the middle of the
  picture.
- Asked for 4 meters a second, it walks on: `motion_matching.get` shows why, the walk's own pose
  matching so closely (`pose_cost` 0.02) that the path's miss (the rest of `cost`) doesn't
  outweigh it.
- With `trajectory_weight` 2 the path counts more, and 8 ticks later it plays `Run-loop`, blending
  from `Walk-loop` (`previous`, `blend`).
- Asked to go left while facing +z, it strafes, moving 0.025 meters along +x a tick.
- The last `motion_matching.get` asks what it would do to face +x standing still: the turn.

Matching needs animations with the root's motion in them, and a library with ways to go between
them: here the walk and run share no frames, which is why the pose held the walk.
