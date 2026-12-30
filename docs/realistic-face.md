# Realistic characters, milestone 1: a close-up face — design


## Intent and why

Milestone 1 proves SlashEngine can make a photoreal human face: one head, rendered close up in the engine beside a real scan of the same person, good enough that a studio takes it seriously.

The long-term aim, in the owner’s words, is for SlashEngine to handle “every kind of demanding work from a AAA title” and be “worthy enough to be used by large studios for multimillion dollar productions”. A character creator at MetaHuman’s level is central to that. It feeds RPG character creators, animation work, open-world sandboxes and story games.

The creator is built from scratch, with no MetaHuman assets, and its controls are as granular as possible. Faces come first because studios judge realism on faces before anything else: if the face falls short, nothing else matters.

## Goals, non-goals and anti-goals

Milestone 1 delivers one realistic head end to end: data, fitting, sliders, materials and the proof render.

**Goals**

- A starter head that looks real at rest and in expression, with or without a scan: the ICT FaceKit face joined to the Momentum Human Rig head, with eyes, teeth, gums, tongue, brows and lashes, and skin painted in code that holds up beside scanned skin.
- Scan fitting: a head scan is brought onto the starter head’s mesh, so its shape, colour and fine detail carry over.
- Granular sliders in four layers (scan-learned shape, regions, drag points, free sculpt), each a recipe field and a command.
- Skin, eyes and teeth that read as real close up, both in real time and path traced.
- A side-by-side comparison of the fitted head and the scan, with numbers that say how close they are.
- The head lives in the existing `.character.json` and `.face.json` recipes, so the character sheet, placing, ragdolls, muscles and casting checks keep working.

**Non-goals (later milestones)**

- The body below the neck, beyond the neck and shoulders the head needs.
- Full hairstyles, strand simulation, sewn clothing and cloth.
- A character creator that runs inside shipped games.
- Editor panels: every action is a command first; panels on the same commands come later.
- Crowd-scale variety and levels of detail for open worlds.
- Facial performance capture.

**Anti-goals (a failure even if it works)**

- Any MetaHuman, Epic or other non-permissive data in the repo, the build or a download, including research-only models such as SMPL, FLAME and ICT’s full face model.
- A face that looks real only in one hand-tuned shot. It must hold up under standard lighting setups and through its expressions.
- Sliders that break realism silently. Leaving the range the scans support must show up as a warning or a measure.
- Results that differ between machines.
- Any step that can only be done by hand.

## Constraints

Everything ships under permissive licences, runs the same on every machine, and is driven by commands.

- **Licences.** Only the engine’s permitted licences (MIT and variants, BSD, Apache 2.0, zlib, Boost, MIT-0, public domain), for code and for any data the engine downloads. Code dependencies stay in `cmake/dependencies.json`. Model data is pinned the way the export toolchains are: URL, SPDX licence and SHA-256 in a data manifest in the tools, listed in `THIRD_PARTY.md` and held to the same licence list by a test of its own. The comparison scan is not engine data (see the tests section).
- **Starter data.** Meta’s Momentum Human Rig (Apache 2.0) and USC ICT’s FaceKit Light (MIT). The separately downloaded Momentum asset files must be confirmed to carry Apache 2.0 before anything depends on them.
- **Scans of real people stay out of the repo.** Lee Perry-Smith’s scan (CC BY 3.0) is used locally, credited wherever its renders appear, and committed only with the owner’s approval. Tests and examples use stand-in faces generated from the starter model.
- **Engine rules.** C++20, no exceptions or RTTI, `slash::Result`. Every change to a world or project file is a command with undo and `dry_run`; errors carry a JSON Pointer and a closest match; every param and field is documented (`cli_docs_strict`); each feature has an example with exact expected output.
- **Same bytes everywhere.** Geometry and fitting build with `-ffp-contract=off`, use `slash::cos_sin`, `exp` and `ln`, fixed iteration counts and fixed summation order, so results never depend on the machine or the thread count. No linear-algebra library outside the permitted licences (Eigen’s MPL 2.0 is not permitted).
- **Every device draws the same.** New shading goes into the HLSL shaders and their CPU twins together, and tests hold every device to the software device’s pixels.
- **Double precision.** Code uses `real_t` with `std::min`/`max<real_t>` and written-out narrowing, so the double build compiles with warnings as errors.

## Approaches and the owner’s decisions

The owner chose scan tools at the core, with free scan-based models as the starter (2026-12-19). MetaHuman looks real because its shapes come from scans of real people; the choice was where ours come from.

| Approach | Where realism comes from | Ceiling | Trade-off |
| --- | --- | --- | --- |
| 1. Hand-made only | Shapes authored by us, guided by the bones, muscles and fat the engine already simulates | Convincing semi-real; photoreal faces very unlikely | Nothing to license, but no real-world data |
| 2. Free model learned from real people | Momentum Human Rig body and head; ICT FaceKit face | Realistic bodies; faces coarser than MetaHuman’s | Our base mesh follows theirs |
| **3. Scan tools at the core (picked, with 2 as the starter)** | Any scan fitted onto our base mesh; sliders learned from a set of scans | MetaHuman-level faces from a studio’s own scans | Out of the box, only as good as the starter data |

Other decisions the owner made:

- **Close-up face first.** The first proof is a close-up head beside a real scan, ahead of an RPG character creator or an animated shot.
- **Lee Perry-Smith’s 2010 head scan** (Infinite Realities, CC BY 3.0) is the comparison scan. A free Digital Reality Lab sample may be added later as a second, modern check; its terms forbid sharing it, so it can never be committed.
- **Photoreal without a scan.** A head made from sliders alone must look real too, not only a fitted scan, so milestone 1 paints photoreal skin in code and holds it to scanned skin (decided after the builder check).

Calls Claude proposed, which the owner saw and did not change:

- **Build on the existing recipes.** The realistic head is a new kind of head in `.character.json` and `.face.json`; today’s stylized heads stay as a style.
- **Commands first, editor second.** Agents and artists share one set of commands; editor panels come in a later milestone.
- **After the current queue.** Building starts after the queued work: the character and prop generator PRs 3 to 5, project history phases 5 and 6, then the research gaps. The design is written now.

## The starter head

The starter head joins two free models: ICT FaceKit Light supplies the face, mouth and eyes, learned from light-stage scans, and the Momentum Human Rig supplies the skull, ears, neck and skeleton.

| Part | Source | Size | What it brings |
| --- | --- | --- | --- |
| Face, front of the head | [ICT FaceKit Light](https://github.com/USC-ICT/ICT-FaceKit) (MIT) | 9,409 vertices | 100 identity modes from light-stage scans; 53 ARKit-style expressions with left and right split |
| Mouth socket, gums, tongue, teeth | ICT FaceKit Light | 9,435 vertices; every tooth separate | Interior of the mouth, moving with the jaw |
| Eyes, tear film, eye occlusion, lash strips | ICT FaceKit Light | 1,570 vertices per eyeball (sclera 770, iris 800) | The wet layers Unreal’s digital humans use around the eye |
| Skull, ears, neck, body skeleton | [Momentum Human Rig](https://github.com/facebookresearch/MHR) (Apache 2.0) | 7 levels of detail | 20 head and 20 body identity parameters, 204 pose parameters, 72 FACS-style expressions, pose corrections |

**How they join (Claude’s call).** A one-time build step cuts the Momentum head along a band around the ICT face’s border and bridges the two meshes there. The result is one base mesh with:

- one UV layout, keeping ICT’s face UVs where they exist;
- skin weights for the head, neck, jaw and eye joints from Momentum’s skeleton;
- every shape mode moved onto the joined mesh: ICT’s identity modes on the face, Momentum’s head parameters on the skull, blended across the band so no shape opens the seam;
- ICT’s 53 expressions as the expression set. They match the ARKit names the engine’s faces and XR face tracking already use.

**How the data arrives (Claude’s call).** A data command (`slash-cli data install`, and the same as a command agents call) downloads the two models into `~/.slash/data/`, pinned by URL, licence and SHA-256 like the export toolchains. Commands that need them install them on first use. The joined base is built from them deterministically and cached too, so the repo holds only code and notices. The head’s many blend shapes need glTF sparse accessors, which the model writer lacks today (deferred from the character motion PR).

**On a character (Claude’s call).** The proof is a bust: head, neck and the top of the shoulders, as Momentum shapes them. On a `.character.json`, the standard head replaces the head and neck above the collarbones of today’s body. Momentum’s skin weights are moved onto the engine’s humanoid bones (`Neck`, `Head`, `Jaw`, the eye bones), so placing, look-at, ragdolls, muscles and retargeting keep the bones they use now; Momentum’s own skeleton arrives with the body milestone. The head keeps its size in millimetres, and the body’s head measures are read from it, not the other way round, so fits and sliders stay exact. Characters on today’s procedural head don’t change. `character.check` and the 2D cut-out read the standard head’s outline and side profile from its mesh.

**In shipped games (Claude’s call).** Games using a standard head export and run. The export bakes each standard head to a `.glb` with its maps and the 53 live expressions and ships the ICT and Momentum notices with it, so a game never needs the downloaded data. In CI, `project validate` and exports check standard heads against the stand-in data, so CI never downloads the real models.

## Scan fitting

Fitting brings any head scan onto the base mesh in four stages, so the fitted head keeps the base’s mesh, rig and expressions while taking on the scan’s shape, colour and fine detail.

1. **Align.** Load and clean the scan (any format the engine reads; holes and floating pieces removed by `model.cleanup`). Find about 30 landmarks: eye corners, nose tip, mouth corners, chin, ear points. Then align the scan to the base by rotation, translation and scale (a least-squares fit of the landmarks).
2. **Fit the shape space.** Solve for the ICT identity modes and Momentum head parameters that bring the base closest to the scan: landmark distance plus distance to the scan’s surface, held near the scans the model learned from. Repeat with fresh closest points for a fixed number of rounds.
3. **Refine beyond the space.** Move each skin vertex the rest of the way with a non-rigid fit that keeps the surface smooth, stiff at first and looser each round. Eyes, teeth and the mouth interior stay rigid. The result is stored as per-vertex offsets, the free-sculpt layer below.
4. **Carry over appearance.** The scan’s own maps (colour, specular, normal, displacement) are carried into the base UV layout through the fit: each base texel samples the scan’s maps at its closest point on the scan. The light baked into the photos is taken out with the existing `delight_textures`. Whatever detail the fitted surface still misses, whether in the scan’s mesh or its displacement map, is baked into the base’s normal map by casting from the fitted surface into the scan, with its displacement applied. The Lee Perry-Smith release keeps most of its detail in a 4096² displacement map, not its 9,279-vertex mesh. A displacement map is baked too and kept for later; milestone 1 draws fine detail through the normal map.

**Landmarks (Claude’s call).** Callers can give landmarks by name. Otherwise a built-in geometric guess places them, and a vision model from `providers.json` can be asked to check them on renders of the scan, as `asset.review` asks today. No neural network is linked into the engine.

**Learning sliders from scans (Claude’s call).** Once scans can be fitted, a set of fitted scans (a studio’s actors) can replace or extend the starter’s identity modes: a principal component analysis over their shapes, written as a new shape space the sliders use. Milestone 1 builds this and tests it on stand-in scans, since no free scan set exists.

**What each fit reports.** The distance from fitted surface to scan in millimetres (mean, 95th percentile, maximum), the share within 1 mm, each landmark’s error, and the vertices pushed beyond what the scans support. These numbers are part of the proof below.

**Same result everywhere.** Closest points come from a bounding volume hierarchy walked in a fixed order. The solvers are our own, with fixed iteration counts and fixed summation order: a small dense solve for the shape modes and a sparse iterative solve for the smooth offsets.

## Sliders, in layers

A face is built in layers. Each layer adds to the ones under it, and each is its own field in the recipe, so an agent or artist can change one without disturbing the rest.

| Layer | What it is | How fine | Kept in |
| --- | --- | --- | --- |
| 1. Shape modes | The starter’s 100 ICT identity modes and 20 Momentum head parameters, or modes learned from a studio’s scans | Whole-face changes in the directions real faces vary | `identity`, a weight per mode |
| 2. Region sliders | About 150 named sliders in real units: nose bridge height in mm, canthal tilt in degrees, upper-lip fullness in mm, chin projection in mm. Left and right apart where faces differ | One feature at a time | `regions`, a value per name |
| 3. Drag points | Move a landmark to where you want it; the head follows as real faces would | A single point | `drags`, a landmark and an offset each |
| 4. Free sculpt | Per-vertex offsets: the scan fit’s residual, or brush work | Any vertex | `sculpt`, a `.glb` file with one blend shape on the base mesh |
| 5. Expressions | ICT’s 53 ARKit-named shapes, driven by animation, face capture or a pose | Per shape, live | Animation tracks, as today |

**How region sliders are made (Claude’s call).** Each slider is a measurement on the base head (a distance or angle between landmarks) and a region of the mesh. Its effect is the smallest change in shape-mode space that moves its measurement by one unit while holding the other measurements of its family still, confined to its region with a smooth falloff at the edge. So “nose bridge +2” means 2 mm higher and nothing else moves. The directions are worked out once when the base is built and cached with it.

**The families.** Forehead, brow ridge, temples, eyes (spacing, depth, lid fold, canthal tilt, lid opening), nose (bridge, dorsum hump, tip projection, rotation and width, nostril flare and size, columella), cheeks (bone height and width, hollow), mouth (width, upper and lower fullness, cupid’s bow, philtrum depth, corner tilt), jaw (width, angle, chin projection, width, height, cleft), ears (size, angle, lobe) and neck. The 46 controls `.face.json` has today stay, as names for the matching region sliders on the new head.

**How drags work (Claude’s call).** Drags stay in the file as targets, not as baked results. Building the head solves for the shape-mode weights that reach every drag while staying as likely a face as possible, so the file stays short, the edit stays readable and undoing a drag is deleting a line.

**Ranges.** Every slider has a range of three standard deviations of the scans behind its modes. Going past it is allowed, with a warning naming the slider and how far out it is. Free sculpt has no limit; the engine reports how far the head has left the space the scans cover.

**Recipe fields (Claude’s call).** `.face.json` gains a `head` field: `"procedural"` is today’s sculpted head and stays the default; `"standard"` is the joined base head. With `"standard"`, the layer fields above apply, and `extends`, `blend`, `asymmetry` and `seed` work as they do now. `.character.json`’s inline `face` takes the same fields. The procedural head’s own fields (`carves`, the sculpt-grid controls) stay valid only with `"procedural"`, and validation says so.

**Commands (Claude’s call).**

- `face.fit`: a scan in, a face file out (with its sculpt `.glb` and baked maps), returning the fit report.
- `face.learn`: a set of fitted faces in, a shape-space file out, so studios get sliders from their own actors.
- `face.inspect`: a face’s measurements in real units, the weights its drags solved to, and its out-of-range warnings, in a few numbers rather than a mesh.
- `face.compare`: the proof’s measurements (next sections).
- `face.check`, `face.generate` and `face.portrait` learn the new head.

Editing sliders needs no command of its own: they are plain fields an agent writes, and validation and `face.inspect` say what they did.

## Skin, eyes, mouth, brows and lashes

Today’s heads are drawn with one gloss layer and a screen-space blur that characters don’t switch on. Eyes are three spheres, teeth and tongue are scaled spheres, brows are flat triangles, and there are no lashes. The path tracer, which makes the reference stills, ignores subsurface light, the second gloss layer and game shaders. A close-up needs all of the following, each drawn the same in the real-time renderer and the path tracer.

**One rule for all of it (Claude’s call).** Every look below is a built-in material feature, not a game shader, because the path tracer skips game shaders and the proof compares the two. Each one goes into the real-time shader, its CPU twin and the path tracer, on the software device and the GPU devices, as the repo’s rendering rule already demands.

### Skin

- **Two gloss layers.** Skin reflects as two overlapping layers, one broad and one tight, both following the normal map so pores catch light. Today’s second layer (clearcoat) ignores the normal map, so a skin mode adds a proper second layer.
- **Light under the skin.** One scattering profile for both renderers: Christensen and Burley’s normalized diffusion, with red light travelling furthest. The real-time blur takes its kernel from the profile; the path tracer samples the same profile (Christensen and Burley’s disc sampling), so the two match by construction. A texture sets how far light travels per area (further in the nose and ears, less on the forehead). Light through thin parts (ears, nostrils) uses today’s transmittance.
- **Fine detail.** The scan’s detail is baked to a normal map up to 8K. A tiling micro-pore normal map blends in up close, and a cavity map darkens gloss in pores and creases.
- **Texture room.** Material meshes have five texture slots, all taken. The six slots terrain uses are free for any other mesh, so skin takes three of them: scatter distance, cavity, micro-pore normal.
- **On by default.** Characters on the standard head get the skin mode on their face material, with lips wetter and glossier than the cheeks.

**Skin with no scan (the owner’s decision).** A head made from sliders alone must look as real as a fitted one. Milestone 1 therefore paints photoreal skin in code, on the base UV layout, with whole-number noise so it is the same bytes everywhere:

- **Colour from what colours skin.** Melanin and haemoglobin maps, combined as light passes through skin’s layers, rather than painted colour. Sliders set the amount of melanin, its mix of brown-black and red-yellow pigment, and blood. Regions vary as faces do: redder cheeks, nose and ears, darker round the eyes, a beard shadow where the face has one.
- **Detail at real scale.** Pores sized and spaced per region (largest on the nose, finest round the eyes), fine lines along the skin’s tension lines, and creases where expressions fold. All are at their real size in millimetres, baked into the normal, cavity and scatter-distance maps the skin mode reads.
- **Gloss by region.** Oilier across the forehead, nose and chin; drier on the cheeks; wet lips.
- **Age.** An age slider deepens lines, enlarges pores and evens out or blotches tone.
- **Marks.** Today’s moles, freckles, scars and the rest carry over onto the new layout.

Painted maps go up to 8K and are cached like the joined base. A fitted scan’s maps replace the painted ones. With a set of fitted scans, `face.learn` also learns colour and detail from them, so painted skin can be tuned toward a studio’s real skin.

### Eyes

- **Shape.** Sclera, an iris set back as a shallow cone, the cornea’s bulge in front, and the wet strip along the lower lid, the shadowing film where lids meet eye, and the inner-corner caruncle. ICT ships meshes for the last three.
- **Refraction.** The real-time shader refracts each ray through the cornea onto the iris in closed form, since the eye’s shape is known. The path tracer gets a glass material with an index of refraction (1.376 for the cornea), so the reference refracts for real and the two can be compared.
- **Iris and sclera.** Painted in code with whole-number noise, as skin maps are now: fibres, crypts, the collarette, the dark limbal ring, sclera veins. A photo can replace either. Pupil size is a parameter animation can drive.

### Mouth

ICT’s separate teeth, gums and tongue replace the spheres. Teeth get a scattering enamel material (not the skin profile); gums and tongue get wet skin. The mouth interior darkens with depth, so an open mouth doesn’t glow.

### Brows and lashes

- **Strands, not cards.** Both use the existing strand grooms, grown on the base head’s single UV layout: brows from a density and direction map painted from the brow sliders (shape, thickness, colour); lashes from root curves along each lid edge, placed as ICT’s lash strips are, with curl and clumping.
- **Hair shading (Claude’s call).** Today hair is shaded with one stretched gloss layer. Milestone 1 adds two shifted gloss layers, the primary one white and the secondary one tinted by the hair’s colour, in both renderers. That is enough for brows and lashes; full strand-light models wait for the hair milestone.
- Fine facial hair (peach fuzz) is out of scope for milestone 1.

## The proof: how we know it is realistic

Milestone 1 is done when the Lee Perry-Smith scan, fitted onto the base head, holds up in a close-up, and the numbers and renders below show it.

**The ground truth (Claude’s call).** The scan has no reference photos, so its own textured mesh stands in as the ground truth. It is the free release that three.js also carries: 9,279 vertices, 1024² colour, specular and normal maps, and a 4096² displacement map. The mesh is subdivided and displaced on the CPU, and drawn with the same skin material as the fitted head but with its own maps. So the appearance checks measure the fit, not a difference in shading, and the shape checks measure against the displaced surface. The renderer itself drawing displacement is out of scope.

**The scene.** The head fills a 4K frame from 30 cm with a 50 mm-equivalent lens, under three lights: a studio three-point setup, an overcast sky, and hard sun from behind (which shows light through the ears and nose). Each is drawn four ways: the raw scan path-traced, the fitted head path-traced, the fitted head in real time, and the fitted head in real time with a set of expressions.

**What is measured.**

| Check | What it compares | Passes when |
| --- | --- | --- |
| Shape | Fitted surface against the scan | Mean under 0.5 mm, 95th percentile under 1.5 mm, every landmark under 2 mm |
| Appearance | Fitted head against raw scan, both path-traced, per region (forehead, eyes, nose, cheeks, mouth, chin, ears) | Each region under a perceptual-difference threshold set on stand-in data and confirmed on the first real run |
| Real-time against reference | The fitted head in real time against the same frame path-traced | Each region under the same kind of threshold, so the fast renderer is right and not just plausible |
| Expressions | Blink, smile, jaw open, brow raise, pucker | No lid through the eyeball, no teeth through the lips, no inverted triangles |
| Sliders | Each region slider at its limits | Its measurement moves by the amount asked and other measurements in its family stay within 0.2 mm |
| Speed (reported, not yet a gate) | The real-time close-up on an Apple-silicon Mac | Target 60 frames a second at 2560×1440; the number is reported each run |

**Unscanned skin (the owner’s decision).** Two more checks hold painted skin to scanned skin.

- **A skin swap.** The fitted Lee Perry-Smith head is drawn twice, once with its scan maps and once with painted skin set to its tone, so the shape is the same and only the skin differs. Each region must stay under a perceptual threshold.
- **Skin statistics.** The painted maps’ pore size and spacing, spread of colour and gloss by region must fall within the range measured from the scan’s maps.

The scan’s maps are used only to measure, never copied into painted skin.

**Perceptual difference (Claude’s call).** Written in-house as a per-pixel colour and edge difference over each region, in the spirit of NVIDIA’s FLIP measure (BSD-licensed, so its published method can be followed). Numbers per region, not one number per frame, so a failing nose is visible as a failing nose.

**Judgement by eye.** A vision model from `providers.json` rates side-by-side renders as `asset.review` does today, advisory only. The final sign-off is the owner looking at the renders: numbers keep the work honest, but they don’t decide what looks real.

**What the owner sees at the end.** A short report with the renders (raw scan, fitted path-traced, fitted real-time, expressions) under each light, the tables above, and the slider sweeps as image strips. The renders stay outside the repo, since they show a real person’s scan.

## Tests, the example and stand-in data

**Real data never enters the repo or CI.** ICT FaceKit Light and Momentum Human Rig are installed into `~/.slash/data/` by the data command. The Lee Perry-Smith scan is not engine data: like any artist’s scan, it is an input to `face.fit`. The example’s proof script fetches it by a pinned URL and SHA-256, so no step is done by hand and no slash-cli carries its address. The scan’s CC BY 3.0 credit is shown wherever its renders are. Nothing derived from it is committed without the owner’s approval.

**A stand-in made in code (Claude’s call).** Tests need answers known in advance, so they build a small stand-in in the same file formats as the real data: today’s low-poly procedural head as the mean, a handful of made-up shape modes, a few expression shapes. Stand-in “scans” are the stand-in head with chosen weights, a known rigid move, noise and a fresh mesh, so a fit must recover weights and move the test already knows.

**What the tests cover.**

- **Solvers:** the dense solve and the sparse iterative solve against systems with known answers; the same bytes with no worker threads and with several.
- **Fitting:** alignment recovers a planted move; the shape fit recovers planted weights within tolerance; refinement lowers the distance every round; the bake reproduces a planted bump as the expected normals; colour transfer keeps a planted pattern.
- **Learning:** a shape space learned from stand-in fits recovers the planted modes.
- **Sliders:** each region slider moves its measurement by the amount asked and holds the rest of its family; drags are reached; out-of-range warnings fire at the edge and not before.
- **Recipes:** validation catches procedural-only fields on a standard head; `extends` and `blend` work across layers; formatting is canonical.
- **Rendering:** the two-layer skin, the scattering profile, cornea refraction and the hair gloss layers each drawn on a small test object by every device, held to the software device’s pixels; and the real-time and path-traced frames of a test slab and a test eye held to each other within a threshold.

Painted skin is tested the same way: its maps are the same bytes with any thread count, each tone, age and region slider moves its measured statistic in the right direction, and the skin swap and statistics checks run on the stand-in data with thresholds known in advance.

**The example (Claude’s call).** `examples/realistic-face` fits a stand-in scan, sets a few sliders, drags the nose tip, plays three expressions and prints the fit report and measurements, so CI can compare its output exactly. Its README shows the same steps on the downloaded data, which is how the proof is run on the owner’s Mac.

**Docs.** A new reference page for the standard head, scan fitting and sliders; updates to the face and character format pages, commands and rendering; a roadmap entry per milestone.

## Left to the builder, and later milestones

**Left to the builder.**

- The exact names of fields, commands and files. The ones above are working names.
- Solver details (preconditioner, iteration counts, tolerances), as long as results are the same bytes everywhere.
- The full list of region sliders and their measurements, within the families above.
- The proof’s thresholds, tuned on stand-in data and confirmed on the first real run.
- Where the joined base and the cached slider directions live on disk, and how the cache is keyed.
- How sparse glTF accessors are read and written, and whether the GPU keeps blend shapes sparse. The identity modes are baked into the rest mesh on the CPU either way; only the 53 expressions are live.
- How the work splits into PRs, one roadmap item each.

**Later milestones.**

*Diagram: The close-up face comes first; motion, hair, body and cloth build on it (later milestones · in order, not to scale)*

Each later milestone gets its own design when it starts, built on what milestone 1 leaves behind: the base head, the fitting tools, the layered sliders and the matched renderers. The editor gets panels for sliders, drags and sculpting as each milestone lands, running the same commands an agent uses.
