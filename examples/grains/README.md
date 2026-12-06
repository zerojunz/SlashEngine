# Grains

Glued grains on XPBD ([docs/reference/scene-format.md](../../docs/reference/scene-format.md#grains)).
[main.cpp](main.cpp) keeps four `.grains.json` recipes in memory and puts each on a `Grains3D`:

- **Sand** (`friction` 0.6, no glue) fills a column 1.6 m tall in a pit two meters wide and
  slumps into a heap 0.4 m high; friction holds its sides at about 30 degrees instead of
  flattening.
- **Bricks** (`friction` 0.3, `glue` reach 1.5, `attachment` start `dormant`) stand as one piece.
  `world::wake_grains_area`, which `damage.apply` at a point calls, wakes the grains within
  0.6 m of a point half a meter in front of the wall and throws them out the back at 3 m/s;
  they break off the dormant grains, and most fall to the ground while the rest of the wall
  stands.
- **Flesh** (`attachment` start `attached`, breaking at 0.25 m; soft, plastic glue that tears
  at 40% stretch) is a sphere held to a bone entity by `attach_to`. Yanking the bone 1.5 m up
  pulls every grain past its attachment's break, so the lump tears loose and falls. Its `look`
  draws each grain as three smaller points (`upres` 3, `world::grain_draw_points`).
- **Rot** (`infection` 3) spreads through a dormant log from one woken grain: a quarter of the
  log a third of a second later, all of it two seconds after that.
- **Clay** (`shape` `"model"`, look `surface`) fills the volume of a `.model.json` box 0.6 by
  0.4 by 0.4 m with 96 dormant grains, and draws as one smooth surface over them
  (`scene3d::grain_surface`) instead of a disc each.

The events the grains system emits are counted at the end: `grains_woke` for the blast and for
each tick the rot spread, and `grains_detached` for each tick flesh tore off the bone.
