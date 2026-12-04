# Sprite sheets

One animation's frames made into an atlas and a `.frames.json`, then checked.
[main.cpp](main.cpp) works in the `game` project with a library of its own, using the built-in
`test` generator, so it needs no model or key.

- The slime's reference comes from `asset.generate`. `sprite.sheet` with `generate` makes a hop
  of four frames, each an `asset.refine` of the one before it with that frame's prompt, held to
  the reference's 19 colors and its dark outline (`outline`), and packs them into
  `sprites/slime.png` (2 by 2 cells of 16x16) and `sprites/slime.frames.json`. The reply lists
  each frame's library ID; its check measures the colors against the reference's.
- The hero's walk is an artist's sheet of four 12x16 frames, the third drawn three pixels too far
  right. `sprite.sheet` with `sheet` slices and packs it, and its check names frame 2 (and frame
  3, which jumps back): the silhouettes overlap by 33% and the center moved 3 px. The second
  draft, packed in its place, is `consistent`.
- `sprite.check` measures the hop again: against its first frame's colors the later frames
  drift, since the first uses only some of the palette; against the reference's palette they
  don't.
- The scene plays both with `Flipbook2D`; after 25 ticks at 6 frames a second the slime shows
  frame 2.

See [commands.md](../../docs/reference/commands.md#sprite-sheets).
