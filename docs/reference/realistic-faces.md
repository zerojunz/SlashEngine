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

A `"standard"` `.face.json` builds its rest head in four additive layers (`scene3d::build_standard_head`),
then attaches the 56 live expression shapes:

1. **`identity`:** Weights in standard deviations (`σ`) over the base's 120 identity modes
   (`ict_000..099`, `mhr_head_00..19`, or `mode_00..07` on the stand-in).
2. **`regions`:** 147 anatomical sliders across 11 families in real units (`mm` or `deg`), computed
   once per head base by `scene3d::build_region_sliders` and cached in `regions.json`. Each slider
   solves for the minimum-norm mode direction that moves its measurement by 1 unit while holding
   sibling measurements in its family still (within 0.2 units over its verified `±safe_limit`
   operating bound), masked to its region with a 15 mm cosine falloff. `sigma` stores the
   statistical Jacobian norm `sqrt(Σ (∂m/∂w_i)²)` in the slider's unit; `safe_limit` stores the
   verified both-sign decoupled and float32 non-inverting bound separately. Sliders whose region
   has no active mode on the base (such as ears on the stand-in) have `sigma = 0` and report
   `unavailable: true`.
3. **`drags`:** Landmark targets `{"landmark", "offset_mm": [x, y, z]}` solved by regularized
   least squares (`+ 0.01 |w|²`) in shape-mode space and clamped to keep skin triangles
   non-inverted in float32; unreachable drags report `remaining_mm`.
4. **`sculpt`:** A `.glb` holding one morph target per surface on the base vertex count. Its
   95th-percentile residual orthogonal to the identity modes is reported as `out_of_space_mm`.
5. **`asymmetry`:** Deterministic splitmix64 `±0.5σ` offsets on paired left/right sliders applied
   after `drags` and `sculpt`.

Every slider and identity mode has a nominal range of **±3σ** (`[mean - 3σ, mean + 3σ]`). Pushing
past ±3σ still builds and emits one warning per offending control naming its JSON Pointer and
distance in `σ`. Use `face.inspect` to read real-unit measurements, ranges, drag residuals,
warnings and optional 76 standard landmarks.

| Family | Count | Sliders (mm unless marked `deg`; `_l`/`_r` pairs count two) |
| --- | ---: | --- |
| `forehead` | 4 | `forehead_height`, `forehead_slope` (`deg`), `forehead_width`, `forehead_curve` |
| `brow_ridge` | 5 | `brow_ridge_projection`, `brow_ridge_height_l/_r`, `glabella_projection`, `brow_ridge_width` |
| `temples` | 4 | `temple_hollow_l/_r`, `temple_width_l/_r` |
| `eyes` | 23 | `eye_spacing`, plus `_l/_r`: `eye_height`, `eye_depth`, `eye_width`, `eye_opening`, `canthal_tilt` (`deg`), `lid_fold`, `lid_hood`, `lid_crease_height`, `lower_lid_fullness`, `inner_corner_height`, `tear_trough_depth` |
| `nose` | 21 | `nose_bridge_height`, `nose_bridge_width`, `nasion_height`, `nose_root_width`, `dorsum_hump`, `dorsum_width`, `nose_length`, `tip_projection`, `tip_rotation` (`deg`), `tip_width`, `tip_bulb`, `supratip_break`, `infratip_lobule`, `columella_show`, `nostril_width`, `alar_crease_depth`, `nose_deviation`, plus `_l/_r`: `nostril_flare`, `nostril_size` |
| `cheeks` | 16 | `_l/_r`: `cheekbone_height`, `cheekbone_width`, `cheekbone_projection`, `cheek_hollow`, `cheek_fullness`, `malar_fat`, `nasolabial_depth`, `nostril_angle` (`deg`) |
| `mouth` | 20 | `mouth_width`, `mouth_height`, `mouth_protrusion`, `upper_lip_fullness`, `lower_lip_fullness`, `upper_lip_projection`, `lower_lip_projection`, `cupids_bow_height`, `cupids_bow_width`, `lip_tubercle`, `philtrum_depth`, `philtrum_width`, `philtrum_length`, `mentolabial_depth`, plus `_l/_r`: `mouth_corner_tilt` (`deg`), `mouth_corner_depth`, `marionette_depth` |
| `jaw` | 17 | `jaw_width`, `jaw_length`, `chin_projection`, `chin_width`, `chin_height`, `chin_cleft`, `chin_squareness`, `chin_offset`, `submental_fullness`, plus `_l/_r`: `jaw_angle` (`deg`), `jaw_angle_height`, `jaw_flare`, `jowl` |
| `ears` | 22 | `_l/_r`: `ear_size`, `ear_angle` (`deg`), `ear_rotation` (`deg`), `ear_height`, `ear_width`, `lobe_size`, `lobe_attachment`, `helix_roll`, `tragus_size`, `antihelix_fold`, `concha_depth` |
| `neck` | 6 | `neck_width`, `neck_depth`, `neck_length`, `adams_apple`, `neck_slope` (`deg`), `neck_taper` |
| `head` | 9 | `head_width`, `head_length`, `head_height`, `crown_height`, `occiput_projection`, `face_height`, `face_width`, `midface_length`, `lower_face_height` |

**Control aliases:** All 46 procedural control names (`head.width`, `eyes.size`, `nose.length`,
`mouth.width`, `jaw.angle`, `brow.tilt`, `definition`, etc.) are accepted inside `regions` in
their `-1..1` units, mapped to `±safe_limit` (capped at `±3σ`) of each target slider on both sides
when paired (`brow.tilt` raises the outer brow ends over its constrained safe span while keeping
the brow-height difference). The ≤ 0.2 sibling decoupling guarantee applies to individual sliders
within their own family over `±safe_limit`; composite and cross-family aliases (such as
`definition`, `eyes.size`, paired `_l/_r` aliases and `brow.tilt`) combine their target sliders
without a cross-family decoupling guarantee, while keeping skin triangles non-inverted in float32.
`face.inspect` reports both statistical `range` (`±3σ`) and verified `safe_range` (`±safe_limit`).

## On characters

Any `.character.json` whose `face` resolves to `"head": "standard"` (inline, via `from`, or via
`extends`) replaces the procedural head and neck above `CharacterMeasures::shoulder` with the
standard bust. `world::character_measures` queries the installed `StandardHeadSource` (installed by
`scene3d::install_standard_head_source()` in `canvas::install()`) for `height`, `width`, `depth`,
`neck_radius`, `neck_length`, side `FaceProfile` and `front_outline`.

The bust is placed with its collarbone ring at `CharacterMeasures::shoulder` without scaling so its
head width matches `standard_head_info` to 1e-6 m. The character skeleton places `Neck` at the
collar, `Head` at the midpoint of `tragus_l`/`tragus_r` lowered 25 mm, `Jaw` at the tragus
midpoint, and `LeftEye`/`RightEye` at the eyeball surface centroids. All 13 surfaces, materials,
textures and 56 live expression blend shapes carry onto the character mesh, and the body's top
collar ring is stitched to the bust's collar ring (`join_rings`) with shared 50/50 seam weights so
the gap stays under 0.1 mm at rest and under a 30° `Head` yaw turn across slight (1.1 m) through
heavy (2.1 m) bodies. `BoneLookAt3D` (`character.place`'s `look_at`), `Flesh3D` (`flesh: true`),
`ragdoll.generate` (`fit`), `character.check` and 2D `character_cutout` all work on standard-head
characters. Characters on `"head": "procedural"` remain byte-identical.

## In exports

Exports bake every `.character.json` and `.face.json` that uses a `"standard"` head into a
self-contained `<stem>.head.glb` (`scene3d::baked_head_path`, e.g. `characters/mira.character.json`
-> `characters/mira.head.glb`) carrying the baked rest mesh, 5-bone head rig, 56 blend shapes and
material maps, and rewrite the staged recipe with `"baked": "<stem>.head.glb"`. At runtime a baked
recipe loads its `.head.glb` directly through `ModelReader` without touching the face-base cache or
logging `face_data_missing`.

Whenever an exported project includes at least one standard head, staging copies the licence files
for `ict-facekit-light` and `momentum-human-rig` into `licenses/<package>/` and appends both
packages' `notice` lines to `licenses/NOTICES.txt`. Projects with only procedural heads stage no
face-data licence files. If real face data is missing and `SLASH_FACE_DATA=stand_in` is not set,
export fails at the `validate` step naming `slash-cli data install face`. `slash-cli project
validate` checks standard faces against the stand-in when real face data is absent (as in CI).

## Fitting

`face.fit` turns an arbitrary 3D head scan (`.glb`, `.gltf`, `.obj`, `.fbx`) into an editable
standard face (`faces/<slug>.face.json`), its out-of-space morph target (`faces/<slug>.sculpt.glb`),
and four base-UV maps (`.albedo.png`, `.normal.png`, `.roughness.png` and 16-bit
`.displacement.png`):

1. **Cleanup (`prepare_scan`):** Flattens parts through their rest transforms, removes disconnected
   floating pieces smaller than 5% of the largest component, and computes smooth area-weighted
   normals.
2. **Alignment (`align_scan`):** Fits a Horn similarity transform (`fit_similarity`) directly from
   `>= 5` named scan-space landmarks when supplied; otherwise runs a 24-orientation PCA search
   initialized from the bounding-box diagonal ratio (aligning centimetre and Z-up scans without
   manual pre-scaling), scoring 10 rounds of trimmed closest-point similarity (worst 10% dropped)
   and refining the best candidates through 30 rounds with point-to-plane polish, then projects the
   base landmarks onto the scan.
3. **Shape-space fit (`fit_shape`):** Solves `rounds.shape` (default 8) rounds of point-to-plane
   linear least squares over identity weights (σ units) and a small similarity update (`10×`
   given-landmark weight, `0.05 |w|²` prior, 10 mm / 60° correspondence filter, monotonic
   backtracking).
4. **Refinement (`refine_fit`):** Solves `rounds.refine` (default 6) rounds of cotangent-Laplacian
   regularized skin offsets (`λ` from 10 down to 0.3, 200 CG iterations per axis). Interior parts
   stay rigid with zero offset; skin vertices farther than 5 mm from the scan (such as scalp holes)
   are marked `unfitted`, keep zero offset, and are excluded from fit-distance statistics.
5. **Appearance & detail transfer (`bake_face_maps`):** Optionally delights the scan albedo via
   `delight_textures`, subdivides and displaces the scan (`displace_scan`, using an explicit
   `displacement_scale_mm` or `estimate_displacement_scale` from the normal map), rasterizes base
   UV triangles with fixed-point barycentrics, ray-casts `±4 mm` into the displaced scan for
   MikkTSpace tangent-space normals and 16-bit signed displacement (`encode_gray16_png`), transfers
   albedo and converts specular to roughness (`0.62 - 0.3 × specular`), and dilates seams by 8
   texels. Supported sizes are powers of two up to 8192×8192 and produce identical bytes on any
   thread count.

## Learning sliders

`face.learn` learns a studio-specific identity space from three or more standard `.face.json`
faces (`learn_shape_space`): it mean-centres their vertices, solves the `k × k` Gram matrix through
`symmetric_eigen`, extracts unit modes `mode_00..` with sample standard deviations (`sigma_mm`)
covering `keep_variance` (default `0.995`) up to `max_modes` (default `64`), and writes
`faces/<slug>.shapes.json` plus `faces/<slug>.shapes.glb` (one morph target per mode).

A standard face referencing `"shape_space": "faces/<slug>.shapes.json"` uses those learned modes
for `identity`, `drags` and `sculpt` orthogonalization (with `mode_01: 1` moving by `mode_01`'s
`σ`). A space learned on a different face base key is refused at `/shape_space`. `slash-cli schema
shapes`, `scene validate`, `scene format` and `project validate` all support `.shapes.json`.

## Review

`face.review` provides an advisory visual check (`what: "landmarks"` or `"likeness"`) without
writing project files: it renders the face via `face.portrait` (overlaying landmark dots for
`"landmarks"`, or compositing face and scan side by side for `"likeness"` when `scan` is given) and
asks the `providers.json` `review` role for `{verdict: "good" | "fix", findings: [{landmark?,
note}]}`. Sessions without the `network` capability answer only from the configured replay file.

## Rendering

Standard heads assign `look: "skin"` to the `skin` surface (`subsurface_enabled`,
`subsurface_transmittance_enabled`, broad lobe `skin_roughness_2: 0.62`, `skin_lobe_mix: 0.85`,
`scatter_distance_mm: 3.6`). Both the real-time clustered renderer (`mesh.hlsl` including the
`mesh_plain` variant, `subsurface.hlsl`, and their CPU twins) and the CPU/GPU path tracers
(`path_trace.cpp` and `ray_light.comp`) shade skin with two GGX specular lobes at `f0 = 0.028`,
pore-cavity specular occlusion, distance-faded reoriented detail normals, and Burley normalized
diffusion (`kBurleyRatio = {1.0, 0.389, 0.194}`, screen-space 16-tap separable marginal blur in
real time and 3-axis × 3-channel MIS disc probe sampling in the path tracers). Per-region visual
parity between real-time and path-traced frames is measured with `render::perceptual_difference`.

## Painted skin

When a standard face does not supply fitted maps under `maps`, `build_standard_head` paints five
square maps (`albedo`, `normal`, `roughness`, `cavity` and `scatter`) at `skin.resolution` (one of
`512`, `1024`, `2048`, `4096`, `8192`; default `2048`) through `world::paint_skin` and
`scene3d::painted_face_maps`:

1. **Pigment & blood (`skin_reflectance`, `skin_layers`, `estimate_tone`):** Computes linear RGB at
   650, 550 and 450 nm from Jacques's eumelanin/pheomelanin epidermis absorption and Prahl's
   oxy-/deoxyhaemoglobin dermis absorption with Kubelka–Munk `R∞`, modulated per region (+40% blood
   on cheeks, nose and ears; +15% melanin round the eyes; grey-blue shadow in the beard zone) and
   by `tone` (`melanin`, `eumelanin`, `blood`).
2. **Real-scale micro-detail (`skin_canvas`, `paint_skin`):** Places pores in millimetre cells on
   the rest surface (larger on the nose and chin, finest round the eyes, none on lips), fine lines
   along expression-compression `tension`, deeper `crease` folds, region roughness (forehead, nose,
   chin `0.36`; cheeks `0.48`; lips `0.25`, scaled by `skin.oil`), scatter distance scales (nose
   and ears `1.3`, forehead `0.8`, else `1.0`), and `age` scaling of pore radius, lines and
   blotches. `marks` project onto the 76 standard landmarks via `mark_standard_landmark`.
3. **Cache & studio statistics (`measure_skin`, `skin_outside`, `installed_painted_skin_cache`):**
   Hosts cache painted maps under `$SLASH_DATA_DIR/skin/<key>/` keyed by base key, face parameters,
   resolution, target skin statistics and cache version. `face.learn` (with `skin: true`, the
   default) measures per-region pore size, spacing, Oklab colour mean/spread and gloss from fitted
   faces into `.shapes.json` so faces referencing that `shape_space` inherit the studio's skin
   statistics.

## Eyes

Standard heads build both eyes in code (`scene3d::build_eye`, `scene3d::fit_eye_sphere`) as closed
cornea-bulged sclera shells (`eye_left`, `eye_right`) enclosing recessed shallow iris cones
(`iris_left`, `iris_right`, 13 base surfaces total). With the default 12 mm eye radius, 7.8 mm
cornea radius and 6 mm iris radius, the cornea sphere centre sits 5.408 mm ahead of the eyeball
centre (cornea apex 13.208 mm) and every iris vertex sits at least 0.2 mm inside the shell.

`world::paint_eye` paints a deterministic `size × size/2` sclera-and-iris atlas (warm-cast sclera
with hashed random-walk veins on the left half; polar radial fibres, crypts, collarette and limbal
ring coloured by `eyes` on the right half), overridable per half by `iris.sclera_texture` and
`iris.texture`. Real-time shading (`look: "eye"`) refracts the view ray through the cornea at
`eye_ior` (default `1.376`) onto the iris plane, darkens the pupil radius (`eye_pupil`), shades the
cornea with a roughness-0.02 GGX highlight and blends across `eye_limbus_mm` into two-lobe wet
sclera. Both path tracers treat the cornea as a smooth dielectric glass refracting onto the inner
iris mesh (passing shadow rays through the cornea). `pupilDilateLeft` and `pupilDilateRight` blend
shape weights (0..1) drive `eye_pupil` up to `0.75` per eye through `apply_eye_shape_weights` in
`scene3d::Renderer`.

## Mouth

Standard heads assign `look: "enamel"` to `teeth_upper` and `teeth_lower` (single GGX lobe at
roughness `0.22`, `f0 = 0.045`, Burley subsurface scattering at `scatter_distance_mm: 0.6` and
enhanced enamel transmittance), `look: "skin"` wet-skin shading (`roughness: 0.22`,
`skin_roughness_2: 0.4`, `scatter_distance_mm: 1.5`) to `gums` and `tongue`, and vertex-colour
ambient occlusion darkening to the `mouth` interior.

## The proof

*(Added in the proof milestone.)*
