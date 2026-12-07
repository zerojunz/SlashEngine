# Grains commands

Grains placed, checked and previewed through commands
([docs/reference/commands.md](../../docs/reference/commands.md#grains)), as an agent drives them.
[calls.jsonl](calls.jsonl) sends these to `slash-cli rpc` and [results.jsonl](results.jsonl) holds
the answers:

1. `grains.check` runs each recipe alone: a loose block of glued, dormant **brick** keeps its
   height and its glue, while **sand** spreads into a heap.
2. `grains.place` builds a brick wall standing on a table and drops a block of sand beside it,
   each answering with how many grains and glue links it made.
3. The table is a `ParticleColliderBox3D`, the GPU particles' collider: the sand lands on it and
   stops there, as `grains.state` shows (its lowest grains a radius above the top, 0.1 m).
4. `damage.apply` at a point in front of the wall wakes the grains near the hit and throws them
   back, breaking their glue to the rest of the wall. The brick recipe's `vfx` hook plays
   `fx/dust.vfx.json` at the hit for the `grains_woke` event, as `wall_grains_woke`.
5. `grains.check` with no recipe checks every body in the scene, and `grains.preview` draws the
   sand's stage into `previews/sand.png`.
