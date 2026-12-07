# Firefly Garden

A gardener catches the fireflies over a night garden before the ghost catches the gardener, made
with nothing but gameplay code, a scene and tests.

- [src/garden.cpp](src/garden.cpp) registers four components and one system. `Gardener` walks
  with its four actions (WASD, the arrow keys or the left stick) and catches each `Firefly` it
  touches. A firefly circles its `home` at `drift` pixels and `spin` radians a second, and goes
  dark once caught. The `Ghost` wakes after `wake_after` seconds and floats straight at the
  gardener, slower than a walk. `Garden` counts the fireflies caught, ends the game as `won` when
  the last is caught or `lost` when the ghost touches the gardener, and writes it to its entity's
  `Label`.
- [scenes/main.scene.json](scenes/main.scene.json) is the 640 by 360 garden: the gardener on the
  left, the ghost on the right and six fireflies between them.
- [tests/garden.test.json](tests/garden.test.json) plays it headless: holding `move_right` walks
  the gardener, the ghost waits before it moves and catches a gardener who stands still, and
  catching every firefly wins (the test puts the gardener on each one with `component.set`).

```bash
slash-cli build                                   # compile src/ into .slash/gameplay/
slash-cli test                                    # {"failed":[],"passed":4,"tests":4}
slash-cli run --scene scenes/main.scene.json      # play it in a window
```

An agent changes the rules the same way: edit a field in the scene (the ghost's `speed` or
`wake_after`, a firefly's `drift`), add fireflies, or change the code, then `slash-cli build` and
`slash-cli test` again.
