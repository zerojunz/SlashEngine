# Realistic faces

Status: current · Updated: 2026-12-31

Reference for the scan-based realistic face pipeline ([design](../realistic-face.md)).

## Data

Realistic heads build on two permissively licensed datasets pinned in
`cmake/data.json` and listed in [THIRD_PARTY.md](../../THIRD_PARTY.md):

| Package | License | Role |
| --- | --- | --- |
| `ict-facekit-light` | MIT | Face mesh, 100 identity modes, live expressions, interior parts and 68 Multi-PIE landmarks |
| `momentum-human-rig` | Apache-2.0 | Full head, ears, neck and skull topology (`lod1.fbx`), 20 head identity modes and skeleton weights |

Install both packages on demand into `~/.slash/data/` (or `$SLASH_DATA_DIR`):

```sh
slash-cli data list
slash-cli data install face
```

Each download is unpacked into an exclusively acquired `.partial-<name>-*`
staging folder, verified against both its archive SHA-256 and its unpacked
license file SHA-256, marked with `.slash-installed`, and published under a
per-target file lock — including `force: true` reinstalls, which stage and
verify the replacement before swapping it under the lock — so an existing valid
install is preserved untouched if verification or replacement fails, and any
backup restoration failure is reported explicitly. A cut-off or mismatched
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
`scene3d::join_heads`, and `scene3d::build_face_base` extract the head and neck
bust from Momentum Human Rig (`lod1.fbx`), align ICT FaceKit Light's face mesh
to Momentum's head with landmark-initialized Horn similarity refined over 20
closest-point rounds, cut the skull around ICT's outer face border, bridge the
two loops with a multi-ring strip, smooth the band with 10 guarded relaxation
steps, and pack non-overlapping UVs across ICT's seam-preserving chart, the
bridge strip, and Momentum's existing UV charts (`xatlas::AddUvMesh`, 4096
resolution, 8-texel padding, no rotation).

- **Parts (11 surfaces in order):** `skin`, `eye_left`, `eye_right`, `teeth_upper`, `teeth_lower`,
  `gums`, `tongue`, `mouth`, `tear_film`, `eye_occlusion`, and `lash_strip`, preserving ICT's
  interior part topology and per-vertex correspondence. The joined `skin` surface is watertight
  across the ICT-to-Momentum bridge and retains four intentional anatomical boundary loops: left
  eye opening, right eye opening, mouth opening, and the bottom neck collar. Mouth-interior
  surfaces (`mouth`, `gums`, `tongue`) carry closed-mouth ray-traced ambient occlusion in vertex
  colors (`vertex_color_use_as_albedo = true`).
- **Modes:** 100 ICT identity modes (`ict_000..ict_099`) harmonically extended across the band via
  deterministic Jacobi-preconditioned conjugate gradients (`slash::conjugate_gradient`) with
  inverse-edge-length weights, 20 Momentum head identity modes (`mhr_head_00..mhr_head_19`)
  transferred by closest surface point (`SurfaceTree`) and band-blended by normalized distance, and
  56 live expressions across all parts (the 52 ARKit shapes plus `cheekRaiserLeft`,
  `cheekRaiserRight`, `pupilDilateLeft`, and `pupilDilateRight`, summing ICT's split
  `browInnerUp_L/R` and `cheekPuff_L/R`). Across all 120 identity modes at ±3σ, the joined bridge
  and Momentum skull/band have zero inverted triangles and stay below 1.5× edge stretch; ICT's
  interior face offsets are preserved verbatim from upstream `ict-facekit-light` (whose raw linear
  PCA basis can self-fold a small number of tight nostril/eyelid crease triangles at extreme ±3σ).
- **Weights & landmarks:** Skin weights walk Momentum's joint hierarchy onto the five humanoid
  head bones (`Neck`, `Head`, `Jaw`, `LeftEye`, `RightEye`) with anatomical pivots and inverse
  bind matrices, renormalized to 1.0; lower teeth, lower gums, and tongue weight to `Jaw`. The
  mesh is instanced on a dedicated `head` node bound to that skin. `landmarks` holds the 76
  standard landmarks (68 Multi-PIE + 8 head-anchored ear/skull landmarks).
- **Cache folder and key:** Cached via exclusively acquired per-process staging directories and
  per-target lock-serialized publication under `$SLASH_DATA_DIR/heads/<key>/` (default
  `~/.slash/data/heads/<key>/`) as `base.glb` (sparse morph targets), `base.shapes.json`
  (versioned by `kStandardHeadVersion`), and `regions.json` (populated in the standard head layers
  milestone). Existing valid caches are kept untouched without moving them aside, and replacement
  failures explicitly report any backup restoration error. `<key>` is the first 16 hex digits of
  the SHA-256 of canonical JSON
  `{"code":kStandardHeadVersion,"lod":1,"packages":[[name,sha256]...]}`. Cache reads validate the
  complete structural contract (drawable mesh node, five-bone skin names and parent hierarchy,
  mode order, positive finite float sigmas, and exact expression names) and rebuild invalid caches.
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
