# Realistic faces

Status: current · Updated: 2026-12-30

Reference for the scan-based realistic face pipeline ([design](../realistic-face.md)).

## Data

Realistic heads build on two permissively licensed datasets pinned in
`cmake/data.json` and listed in [THIRD_PARTY.md](../../THIRD_PARTY.md):

| Package | License | Role |
| --- | --- | --- |
| `ict-facekit-light` | MIT | Face mesh, 100 identity modes, live expressions, interior parts and 68 Multi-PIE landmarks |
| `momentum-human-rig` | Apache-2.0 | Full head, ears, neck and skull topology (`lod1.fbx`), head identity modes and skeleton weights |

Install both packages on demand into `~/.slash/data/` (or `$SLASH_DATA_DIR`):

```sh
slash-cli data list
slash-cli data install face
```

Each download is unpacked into a `.partial-<name>` staging folder, verified
against both its archive SHA-256 and its unpacked license file SHA-256, marked
with `.slash-installed`, and renamed into place. A cut-off or mismatched
download is removed and never used.

The same actions are exposed as commands: `data.list` and `data.install`
(`{"packages": ["face"]}` or individual package names, `force: true` to
reinstall).

When `SLASH_FACE_DATA=stand_in` is set (as in CI) or `SessionOptions::face_data`
is `"stand_in"`, `scene3d::face_base()` returns the deterministic in-code
stand-in head (`stand_in_base()`) without touching the network or disk. When no
source is installed and stand-in mode is not forced, `face_base(false)` falls
back to the stand-in head and logs one `face_data_missing` warning naming
`slash-cli data install face`.

## The standard head

*(Added in the joined base head milestone.)*

## Fitting

*(Added in the scan fitting milestone.)*

## Sliders

*(Added in the standard head layers milestone.)*

## Rendering

*(Added in the skin, eye, mouth and groom rendering milestones.)*

## The proof

*(Added in the proof milestone.)*
