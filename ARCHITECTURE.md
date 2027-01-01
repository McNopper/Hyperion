# Architecture

This document is the detailed design of Hyperion, the offline path tracer and reference renderer
of the family: its layers, its module contract, what one frame records, its GPU scene and the
way it plugs into Harmonia's application host. How Hyperion sits in the whole engine (the five
repositories, the layer stack of the engine, the host contract, the start-up and capture
sequences) is described once, in [Harmonia's ARCHITECTURE.md][harmonia-arch]; this document does
not repeat it.

Hyperion's own code is small and sits on top of two libraries (Harmonia and, through it,
Aether). It is organized in four layers. Each layer depends only on the layers below it:

| Layer (top to bottom) | Module | Directory | Content |
|-----------------------|--------|-----------|---------|
| host | `demo` | `src/demo/` | The executable: `Application`, the subclass of Harmonia's application host that wires scene, camera and animation to the renderer, and `main.cpp` |
| renderer | `hyperion/renderer` | `src/hyperion/renderer/` | `PathTracer` (per-frame recording), `ShaderBindingTable`, `SamplingPlan` |
| scene | `hyperion/scene` | `src/hyperion/scene/` | `Scene`: the GPU scene layout for ray tracing and the top-level acceleration structure; `PhotonSources` |
| vocabulary | `hyperion` | `src/hyperion/ShaderPaths.hpp` | The shader file names that the other modules share |

The rules:

- An include may point downward only: the demo may include every other module, the renderer
  may include the scene and the vocabulary, and the scene may include the vocabulary. An
  include upward, or between two modules without an `allow` line, is a violation.
- Includes of Harmonia, slang-math, SDL3, VMA and volk are external and always allowed. An
  include of an Aether header is a violation: the description's types reach Hyperion through
  Harmonia's headers (seam 1).
- Hyperion never depends on Theia. The two renderers are siblings; code that both of them need
  moves down into Harmonia. An include of a `theia/` path is a violation.
- Files must not include each other in a cycle.

The diagrams below are generated from the contract and show the drill-down: the layer stack,
each layer's modules, and the nested modules. They are compared with the contract on every run
of `tools/check_arch.py` and are not edited by hand. The hand-written diagrams are written for
Mermaid v13 with the grid layout, like every diagram of the family.

[harmonia-arch]: https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md

<!-- check_arch: diagram BEGIN -->
### the layers

```mermaid
block-beta
    columns 4
    host["host"]:4
    renderer["renderer"]:3
    space
    scene["scene"]:2
    space:2
    vocabulary["vocabulary"]
    space:3
```

### layer host - the modules

```mermaid
block-beta
    columns 4
    demo["demo"]:4
```

### layer vocabulary - the modules

```mermaid
block-beta
    columns 1
    hyperion["hyperion"]
```

### hyperion - the nested modules

```mermaid
block-beta
    columns 3
    hyperion_renderer["hyperion/renderer"]:3
    hyperion_scene["hyperion/scene"]:2
    space
```
<!-- check_arch: diagram END -->

## The machine contract

```arch
scan: src
extensions: .hpp, .cpp
exclude: build, _deps, .git
unclassified: error
external: SDL3, harmonia, slang-math, vma, volk
forbidden: theia, aether
quotes_relative: true
repo_fallback: false
cycles: true
namespace_root:
namespace_module:
namespace_require:
unresolved: info
within_layer: deny              # undeclared same-layer edges: violations
header_size: error               # the standing bloat rule (hard gate)
smells: report                 # refactoring-catalog proxies: report-only signals

layer vocabulary
layer scene
layer renderer
layer host

module hyperion in vocabulary
module hyperion/scene in scene
module hyperion/renderer in renderer
module demo in host

allow hyperion/scene -> hyperion
allow hyperion/renderer -> hyperion
allow hyperion/renderer -> hyperion/scene
allow demo -> hyperion
allow demo -> hyperion/scene
allow demo -> hyperion/renderer
```

The keys of the block mean the same in every repository of the family;
[Harmonia's ARCHITECTURE.md, The machine contract][harmonia-contract] explains them. In this
contract the stack is, bottom first, `vocabulary`, `scene`, `renderer`, `host`; the four modules
are `hyperion` (the vocabulary), `hyperion/scene`, `hyperion/renderer` and `demo`; and the six
`allow` lines permit exactly the downward edges. Hyperion-specific lines:

- `external: SDL3, harmonia, slang-math, vma, volk`: the include roots of other
  repositories and libraries. They are counted and reported, never violations.
- `forbidden: theia, aether`: an include whose path starts with `theia` is a violation.
  `forbidden: aether`: seam 1 - a renderer consumes the engine's types and includes no header of
  the description library (`tools/check_seams.toml` states the same rule).
- The namespace knobs are not set. Hyperion's classes live in `namespace hyperion` by
  convention; the check does not enforce it.

[harmonia-contract]: https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md#the-machine-contract

## The modules

| Module | File | Responsibility |
|--------|------|----------------|
| `hyperion` | `ShaderPaths.hpp` | The compiled stage names (`raygen`, `closesthit`, `intersection`, `miss`, `shadow_miss`, `anyhit`) that the other modules share |
| `hyperion/scene` | `Scene.hpp`, `Scene.cpp` | `GpuInstance` (32 bytes, std430) and `Scene : harmonia::scene::SceneBase`: the global vertex and index buffers, instance rows, light buffer, two emissive inventories with their CDFs (next-event estimation and photons), photon media; owns the TLAS handle; `updateTlas()` |
| `hyperion/scene` | `PhotonSources.hpp`, `PhotonSources.cpp` | `PhotonLightMedium` and `analyzePhotonSourceMedia()`: which light or emitter lies inside which medium, decided by parity ray casts against the host triangle arrays; a source that cannot be classified is counted so the renderer fails instead of dropping energy |
| `hyperion/renderer` | `PathTracer.hpp`, `PathTracer.cpp` | `FramePushConstants` (the shared `harmonia::PushConstants` plus photon and SMS fields), the camera UBO, the indirect command buffers, the AOV buffer; `render()` records one bounded frame; `frameReady()` and `recordContinuation()` drive the continuations |
| `hyperion/renderer` | `SamplingPlan.hpp` | `samplingPlan()`: how `--spp` maps onto frames and samples per dispatch |
| `hyperion/renderer` | `ShaderBindingTable.hpp`, `ShaderBindingTable.cpp` | The SBT buffer: one ray-generation record, two miss records and four hit groups |
| `demo` | `Application.hpp`, `Application.cpp` | `hyperion::Application`, the host subclass (see [The host wiring](#the-host-wiring)); `DemoConfig` holds the Hyperion flags |
| `demo` | `main.cpp` | The command line: eleven Hyperion flags plus the shared flags of Harmonia's `CliParser`; exit code 2 on a bad argument |

The shaders live in `shaders/`: the stages of the ray pipeline (`raygen.slang`, `closesthit.slang`
and its position-fetch variant, `intersection.slang`, `miss.slang`, `shadow_miss.slang`,
`anyhit.slang`, `hit_geometry.slang`), the specular-manifold-sampling adapters (`sms_scene`,
`sms_sample`, `sms_prior_build`, `sms_resolve`) and the opt-in photon path (`photon_*`). Every
one of them imports the shared modules of Harmonia: the OpenPBR BSDF, the path integrator, the
medium walk and the SMS solver.

## The frame in Hyperion

Hyperion renders `--spp` samples per pixel as `SamplingPlan` says: a capture runs N frames of one
sample each (divided by the photon batch when that path is on) and accumulates them; the
interactive window traces one sample per dispatch and accumulates progressively. The columns name
what records the stage; the last column is Harmonia's host, which Hyperion does not change.

```mermaid
---
config:
  layout: grid
---
flowchart TB
  classDef demo fill:#e6f4ea,stroke:#2e7d32,stroke-width:1px,color:#1b5e20
  classDef pt fill:#fce4ec,stroke:#c2185b,stroke-width:1px,color:#880e4f
  classDef gpu fill:#fff3e0,stroke:#ef6c00,stroke-width:1px,color:#e65100
  classDef host fill:#e8eaf6,stroke:#3f51b5,stroke-width:1px,color:#1a237e
  classDef alt fill:#fafafa,stroke:#757575,stroke-width:1px,stroke-dasharray:6 4,color:#424242
  classDef hdr fill:none,stroke:none,color:#616161,font-weight:bold

  H1["Application (demo)"]@{ row: 1, column: 1 }
  H2["PathTracer records"]@{ row: 1, column: 2 }
  H3["ray pipeline on the GPU"]@{ row: 1, column: 3 }
  H4["Harmonia host"]@{ row: 1, column: 4 }

  RECORD["Application::record<br/>animation clock, stamp, deform, TLAS update,<br/>accumulation reset, PathTracer::render"]@{ row: 2, column: 1 }
  DESC["frame descriptors<br/>CameraData, frame set, scene set"]@{ row: 3, column: 2 }
  RT["ray pipeline bound<br/>push constants, indirect dispatch<br/>vkCmdTraceRaysIndirect2KHR"]@{ row: 4, column: 2 }
  RAYGEN["raygen.slang<br/>jitter, thin lens, the path loop"]@{ row: 5, column: 3 }
  TRACE["closest hit: hit_geometry, shadeSurface,<br/>integrateSurface (shared), shadow rays<br/>miss: environment with MIS, medium walk"]@{ row: 6, column: 3 }
  OUT["haze composite, NaN and Inf guard,<br/>HDR image and AOV buckets"]@{ row: 7, column: 3 }
  SMS["SMS batches through SmsPass<br/>sms_sample, prior_build, queue control, resolve<br/>continuations until frameReady()"]@{ row: 8, column: 2 }
  PHOTON["opt-in photon path (--photon-mode volume)<br/>photon trace, bitonic sort, photon-camera rays<br/>replaces the dispatch and the path loop"]@{ row: 6, column: 2 }
  ACC["accumulation"]@{ row: 9, column: 4 }
  PRES["window: glare, tone map, present<br/>capture: EXR and PNG"]@{ row: 10, column: 4 }

  RECORD --> DESC
  DESC --> RT
  RT --> RAYGEN
  RAYGEN --> TRACE
  TRACE --> OUT
  OUT --> SMS
  RT -.-> PHOTON
  PHOTON -.-> SMS
  SMS --> ACC
  ACC --> PRES

  class RECORD demo
  class DESC,RT,SMS pt
  class RAYGEN,TRACE,OUT gpu
  class ACC,PRES host
  class PHOTON alt
  class H1,H2,H3,H4 hdr
```

- **The recording** (`PathTracer::render()`) is bounded. It writes the frame descriptors, binds
  the ray-tracing pipeline that Harmonia creates (`harmonia::renderer::Pipeline`, four hit groups
  in a fixed order: triangle radiance, triangle shadow, sphere radiance, sphere shadow; only the
  shadow groups carry an any-hit shader), pushes the frame constants and dispatches the rays
  indirectly (`vkCmdTraceRaysIndirect2KHR`; the indirect command buffer is written at creation
  and on resize only). Shader invocation reorder is used when the device advertises it.
- **The path loop** (`shaders/raygen.slang`) is the shared estimator: per sample a jitter and a
  thin-lens position, then `TraceRay` in a loop. A closest hit reconstructs the geometry, shades
  the surface with the shared `integrateSurface()` (next-event estimation against emissive
  triangles, emissive spheres, the environment map and the analytic lights, all through the
  OpenPBR BSDF), casts shadow rays, and continues, walks through media, or terminates by Russian
  roulette. The ray payload carries the distance to the primary surface for the distance haze.
  The ray-generation shader writes the current dispatch only; the shared accumulation pass owns
  the history.
- **Continuations.** A frame that runs specular manifold sampling records its first bounded
  batch, then reports through `IFrameCompletion` how much work remains; the host submits and
  waits, and `recordContinuation()` records the next batch until `frameReady()` is true. The
  host never accumulates an unfinished frame; a failed check fails the frame.
- **Photon path.** `--photon-mode volume` is experimental and off by default: a photon trace
  (resumed through continuations), a bitonic sort into the shared photon map, and a
  photon-camera pass replace the dispatch and the path loop above.
- **Output.** The scene stages of the host accumulate the frame; in the window the display
  stages add the lens glare and tone map, in a capture `ImageCapture` writes the raw EXR (and,
  with `--aov`, the AOV EXR) and the tone-mapped PNG. What the estimator computes is in
  [README: How the path tracer works](README.md#how-the-path-tracer-works).

## The GPU scene

`hyperion::Scene` subclasses Harmonia's `SceneBase` and is the `ISceneBuilder` that
`SceneLoader` streams into. The geometry itself (vertices, indices, BLAS, analytic spheres) is
produced by Harmonia's `scene_rt`; Hyperion adds `createTriangleMesh()`, `addSphereMesh()`,
`buildSceneBuffers()` and `finishBuild()`.

| GPU item | Content |
|----------|---------|
| `scene.instances` (`GpuInstance[]`, 32 bytes) | mesh and material index, vertex and index offset, geometry kind (mesh or sphere), sphere radius, flags |
| `scene.vertices`, `scene.vertexRest` | the global object-space vertex array (Harmonia `GpuVertex`), and the rest pose for skins and morphs |
| `scene.indices` | one global index buffer; the offset of a mesh is in its instance row |
| `scene.materials`, `scene.lights` | Harmonia `GpuMaterial` rows and the analytic lights |
| `scene.emissiveTriangles`, `scene.emissiveCdf` | the emissive inventory for next-event estimation, built by `scene_rt` |
| `scene.photonEmissives`, `scene.photonEmissiveCdf`, `scene.photonLightMedia`, `scene.photonEmitterMediumModes` | the photon inventory (textured emitters included) and the medium analysis of `PhotonSources` |
| acceleration structures | one BLAS per unique mesh (Harmonia `scene_rt`), one TLAS built in `finishBuild()` with the update flag only when the scene is animated |

`updateTlas()` refits an animated scene and rebuilds a static one, following
`scene_rt::updateTlas()`. `PhotonSources` parity-casts lights and emitters against the host triangle
arrays to classify whether a source lies inside a medium; that analysis runs during the scene
build, while the arrays exist, and `Scene::finishBuild` then releases the host arrays and the
static mesh-local buffers as Theia does (`HYPERION_STATIC_HOST_MESH_DATA` and
`HYPERION_STATIC_MESH_LOCAL_BUFFERS`, both `release` by default). An emitter that overlaps only
its AABB is probed per sample in `photon_closesthit.slang`.

## The host wiring

`src/demo/Application.hpp` declares `class Application final : public harmonia::app::App,
harmonia::app::IRenderer, harmonia::app::IFrameCompletion`. The interfaces are Harmonia's
([Static view of the interfaces][harmonia-interfaces]); Hyperion implements them as follows.
`App` is the window host of a `RenderSession` - Harmonia's frame orchestration without a
window - which it drives with this `Application` as the client, so the hooks below are the
session's `ISessionClient` and no source of Hyperion names the session.

| Interface member | Hyperion's implementation |
|------------------|---------------------------|
| `App::renderer()`, `App::sceneBuilder()` | the `Application` itself, and its `Scene` |
| `App::onInitialize()` | creates the ray-tracing pipeline (recursion depth 2), the shader binding table, the G-buffers and the interactive accumulation |
| `App::onSceneLoaded()` | applies the scene overrides (`--spp`, `--depth`), checks the capture plan, places the camera, builds the `Scene` (`SceneBase::build()`), creates the deformation pass and the descriptors, and creates the `PathTracer` |
| `App::offscreenFrameCount()` | the frame count of `SamplingPlan` for the requested `--spp` |
| `App::onEvent()` | the `S` key saves the scene-referred image as EXR |
| `App::onSceneUnload()` | destroys the deformation pass, the `Scene` and the `PathTracer` before a reload |
| `IRenderer::record()` | the animation clock stamps the scene, the deformation pass runs, the TLAS is updated, the accumulation restarts unless a sequence capture is active, then `PathTracer::render()` records the frame |
| `IRenderer::frameCompletion()`, `IFrameCompletion::ready()`, `recordContinuation()` | the `Application` itself; readiness and the next batch come from the `PathTracer` |
| `IRenderer::gNormalView()`, `gDepthView()`, `aovBuckets()` | the G-buffers for the shared denoiser and the light-path AOV buckets for `--aov` |

Not overridden: `App::onBeforeSceneStages()`, `App::onSceneFrameReady()`, `App::onUpdate()` and
`App::onResized()`, which keep their defaults. The flags are in
[README: Command-line flags](README.md#command-line-flags).

[harmonia-interfaces]: https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md#static-view-of-the-interfaces

## Changing the contract

| Change | What to do |
|--------|------------|
| A new file inside an existing module directory | Nothing; the contract covers it. |
| A new directory below `src/` | Declare it with a `module` line in its layer and add an `allow` line for every module that includes it. Until then the check reports an unclassified module. |
| A new permitted dependency | Add an `allow <consumer> -> <provider>` line. It must respect the layer order: an edge from a lower to a higher layer is a violation even when it is declared. |
| A change to the layers, modules or edges | Regenerate the diagram section with `python tools/check_arch.py --diagram`. A stale diagram is reported as diagram drift. |

The diagram section between the two `check_arch` markers and the `arch` block are the only
machine-read parts of this document. Everything else is prose. How to change a contract, with
the procedure and the `--derive` draft, is in [Harmonia's ARCHITECTURE.md][harmonia-change].
Running the check, its output lines and its exit codes are described once, in
[tools/README.md](tools/README.md). The seam gate runs the same way:
`python tools/check_seams.py --repo .`, with the rules in `tools/check_seams.toml`.

[harmonia-change]: https://github.com/McNopper/Harmonia/blob/main/ARCHITECTURE.md#changing-the-contract

## Build targets mirror the layers

`CMakeLists.txt` expresses the same dependency direction with link targets, so an include
against the direction also fails at link time.

| CMake target | Module | Links |
|--------------|--------|-------|
| `hyperion_vocab` (interface) | `hyperion` | Harmonia |
| `hyperion_scene` (static library) | `hyperion/scene` | Harmonia |
| `hyperion_renderer` (static library, alias `hyperion_lib`) | `hyperion/renderer` | `hyperion_scene`, Harmonia |
| `hyperion_demo` (static library) | `demo` | `hyperion_renderer`, `hyperion_scene`, `hyperion_vocab`, Harmonia |
| `hyperion` (executable) | `src/demo/main.cpp` | `hyperion_demo` |
