# Crowd

A `Crowd3D` of 120 people walking between two rooms, as Unreal's Mass: the floor's navigation
map ([nav/rooms.navmesh.json](nav/rooms.navmesh.json)) is a 40 meter square split by a wall
along x = 0 that stops 6 meters short of its north side, so agents whose goal is on the other
side walk round the wall's end. [calls.jsonl](calls.jsonl) sends the calls an agent makes over MCP or
JSON-RPC and [results.jsonl](results.jsonl) holds the replies:

1. After one tick, `crowd.get` shows the agents placed on the map and sorted by their distance
   from the camera: near ones (within 30 m) moved this tick, while most middle (50 m), far
   (58 m) and culled ones wait their turn, every 4th or 16th tick, so they count as stopped.
2. Ten seconds on, every agent is walking at about its speed, some have reached their goals
   and picked others, and the first two agents' places, velocities and goals have moved on.
3. `component.set` lowers `count` to 30: the last 90 agents go at the next tick.

A `ModelInstances3D` on the crowd's entity would draw one instance per agent not culled.
`Crowd3D`'s fields are in [scene-format](../../docs/reference/scene-format.md#crowds).
