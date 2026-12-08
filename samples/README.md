# Sample games

Whole games made with SlashEngine, each a project with its own C++ code, scenes and headless
tests. Where [examples/](../examples/README.md) show one feature each, these show a game put
together the way an agent builds one: components and a system in `src/`, the world in
`scenes/`, input actions in `project.json` and `.test.json` tests that play it.

`ctest --preset dev -R sample_` checks each one as an agent would: `slash-cli project validate`,
`slash-cli build`, `slash-cli test` and a headless run of its main scene. Their code builds into
`game.so`, so these tests run on macOS and Linux.

| Sample | What it shows |
| --- | --- |
| [paddle-rally](paddle-rally/README.md) | Two paddles and a ball: a player or the computer on each side, scoring, a label for the score, and tests that play a match |
| [firefly-garden](firefly-garden/README.md) | A gardener catching drifting fireflies before a ghost catches the gardener: four-way movement, pickups that go dark, a chaser that wakes late, winning and losing, and tests that set up a win with `component.set` |

Play one in a window, or export it:

```bash
cd samples/paddle-rally
slash-cli build
slash-cli run --scene scenes/main.scene.json
slash-cli export <preset>
```
