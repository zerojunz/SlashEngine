# NPC perception

NPCs that see and hear, as Unreal's AI Perception. [main.scene.json](main.scene.json) has a
guard with a `Perceiver` and an `NpcAgent`, a player with a `PerceptionSource`, and a wall
between them. The guard's brain ([brains/guard.npc.json](brains/guard.npc.json)) gets what it
senses as its `sees` and `hears` facts:

```json
"goals": [
  {"name": "chase", "priority": 2, "want": {"caught": true}, "when": {"sees": true}},
  {"name": "search", "priority": 1, "want": {"hears": false}, "when": {"hears": true, "sees": false}}
]
```

Searching walks to the last noise it heard (`{"go_to": "$heard"}`), and chasing runs at what it
sees (`{"go_to": "$seen", "speed": 4}`). [main.cpp](main.cpp) needs no NPC code of its own: it
makes noises with `perception.noise`, as gameplay code would with `npc::make_noise`, and prints
where the guard is and what it is doing every half second ([expected.txt](expected.txt)):

- The player is in front of the guard, inside its sight, but `perception.check` says the wall
  blocks it and names the wall.
- A stone lands 6.3 meters to its right. With a `hearing_range` of 6 it doesn't hear it; thrown
  harder (`loudness` 1.5) it does, and goes to look.
- On the way it sees past the wall, drops the search and runs at the player.
- `events.read` has the `perception_heard` and `perception_seen` events and the goal changes.
