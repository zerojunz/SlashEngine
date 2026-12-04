# Aseprite import

An Aseprite file used as the artist saved it: [slime.aseprite](slime.aseprite) is a 16x16
slime of four frames (120, 120, 120 and 240 ms) with a `Body` layer, a `Face` group holding
`Eyes`, a `Hat` layer, tags `idle`, `squish` (ping-pong, looping) and `land` (frames 1 to
3, once), and a slice `Hat`. [calls.jsonl](calls.jsonl) asks what the file holds, then plays it.

- `aseprite.info` lists the size, frames and durations, layers, tags and slices, and the paths
  to name: `slime.aseprite` (the sheet of every frame), `slime.aseprite::Eyes` (one layer's
  sheet) and `slime.aseprite::slice/Hat` (a slice), and the animations.
- The `slime` entity's `Flipbook2D` plays `slime.aseprite`'s `squish` tag: there and back
  through the frames, the last one held twice as long (`frame` and `frame_progress` after 8 and
  30 ticks).
- Set to `land`, it plays frames 1 to 3 once and stops on the last (`playing` false).
- The `hat` entity's `Sprite2D` draws the `Hat` slice: that rectangle of the first frame.
- `asset.list` shows the file loaded as the slime's animations (`aseprite_frames`); a window's
  renderer loads it as the textures the slime and the hat draw too (`aseprite_texture`). Saving
  the file in Aseprite reloads both.

See [assets.md](../../docs/reference/assets.md#aseprite-files) and
[commands.md](../../docs/reference/commands.md#asepriteinfo).
