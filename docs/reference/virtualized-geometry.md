# Virtualized geometry (research)

A research feature with no commitment to ship ([roadmap](../roadmap.md#research)).
It follows the approach Brian Karis described for Unreal's Nanite in "Nanite: A Deep
Dive" (SIGGRAPH 2021) and builds on meshoptimizer's cluster LOD builder (`demo/clusterlod.h` in
its MIT source). Read here what it does now, and what it does not do yet.

Status: current · Updated: 2026-12-26

## What it does

A model's surface is cut into **clusters** of up to 128 triangles. Neighbouring clusters are put
into **groups**, and each group is simplified to about half its triangles, keeping its border
with the other groups. The result is cut into new clusters, and so on until one group is left or
the simplifier gets stuck. That builds a directed acyclic graph of groups, from the surface's own
triangles at depth 0 to a few coarse clusters at the top.

Each group records its **error**: how far the clusters simplified from it may stray from the
surface, in the surface's units. Errors only grow towards the coarse end. Each group's sphere
also holds the spheres of the groups it was made from.

A view then draws, in each part of the surface, the coarsest clusters whose error it sees as at
most a pixel. A cluster is drawn when:

1. the error of the group it was simplified from (its *refined* group) projects to at most the
   threshold, or it is one of the surface's own triangles, and
2. the error of the group it is in projects to more than the threshold (the coarser clusters
   made from it would show).

The projected error is the error over the distance from the camera to the group's sphere (at
least the near plane), times the projection's pixels for a unit a unit away. Because errors and
spheres both grow towards the coarse end, every part of the surface is drawn exactly once. Parts
drawn at different depths meet with no cracks, since group borders were kept when simplifying.
Detail follows distance across one surface: the near end of a long wall or a terrain is fine,
and the far end coarse, where an LOD switches the whole mesh.

Some choices differ from meshoptimizer's demo defaults:

- **Open edges are locked**. A surface's rim stays where it is at every depth, so pieces of a kit
  still meet.
- **Only the simplifier's regular mode is used.** Its permissive mode and its sloppy fallback
  can cross hard edges and leave holes that a cut cannot hide.
- **Folds are removed.** On very jagged surfaces the simplifier can leave a triangle folded back
  over its twin (the same three corners wound the other way). These pairs are taken out of each
  simplification's clusters.

Hierarchies are built with no fused multiply-adds, so they are the same on every platform.

## Using it

`Model3D.virtualized` (default `false`) draws a model's surfaces this way, in place of
their [LODs](scene-format.md#mesh-lods):

```json
"moon": {"components": {
  "Transform3D": {"position": [0, 0, -40]},
  "Model3D": {"mesh": "props/moon.model.json", "virtualized": true}
}}
```

- The threshold is project.json's
  [`rendering.lod.threshold_pixels`](project-format.md#mesh-lods) (default `1`).
  The pixels are counted across the view's width, as LODs count them, and the entity's largest
  scale grows the errors.
- Each frame on Vulkan, Metal, Direct3D 12, and WebGPU (`RenderDevice::gpu_cluster_culling()`),
  non-streaming virtualized surfaces without CPU occlusion, ray tracing, or SDFGI upload their
  immutable vertices, groups, clusters, and source indices once via
  `RenderDevice::create_cluster_mesh` and call `RenderDevice::draw_cluster_mesh` every frame. On
  Vulkan, Metal, and WebGPU, the `cluster_cull.hlsl` compute shader evaluates the fixed-point
  projected-error cut, frustum planes, backface cone, and two-pass reverse-Z Hierarchical Z-Buffer
  (HZB) occlusion against a flat farthest-depth (`min`) pyramid built by `hzb.hlsl` (`mode = 0` copy
  from opaque depth, `mode = 1` conservative odd-dimension reduction across all mip levels); Direct3D
  12 evaluates the bit-exact CPU twin (`detail::cull_clusters`) and uploads indirect arguments and
  compacted indices before issuing indirect draws. Pass 1 tests frustum- and
  cone-visible opaque cluster bounds against the previous frame's per-target pyramid using
  `prev_jittered_vp * previous` and flags occluded candidates in scratch; after Pass 1 opaque depth
  is rendered, `curr_hzb` is built and Pass 2 (`mode = 2`) re-tests only flagged candidates using
  `curr_jittered_vp * transform`, merging Pass 1 and newly rescued clusters in-place into the
  single `vis` indirect slice in original cluster order (and recording the rescued count in
  `vis2_args`). On GPU and WebGPU backends, the final opaque pass (or prepass when active) replays
  with fresh clear using the merged `vis` slice so draw and triangle tie order matches the HZB-off
  reference without allocating a second visible index buffer. Shadows always draw the full cut
  (`cut_args`) and transparent, custom-shader, double-sided, and shadow-only draws skip HZB
  occlusion. Per-target HZB history tracks `(scene_width_, scene_height_)` (render resolution under
  FSR2/FSR3) and is invalidated on target destruction (including mid-frame), device teardown,
  resize, floating-origin rebase (`scene.hzb_origin_revision`), empty or non-3D frames, path
  tracing, ray tracing, and SDFGI, and is isolated from probe captures (`scene.capture`).
  Non-positive and subnormal floats for group error, projection `k`, scale, and threshold are
  treated identically across CPU and GPU using bit-level checks (flushed to zero, matching FTZ
  hardware). HZB projection and pyramid reductions use conservative IEEE-754 floating-point
  interval bounds. On WebGPU builds without `TimedWaitAny` (standard non-Asyncify exports),
  `cluster_cull_pipeline_`, `hzb_pipeline_`, and HZB pyramid buffer pairs initialize asynchronously
  inside error scopes and fall back cleanly (CPU twin until `cluster_cull_pipeline_` is ready,
  single-pass `mode = 0` until both `hzb_pipeline_` and both pyramid buffers pass validation and
  OOM checks). Streaming surfaces on Vulkan, Metal, Direct3D 12, and WebGPU upload only their
  currently resident pages into a paged `ClusterMesh` (updated via
  `RenderDevice::update_cluster_mesh_pages` when `ClusterStreamPool::residency_revision` changes),
  emit zero-atomic deterministic per-group feedback (`kClusterFeedbackUsed`,
  `kClusterFeedbackWanted`, and 30-bit priority) from `cluster_cull.hlsl`, read it back via
  `RenderDevice::read_cluster_feedback` after `end_frame()` (synchronously when headless or
  `Scene3D::sync_cluster_feedback` is `true`, and via non-blocking fence/MapAsync rings when
  interactive `async_reads` is `true`), and feed it into the renderer's global
  `ClusterStreamPool`. Probe captures (`scene.capture`) skip feedback updates on every backend so
  camera feedback is never overwritten. Direct `RenderDevice::draw_cluster_mesh` calls on
  `SoftwareDevice` run the CPU two-pass HZB and feedback twin, whereas `scene3d` software scenes,
  `frame.capture`, OpenGL, CPU occlusion culling, custom shaders, double-sided or shadow-only
  draws, ray-traced frames, path-traced frames, and SDFGI fall back seamlessly to the CPU cut path
  using the same global `ClusterStreamPool`. Direct
  `RenderDevice::draw_cluster_mesh` calls on `GpuDevice` and `WebGpuDevice` reject frames with
  SDFGI, ray-traced effects, or path tracing enabled (`ErrorCode::InvalidArgument`) before
  recording any job.
- On the non-streaming CPU cut path, the cut's mesh is made on the device once, with all the
  surface's vertices; when the clusters chosen change, only its indices are replaced
  (`RenderDevice::update_mesh_indices`), and the device grows its index buffer if the cut has more
  triangles than any before. A cut with no triangles draws nothing and keeps its mesh. On the
  streaming v2 paged-vertex path, each cut change replaces the cut's device mesh via
  `cluster_geometry` (releasing the duplicate `Clustered::vertices` renderer copy and uploading no
  full-surface device mesh when only streaming instances use the surface, though `CanvasRenderer`
  and the asset cache can still retain the loaded source model asset while referenced), empty cuts
  destroy their cut meshes and hide the draw, an initial partial-visibility slice allocates a
  separate visible-slice device mesh via `create_mesh(cut.vertices, visible_indices)` (so a
  partially visible cut holds both the full-cut mesh and a separate visible-slice mesh, each with
  its own vertex buffer, and transitioning from an all-visible cut to its first partial slice
  uploads vertices for the new visible mesh), and subsequent visibility-only camera pans on an
  already-created visible mesh reuse that visible mesh's vertex buffer and call
  `update_mesh_indices` only (while a failed cut replacement draws the previously committed full
  cut directly so evicted groups never cause holes). Shadow maps draw the camera's cut, and
  reflection probes draw the last one (on the GPU path, reflection probes re-issue the last draw's
  view with culling disabled, or materialize that cut on the CPU when the capture requires
  ray/SDFGI/path buffers; on a cold-start streaming frame 1 before the camera cut runs, a probe
  materializes the initial coarse paged cut).
- The camera's own draw then leaves out the clusters of the cut it can't see (see
  [Culling](#culling)).
- An orthogonal camera draws the surface's own triangles (selecting depth-0 clusters by passing
  a positive projection with a zero threshold).
- Skinned and lightmapped surfaces draw as they are.
- Per-view `scene3d::Renderer` counters report `clusters_drawn()`, `clusters_culled()`, and
  `cluster_triangles_drawn()`, while `CanvasRenderer` forwards `clusters_drawn()` and
  `clusters_culled()`, and [`frame.capture`](commands.md#framecapture) reports `drawn.clusters` and
  `drawn.culled`. These counters are populated by the CPU cut path and remain zero for
  GPU-dispatched cluster draws (including when a GPU backend falls back internally to its CPU
  twin). Cumulative `RenderDevice::stats()` (`render::Stats`) counters (`clusters_drawn`,
  `clusters_culled`, and `triangles`, matching the split visible + shadow draw convention) are
  populated by direct `draw_cluster_mesh` submissions on `SoftwareDevice` (whereas ordinary
  software `scene3d` draws select on the CPU and call `draw_mesh`, populating the scene/`Canvas`
  counters and `render::Stats::triangles`, not the device's cluster fields) and when `GpuDevice` or
  `WebGpuDevice` runs its CPU twin fallback. Live GPU compute dispatches omit cluster and triangle
  totals to avoid synchronous GPU readbacks.

## Culling

As Nanite culls its clusters before it draws them, the camera's draw leaves out each cluster of
a cut that it can't see:

- **Out of view.** The cluster's sphere lies wholly outside one of the view's sides, or behind
  the camera. The planes are taken into the surface's space, scaled so they still measure
  meters, and the sphere grows by the entity's largest scale.
- **Seen from behind.** Each cluster keeps a cone around the way its triangles face
  (meshoptimizer's `meshopt_computeClusterBounds`). When the camera lies inside the cone seen
  from its apex, every triangle is seen from behind. This applies only when the material culls
  back faces and the entity's place doesn't mirror it. A cone wider than about 168 degrees culls
  nothing.
- **Behind occluders.** With [occlusion culling](scene-format.md#occlusion-culling) on, a
  cluster whose sphere the occlusion buffer hides is left out, with the same jitter timeouts
  meshes have, unless the `Model3D` has `skip_occlusion`.

Culling never changes what the frame shows. On the CPU cut path, a cut with culled clusters draws
its visible clusters as a separate second mesh with its own device vertex buffer, created once per
cut and with its indices replaced only when they change (on non-streaming CPU cuts it is created
from the surface's vertices; on streaming v2 paged cuts it is created via
`create_mesh(cut.vertices, visible_indices)` when the cut first becomes partially visible, so
transitioning from an all-visible cut to its first partial slice uploads vertices for that second
mesh, while subsequent visibility-only changes on the already-created visible mesh reuse its vertex
buffer and replace only indices via `update_mesh_indices`), and its whole cut into shadow maps only. On the GPU path, indirect draw argument slices are recomputed
each frame. A cut whose every cluster is culled draws only into shadow maps, or not at all when it
casts no shadow. Draws that cast from both sides (`cast_shadow` `"double_sided"`), shadow-only
draws, and draws with custom spatial shaders keep their whole cut because custom vertex programs can
displace undeformed bounds. Clusters are not culled when the frame needs them from elsewhere:
path-traced frames, frames with [ray-traced](project-format.md#ray-tracing) effects, and frames with
SDFGI. An orthogonal camera does not cull them either.

In C++, `cluster_culled(cluster, view, culling)` tests one cluster against a `ClusterCulling`
(the planes in the surface's space, and whether back faces cull), and `Cluster::cone` holds the
cone. `CaptureOptions::cull_clusters` and `CanvasOptions::cull_clusters` (default `true`) turn
culling off to compare frames.

## Streaming

As Nanite streams its pages, virtualized surfaces can keep only some of their clusters' triangles
loaded inside one renderer-owned global pool (`ClusterStreamPool`). Project.json's
[`rendering.virtual_geometry`](project-format.md#virtualized-geometry-streaming) turns it on with
`streaming_pool_kb`, the kilobytes all streaming surfaces share, `max_page_loads_per_frame`, how
many pages load at most in a frame globally, and optional `async_reads` (default `false`), which
reads and decodes pages and reads back GPU feedback asynchronously during interactive frames while
headless `frame.capture` forces synchronous deterministic reads.

- **Page files.** The hierarchy is written as a page file: a 16-byte header (`SLCP`, the
  version, the index's size and the group count), an index of every cluster's and group's
  bounds, errors, cone, counts and links, then a page per group, all little-endian. Version 2
  (current) remaps each cluster to compact local vertices (`0..vertex_count-1`) in deterministic
  first-use order and compresses both vertices (`meshopt_encodeVertexBufferLevel`, level 2,
  version 1; bit-exact lossless for `Vertex3D`) and triangle indices (`meshopt_encodeIndexBuffer`,
  which may cyclically rotate each triangle while preserving winding). Each v2 page records both
  compressed `bytes` and decoded resident `decoded_bytes`. Readers remain backward-compatible with
  index-only version 1 files (`ClusterPageIndex::version == 1`, `ClusterStreamer::paged_vertices()
  == false`), rejecting invalid versions, truncated headers/indexes/pages, overflows, overlapping
  offsets, duplicate or missing cluster membership, invalid links, inconsistent sizes, decode
  errors, and any decoded index `>= vertex_count`. The index stays loaded; pages load and drop.
- **Vertex paging.** When streaming is enabled in `scene3d::Renderer`, eligible undeformed,
  non-lightmapped virtualized surfaces skip the eager full-surface device mesh upload (`kept_mesh`),
  encode v2 pages, and drop the full-surface CPU vertex array in `Clustered::vertices` once
  `ClusterStreamPool::add_surface` succeeds (if an ordinary or non-streaming instance shares the same model,
  `shared_` is retained while needed and released once unused; `CanvasRenderer` and the asset cache
  can still retain the loaded source model asset while referenced). On cut changes, only the
  resident cut's vertices and rebased local indices are assembled via `cluster_geometry` (which
  returns the compact vertex buffer, rebased indices, and per-cluster vertex bases) and uploaded as
  the cut's device mesh. A partially visible cut holds both the full-cut mesh and a separate
  visible-slice mesh created via `create_mesh(cut.vertices, visible_indices)`, each with its own
  vertex buffer (so the first partial slice for a cold-start streaming surface or after an
  all-visible cut uploads `cut.vertices` for the new visible mesh, and if replacing an existing cut
  mesh fails, the previously committed full cut is drawn directly without reconstructing visible
  indices from potentially evicted hierarchy pages). Subsequent visibility-only changes on an
  already-created visible mesh reuse that visible mesh's vertex buffer and call
  `update_mesh_indices` only. Evicting a page
  frees both `Cluster::vertices` and `Cluster::indices` via `.swap(...)`.
- **Cuts from what is loaded.** A view's cut counts a group whose page isn't loaded as fine
  enough, so the coarser clusters made from it are drawn in its place. A group loads only after
  the groups its clusters were simplified into, and drops only when no finer group that needs it
  is loaded. What isn't loaded is then closed toward the fine end, errors stay monotone, and the
  cut still covers the surface once with no cracks. The coarsest groups load first and stay.
- **Requests.** The groups the view's full cut needs and lacks are asked for, the most visible
  (largest projected error) first. After the frame's cuts (after `end_frame()` via `after_frame()`
  on GPU-feedback frames), the global pool loads up to `max_page_loads_per_frame` of them across
  all streaming surfaces, coarser groups first; the next frame's cut draws them.
- **The pool.** A page that doesn't fit drops the page no cut used for longest, the finest first
  among those, freeing both its vertex and index buffers. Pool accounting tracks decoded resident
  bytes (`stats().resident_bytes`) alongside compressed bytes (`stats().compressed_bytes`).
  Shrinking a nonzero pool trims unused eligible pages during `update()` even when no new pages are
  queued. Pages the current cut uses, pinned roots, and ancestors of resident finer groups are never
  dropped, so a pool too small for a view's cut stops loading and leaves the rest asked for, until
  the camera moves on.
- [`frame.capture`](commands.md#framecapture)'s `drawn` counts the pages loaded as `pages` and
  those asked for and not loaded as `pending_pages`. Captures keep their renderer, so each
  capture loads more, as frames of a game do.

In C++, `slash/scene3d/cluster_streaming.hpp` has `write_cluster_pages`,
`read_cluster_page_index` (which checks every link and page size), `ClusterStreamPool` (shared
global budgeting, `apply_feedback`, CPU `select` fallback, and optional worker-thread
`async_reads`), and `ClusterStreamer`. `examples/cluster-streaming` draws a moon as it streams in.

In C++, `slash/scene3d/virtual_geometry.hpp` has the parts:

- `build_cluster_hierarchy(surface)` builds the hierarchy.
- `select_clusters(hierarchy, view)` cuts it for a `ClusterView` (the camera in the surface's
  space, the projection, the view's height in pixels, the near plane, the threshold and the
  scale).
- `cluster_culled(cluster, view, culling)` says whether the view culls a cluster.
- `cluster_geometry(hierarchy, clusters)` assembles a paged cut's compact vertices, rebased
  indices, and per-cluster vertex bases.
- `cluster_indices(hierarchy, clusters)` concatenates local indices without rebasing (used for
  non-streaming and v1 index-only hierarchies).
- `projected_error` gives a group's error in pixels.

## Visibility buffer and material pass (Forward+)

On Forward+ frames, eligible clustered draws (`detail::is_visibility_eligible`) write a compact
`R32G32_UINT` (`WGPUTextureFormat_RG32Uint`, `SDL_GPU_TEXTUREFORMAT_R32G32_UINT`, and
`std::array<std::uint32_t, 2>` on `SoftwareDevice`) visibility buffer cleared to `{0, 0}` across
`SoftwareDevice`, `GpuDevice` (Vulkan, Metal, Direct3D 12), and `WebGpuDevice`:

- **Portable primitive IDs (no `SV_PrimitiveID`).** Each pixel stores `{job_id_plus_1, tri_id}`
  (`0` = sky, background, or ordinary non-clustered geometry; `1..N` = 1-based index into active
  visibility-buffered `ClusterCullJob`s, with `tri_id` indexing the compacted `[vis_index_base ..
  vis_index_base + vis_count)` slice in `cluster_indices_`). The `vis_write.hlsl` pass issues
  non-indexed indirect draws directly over the first four words of `vis_args`
  (`vertexCount, instanceCount, firstVertex, firstInstance`) without modifying `cluster_cull.hlsl`.
  `VisWriteUniforms` supplies `first_vertex_offset` (`job.vis_index_base` on Direct3D 12 where
  `SV_VertexID` starts at `0`, `0` on Metal/Vulkan/WebGPU where it includes `firstVertex`).
  Cluster vertex buffers carry storage-read usage on both creation and `update_cluster_mesh_pages`
  recreations, and `cluster_indices_` carries storage-read usage on every backend. SDL_GPU binds
  the integer visibility image as a read-only storage texture at slot 15. The probe atlas occupies
  slot 6 on that path. WebGPU loads the unsigned visibility texture at binding 6 and keeps the
  probe atlas at binding 15.
- **Analytic barycentrics and `SampleGrad`.** Fullscreen resolve and shading passes reconstruct the
  triangle from `cluster_indices_` and the cluster vertex buffer, compute perspective-correct
  barycentrics and analytic screen-space derivatives `(dUV/dx, dUV/dy)` (matching the `-ffp-contract=off`
  CPU twin `detail::eval_vis_barycentrics` in `engine/render/src/visibility.cpp`), and sample mipmapped
  albedo, normal, metallic, roughness, and emission maps with `SampleGrad`.
- **Forward+ feature integration.**
  - **Depth sharing & two-pass HZB.** Ordinary opaque and forward-path clustered draws render into
    depth first, followed by `vis_write` with `LOAD` + reverse-Z `GREATER` + `depth_write = true`.
    When two-pass HZB rescues clusters, Pass 1 writes depth + visibility, `curr_hzb` is built and
    Pass 2 rescues clusters, ordinary + `vis_write` replay into cleared depth + visibility to keep
    exact first-draw-wins depth-tie ordering, and `commit_hzb` finalizes the pyramid.
    `EffectCallback::PreOpaque` continues to observe cleared `0.0` depth.
  - **Prepass resolve (`vis_resolve.hlsl`).** When a prepass is active, fullscreen resolve passes
    (`LOAD`, preserving ordinary draws) write view-space normals/roughness and motion velocity
    (when active) so `SSAO`, `SSR`, `TAA`, `FSR2`, `FSR3`, `MotionBlur`, `FrameGen`, and
    compositor effects consume clustered geometry unchanged.
  - **Shading, subsurface & mesh blending.** `vis_material.hlsl` shades pixels matching
    `job_id_plus_1` into the scene color target (`LOAD`) with full PBR, decals, SSAO, SSR (including
    unprimed SSR priming), volumetric fog, reflection probes, shadows, and two-sided normal flips.
    A second draw with the same material pipeline writes subsurface lighting and the signed
    scattering strength into `light_texture`. The `vis_mesh_blend` pass writes
    blend slot IDs into `slot_texture` with zero storage buffers.
- **Stats and bypasses.** `RenderDevice::Stats::visibility_draws` increments once per frame for
  each draw routed through the visibility buffer (avoiding double-counting on unprimed SSR frames).
  Compatibility frames, OpenGL, `scene.capture` probes, `path_trace`, `sdfgi`, `ray_tracing`,
  layer-filtered `mesh_passes`, shadow passes, `ShadowCasting::ShadowsOnly`, terrain draws,
  custom spatial shaders (`material.shader != ShaderId::None`), and transparent/cutout/hashed
  materials (`Alpha`, `AlphaScissor`, `AlphaHash`) bypass the visibility buffer and use the
  existing forward path. If visibility buffer or pipeline creation fails on a GPU/WebGPU backend,
  rendering falls back cleanly to the forward clustered path.

## Small triangles in the visibility buffer

The Forward+ renderer can rasterize small triangles in compute. Larger triangles in the same
draw still use hardware rasterization. Both paths use the same visibility ID format and depth
attachment. Material shading, normals and motion vectors use the original vertices.

The native renderer first compares the combined triangle capacity of eligible draws with the
number of render pixels. It leaves sparse frames on the normal path when the capacity is below
one triangle per pixel. This estimate uses existing draw metadata and needs no GPU readback.
The classifier runs on the compact list after cluster culling, with the current camera jitter.
It uses 256 subpixels per pixel and tests samples at pixel centers with the top-left rule.
Both axes of a candidate's bounding box must fit within four pixels. Clipped geometry,
uncertain winding and vertices near a viewport rounding boundary stay on the hardware path.
For covered samples, native compute requires a constant reverse depth and identical clip W
values with an exact power-of-two reciprocal. Hardware handles sloped depth and other
perspective cases so a rounding difference cannot replace an ordinary surface at equal depth.
The CPU reference handles slopes and checks that every covered sample can be decoded.

For each covered pixel, an unsigned 64-bit atomic maximum chooses the nearest reverse-Z
depth. The upper word holds the positive float depth bits. The lower word holds the inverted
rank of the draw and triangle. Equal depths therefore favor the earlier primitive regardless of
thread order. The renderer clears the winners for each view and again for an occlusion replay.
Each job records the last triangle that needs hardware rasterization. A fully classified job
has an indirect vertex count of zero. The hardware pass skips classified triangles before that
cutoff and defers exact ties to an earlier compute winner.
A fullscreen pass writes the remaining winners with a strict greater-than depth test, preserving
an ordinary surface already at that depth. The renderer never reads back the compacted list to
decide which triangles to send to compute.

- Metal requires a supporting Apple GPU family and the 64-bit atomic maximum operation.
- Vulkan requires eight subpixel bits, standard sample locations and enabled 64-bit integer
  and buffer atomic features. Devices with a different sample grid keep hardware coverage.
- Direct3D 12 requires Shader Model 6.6, 64-bit shader operations and atomic support for the
  descriptor heap. The raster shader ships as signed DXIL. CPU cluster selection still supplies
  this backend's compact index list.
- WebGPU, OpenGL and unsupported native devices keep their existing paths. A missing pipeline,
  insufficient rank bits, a depth format other than 32-bit float or a scratch buffer over
  128 MiB also selects the existing path. Winner storage costs eight bytes per render pixel.
  The classification buffer uses one word per candidate plus one count per draw. Each job
  also needs a 16-byte indirect command. The prepass, replay and color pass reuse the same
  three buffers in command order.

`Stats::small_triangle_draws` counts native draw jobs sent to the classifier, once per frame.
The GPU classifies triangles without reporting individual results to the CPU. On the software
device the counter covers jobs with at least one small triangle that produced samples.
Use the [two-moon example](../../examples/virtualized-geometry/) to try a close and a distant
surface in one scene.

## Light-specific shadow cuts

Clustered shadow casters choose their own light-space cut per shadow view instead of reusing the
camera's cut (`cluster_shadow.hpp`/`.cpp`, `cluster_cull.hlsl`). Directional lights (cascades and
virtual shadow maps) evaluate projected error in shadow texels from texel density and conservative
object scale, independent of camera distance, and share a single cut across all virtual pages of a
light and clipmap level. Spot and point lights transform the light origin into mesh space and
evaluate perspective error against the shadow tile resolution, sharing a cut across point-light
faces with matching inputs while keeping per-pass clipping independent. Off-camera and
`ShadowsOnly` casters never depend on camera frustum, cone, or HZB rejection, keep camera draw
counters independent, and merge light-only `Used`/`Wanted` page feedback with camera feedback.
GPU backends (`GpuDevice` and `WebGpuDevice`) run a dedicated `cluster_shadow_cull` pass in the
unified `FrameGraph` ahead of `shadows` and fall back cleanly to the resident camera cut if
optional shadow scratch allocation fails. Streaming clustered meshes carry their full hierarchy to
GPU devices for `ShadowsOnly`, `DoubleSided`, and spatial-shader casters; CPU capture and
OpenGL/Compatibility retain their existing paths.

## Not done yet

This is a spike to measure the idea. Selection, frustum culling, backface cone culling, and
two-pass reverse-Z HZB occlusion culling run in compute on Vulkan, Metal and WebGPU
(`hzb.hlsl` and `cluster_cull.hlsl`). Direct3D 12 selects and culls clusters on the CPU and
uploads the compacted draw arguments. Opaque Forward+ clustered draws shade through the
`R32G32_UINT` visibility buffer and material pass (`vis_write`, `vis_resolve`, `vis_material`,
`vis_mesh_blend`). Selection, frustum, and cone math are bit-exact fixed-point
across CPU and GPU; HZB projection and reductions use conservative IEEE-754 floating-point
interval bounds. Direct `draw_cluster_mesh` calls on `SoftwareDevice` run the CPU twin, while
`scene3d` software scenes, `frame.capture`, and OpenGL use the CPU cut path. It still does these
things the simple way:

- **Streaming reads from memory and runs on the CPU.** The compressed `SLCP` v2 page file (including
  per-cluster local vertices) is written in memory when a surface first draws virtualized, standing
  in for one read from disk, and pages load on the CPU between frames, a frame late, falling back
  to the CPU cut path. Nanite reads pages from disk asynchronously with GPU feedback and installs
  compressed pages on the GPU.
- **A full pool doesn't trade pages.** When a view's cut doesn't fit, the pages it already uses
  stay, even when a page it asks for would show more. Nanite gives the pool to the most visible
  pages.
- **Hierarchies are built when a model first draws virtualized.** They are not stored on disk or
  in exports.

These are the questions the spike is meant to answer before any of that: how many triangles a
cut saves at each distance, how quickly cuts change as the camera moves, and what building a
hierarchy costs. `examples/virtualized-geometry` shows the counts: clusters cut, culled and drawn.
The test "virtualized geometry reports what building a hierarchy and changing a cut cost" in
`tests/test_virtual_geometry.cpp` times two things: `build_cluster_hierarchy` on a sphere of 128
segments and 64 rings, and one cut change through `CanvasRenderer::draw` (the camera moves, the cut
is selected and culled and its indices sent to the software device, followed by the frame's drawing
on it). It reports each as a doctest message and a `slash::log::info` line, so the times show when you run the case with
`./build/dev/tests/slash_tests -tc='<the case's name>' -s` (doctest's `-s` prints messages and
passed checks) or `ctest --preset dev -V -R unit_<n>`; CI's log leaves them out, since it prints
test output only on failure. Nothing fails on a time, since times differ between machines and runs, and
no example prints one; the test checks only that the hierarchy was built and the cut really changed.
