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

When the pinned datasets are installed, `scene3d::read_ict`, `scene3d::read_mhr`,
`scene3d::join_heads`, and `scene3d::build_face_base` align ICT FaceKit Light's face mesh to
Momentum Human Rig's skull (`lod1.fbx`) with Horn's quaternion similarity solver, cut the skull
around ICT's face border, bridge the two loops with an angle-matched multi-ring strip, smooth the
band with 10 Laplacian steps, and pack non-overlapping UVs across ICT's chart, the bridge strip,
and Momentum's xatlas charts.

- **Parts (11 surfaces in order):** `skin`, `eye_left`, `eye_right`, `teeth_upper`, `teeth_lower`,
  `gums`, `tongue`, `mouth`, `tear_film`, `eye_occlusion`, and `lash_strip`. Mouth-interior surfaces
  (`mouth`, `gums`, `tongue`) carry ray-traced ambient occlusion in vertex colors
  (`vertex_color_use_as_albedo = true`).
- **Modes:** ICT's identity modes (`ict_000..`) harmonically extended across the band via
  deterministic Jacobi-preconditioned conjugate gradients (`slash::conjugate_gradient`), Momentum's
  head identity modes (`mhr_head_00..`) transferred by closest surface point (`SurfaceTree`), and
  56 live expressions (the 52 ARKit shapes plus `cheekRaiserLeft`, `cheekRaiserRight`,
  `pupilDilateLeft`, and `pupilDilateRight`, summing ICT's split `browInnerUp_L/R` and
  `cheekPuff_L/R`).
- **Weights & landmarks:** Skin weights map onto the five humanoid head bones (`Neck`, `Head`,
  `Jaw`, `LeftEye`, `RightEye`), renormalized to 1.0; `landmarks` holds the 76 standard landmarks
  (68 Multi-PIE + 8 ear/skull landmarks).
- **Cache folder and key:** Cached atomically under `$SLASH_DATA_DIR/heads/<key>/` (default
  `~/.slash/data/heads/<key>/`) as `base.glb` (sparse morph targets), `base.shapes.json`
  (versioned by `kStandardHeadVersion`), and `regions.json`. `<key>` is the first 16 hex digits of
  the SHA-256 of canonical JSON `{"code":kStandardHeadVersion,"lod":1,"packages":[[name,sha256]...]}`.
  `slash-cli` and `slash-mcp` install `exporter::installed_face_base_source()`; commands call
  `command::ensure_face_base(session)`, which invokes `data.install` once on first use when the
  session allows `network` and `build`.

## Fitting

*(Added in the scan fitting milestone.)*

## Sliders

*(Added in the standard head layers milestone.)*

## Rendering

*(Added in the skin, eye, mouth and groom rendering milestones.)*

## The proof

*(Added in the proof milestone.)*
