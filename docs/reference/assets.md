# Assets and hot reload

Asset loading and hot reload.

Status: current · Updated: 2027-01-02

`engine/asset` loads files by project path into shared, reference-counted handles
(`assets.load<json::Value>("data/tuning.json")`); `.json`, `.txt` and `.csv` load out of the box,
`canvas::add_asset_types` adds textures (`.png`, `.jpg`, `.bmp`, `.ktx2`), [Aseprite files](#aseprite-files) (`.aseprite`, `.ase`), `.frames.json`, `.material.json`,
`.particles.json` and `.tileset.json` files, `animation::add_asset_types` adds `.anim.json` files,
`text::add_asset_types` adds fonts (`.ttf`, `.otf`, `.font.json`), `audio::add_asset_types`
adds sounds (`.wav`, `.ogg`, `.mp3`), `.audio.json` and `.bus_layout.json` files, and games add types
with `add_type`. Sessions and games own an `asset::Assets`, and prefab files are read through it.
An asset also reloads when a file its loader read changes, such as a recipe's model parts.
`Session::poll_assets()` reloads changed files, updates prefab instances (keeping overrides) and
applies a changed `project.json`'s settings again; every command polls first, and `slash-cli run`
and `serve` poll between ticks. `asset.list` shows what is loaded and the bytes each holds
(`add_type`'s optional `bytes` function, else the file's size), and subscribers get
`asset.reloaded` events.

## Asset GUIDs, `.pak` archives and layered VFS

- **GUIDs (`slash/asset/guid.hpp`):** `asset::Guid` represents a 128-bit UUID derived
  deterministically from canonical project paths (`Guid::from_path`) using SHA-256 with UUID v5
  version/variant bits. `GuidRegistry` maintains a bidirectional `Guid <-> path` table with JSON
  serialization (`to_json` / `from_json`).
- **`.pak` archives (`slash/asset/pak.hpp`):** `PakWriter` and `PakReader` read and write the
  little-endian `SLPK` v1 binary archive format with per-entry and TOC Zstd compression
  (`PakCompression::Zstd` with automatic raw fallback when compression does not shrink an entry),
  per-entry and TOC SHA-256 verification, optional HMAC-SHA256 archive signing (supplying a
  `signing_key` or setting `require_signature = true` rejects unsigned archives), thread-safe random
  reads, GUID lookup (`read_by_guid`), and `open_stream`. `open_stream` streams directly from disk
  without buffering for uncompressed entries when `verify_hashes` is `false`, and buffers verified or
  Zstd-compressed entries in memory.
- **Layered VFS (`slash/asset/vfs.hpp`):** `asset::Vfs` mounts loose folders and `.pak` archives
  with integer priorities and optional path prefixes (higher priority wins; ties break by later
  mount). `Vfs::mount_data_directory(data_dir)` mounts `data/*.pak` (priority 10), loose `data/`
  (priority 50, development overrides), and `data/patches/*.pak` (priority 100, highest-priority
  patches); `runtime::Game` uses it automatically when opening a game's data folder.

## Async loading, memory budget and LRU cache

`Assets` is thread-safe for concurrent loads across worker threads with in-flight deduplication and
lock-free I/O outside cache locks. Call `set_job_pool(&pool)` and
`load_async<T>(path, LoadPriority)` to queue background loads ordered by priority
(`Critical > High > Normal > Low`) with best-effort cancellation (`AsyncHandle::cancel()` cancels
queued requests before start; a request already executing completes normally). When no pool is
attached or `pool.thread_count() == 0`, `load_async` completes synchronously for deterministic runs.
`set_budget(max_bytes)` retains loaded assets in an LRU cache up to `max_bytes`, automatically
evicting the least-recently-used cached entries when over budget (`evict_lru`, `stats`).

## Aseprite files

An Aseprite file (`.aseprite` or `.ase`) is used as the artist saved it: a sprite's texture and
its animations at once, reloaded on each save. `canvas::parse_aseprite` reads it by the format's
public specification: RGBA, grayscale and indexed sprites, layers and groups (hidden ones, their
opacity), raw, compressed and linked cels, tags and slices. Tilemap layers are left out and other
blend modes draw as normal; [`aseprite.info`](commands.md#asepriteinfo) lists such notes. A file
whose tags would play more than 1,048,576 frames in all is refused (`tag "<name>" plays too many
frames`), and a slice that runs past the canvas is cut to it.

As a texture (`Sprite2D.texture` and anything else that names one):

| Path | Texture |
| --- | --- |
| `hero.aseprite` | The sheet of every frame, its visible layers drawn over each other: frames of the canvas's size in rows of `ceil(sqrt(frames))` columns, left to right, then down |
| `hero.aseprite::Body` | The sheet of one layer, or of a group's visible layers; a hidden layer named this way still draws |
| `hero.aseprite::slice/Sword` | A slice's rectangle, from the frame of its first key |

As animations (`Flipbook2D.sprite_frames`), `hero.aseprite` (or `hero.aseprite::Body`, for one
layer's sheet) holds one animation per tag, its frames in its direction (`forward`, `reverse`,
`pingpong`, `pingpong_reverse`) played its repeat count, or looping when that is 0, and
`default` with every frame. Each frame shows for its own duration: the animations' `fps` is the
duration most frames have, and the others hold for a multiple of it (a `.frames.json` file's
`durations`). A file loads once per form and type, so a sheet and its animations are both kept.
`tests/test_aseprite.cpp` writes files by the specification and checks them;
`examples/aseprite-import` plays one.
