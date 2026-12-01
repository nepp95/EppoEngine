# Rendering pipeline

`SceneRenderer` is a physically based deferred renderer. It owns the frame data, the draw list and the geometry and
lighting passes; every other stage is a feature class in `EppoEngine/Source/Renderer/Features/` that records its
own passes into the shared `SceneRenderContext`.

## Frame order

All of a frame is recorded in one render command (`SceneRenderer::RecordFrame`):

| Step | Owner | Shader(s) | Output |
| --- | --- | --- | --- |
| Upload | `SceneRenderer` + features | — | frame, light, shadow, environment buffers; draw list |
| Atmosphere (physical sky only) | `AtmosphereRenderer` | `atmosphereTransmittance`, `atmosphereMultiScattering` (when the atmosphere changes), `atmosphereSkyView` (compute) | atmosphere LUTs |
| Environment bake (only when the sky changed) | `EnvironmentRenderer` | `iblSkyToCube`, `iblEnvironmentMip`, `iblIrradiance`, `iblPrefilter`, `iblDfgLut` (once) | environment / irradiance / prefilter cubes, DFG LUT |
| Shadow maps | `ShadowRenderer` | `shadowDepth` | 4 directional cascades, point light cube array |
| G-buffer | `SceneRenderer` | `geometry` | GB0-GB4 + depth (layout in `Includes/gbuffer.hlsli`), opaque and masked materials only |
| Contact shadows | `ShadowRenderer` | `contactShadows` (compute) | directional light visibility |
| Ambient occlusion | `AmbientOcclusionRenderer` | `gtaoDepth`, `gtaoMain`, `gtaoDenoise` (compute) | GTAO visibility term |
| Screen-space reflections | `ReflectionRenderer` | `ssrHiZ`, `ssrTrace` (compute) | reflected radiance + confidence |
| Deferred lighting | `SceneRenderer` | `lighting` | pre-exposed HDR scene color |
| Sky | `EnvironmentRenderer` | `skybox` | background pixels of the scene color |
| Volumetric fog (when enabled) | `VolumetricFogRenderer` | `volumetricFogInject`, `volumetricFogIntegrate` (compute), `volumetricFogApply` | froxel volume, composited over the scene color |
| Transmission source (only with transmissive draws) | `ForwardRenderer` | `downsample` | mip-mapped copy of the opaque scene color |
| Forward | `ForwardRenderer` | `forward` | blended and transmissive surfaces, back to front, over the scene color |
| Temporal anti-aliasing | `TemporalAntiAliasingRenderer` | `taaResolve` (compute) | resolved HDR scene color (the input of reflection history, bloom and tonemap) |
| Reflection history | `ReflectionRenderer` | `downsample` | mip-mapped copy of the resolved color for the next frame's SSR |
| Exposure | `PostProcessRenderer` | `exposureHistogram`, `exposureAdapt` (compute) | exposure buffer for the next frame (meters the lit color from before TAA) |
| Bloom | `PostProcessRenderer` | `bloomDownSample`, `bloomUpSample` | bloom pyramid |
| Tonemap | `PostProcessRenderer` | `tonemap` | final RGBA8 sRGB image (`GetFinalImage`) |
| Debug wireframes | `SceneRenderer` | `wireframe` | drawn over the final image |

## Units and exposure

Lighting is photometric, so a scene lit like the real world needs an exposure like a real camera:

- Directional light `Intensity`: illuminance in **lux** (sun ~100,000 lx).
- Point light `Intensity`: luminous power in **lumens** (60 W bulb ~800 lm); the renderer converts to candela.
- `EnvironmentSettings::Intensity`: luminance in **cd/m²** of a sky color or skybox value of 1.0.
- Emissive material values are display-relative (glTF has no emissive units): they bypass exposure.
- Exposure is **EV100**, manual or automatic (histogram metering). Lighting is *pre-exposed*: every pass that
  outputs radiance multiplies by `ExposureData::Exposure` before storing it, which keeps physical values inside
  half-float range. Shaders read it from the exposure structured buffer.

With `EnvironmentSettings::PhysicalSky`, the directional light's intensity is the sunlight **outside** the
atmosphere (about 120,000 lux). The atmosphere attenuates and tints it before any lighting pass sees it, and the sky's
luminance follows from it, so `EnvironmentSettings::Intensity` is not used.

Scenes saved before version 2 used unitless intensities; `SceneSerializer` converts them on load
(see `SceneSerializer_Version1Scene_MigratesLightingToPhysicalUnits`).

## Shading model

`Includes/brdf.hlsli`: GGX + height-correlated Smith visibility + Schlick Fresnel with multiple-scattering energy
compensation, Lambert diffuse, and a clearcoat lobe. Image based lighting (`Includes/environment.hlsli`) uses the
split-sum approximation with a DFG LUT, specular occlusion and multi-bounce AO. Sheen uses the Charlie distribution
with Neubelt visibility; its directional albedo (stored in the DFG LUT's blue channel) scales the base layer down so
the sum stays energy conserving. Supported glTF extensions: `KHR_materials_emissive_strength`, `KHR_materials_ior`,
`KHR_materials_specular`, `KHR_materials_clearcoat`, `KHR_materials_sheen`, `KHR_materials_transmission`.

`Includes/material.hlsli` (`EvaluateMaterial`) turns factors and textures into shading inputs and is shared by the
geometry and forward passes, so a material looks the same whichever path draws it.

## Transparency

`Material::IsTransparent` (alpha mode `Blend` or a transmission factor above zero) routes a primitive away from the
G-buffer and the shadow maps into `ForwardRenderer`:

- Transparent primitives are drawn one instance at a time, sorted back to front by the distance from the camera to
  the mesh bounds' center. Overlapping parts of one mesh are not sorted.
- The pass tests against the opaque depth but does not write it, and blends premultiplied: alpha is coverage, as in
  glTF.
- Transmission is thin-walled. The surface samples a mip-mapped copy of the opaque scene at its own pixel, at a mip
  chosen by roughness (scaled by IOR), tinted by the base color and reduced by what the surface reflects. Refraction
  offsets and volume absorption (`KHR_materials_volume`) are not modeled, and transparent surfaces do not see each
  other through transmission.
- Transparent surfaces cast no shadows and are not part of GTAO or contact shadows.

## Shadows and occlusion

- The sun uses cascaded shadow maps filtered with PCSS: a blocker search finds the average occluder depth and the
  penumbra grows with the occluder-receiver distance times the light's `AngularDiameter`, so contact points stay
  sharp and distant casters soften. Filter taps use hardware comparison samplers on a per-pixel rotated Vogel disk.
- Contact shadows march a short screen-space ray towards the sun to catch occlusion below shadow map resolution.
- GTAO (horizon-based, XeGTAO-style) replaces SSAO. It occludes indirect light only, with multi-bounce and specular
  occlusion derived from it; baked material AO additionally micro-shadows direct light.
- Several of these use per-pixel noise varied by frame index, which temporal anti-aliasing resolves.

## Temporal anti-aliasing

With `AntiAliasingMode::Temporal` (the default), `SceneRenderer` offsets the projection by a sub-pixel Halton (2, 3)
jitter every frame. `FrameData::Projection`, `ViewProjection` and their inverses are jittered and match the depth
buffer; `UnjitteredViewProjection` and `PreviousViewProjection` are not. Use the unjittered matrix for anything
drawn after the resolve (the debug wireframes do).

`taaResolve` reprojects the history from depth (camera motion only; there are no per-object motion vectors), samples
it with a Catmull-Rom filter, clips it to the variance box of the current 3x3 neighborhood in YCoCg and blends 10 % of
the jittered frame in, in a luminance-compressed space. Moving objects and disocclusions are handled by the clipping,
so fast-moving objects can leave a faint short trail.

History buffers hold the previous frame's pre-exposure. `ExposureData::PreviousExposure` gives the multiplier it was
exposed with, so temporal passes rescale history by `Exposure / PreviousExposure`.

## Screen-space reflections

`ReflectionRenderer` builds a min-depth pyramid (Hi-Z) and marches one ray per pixel through it, along the mirror
direction blended towards the normal for rough surfaces. A hit reads last frame's resolved color at the reprojected
hit point, from a mip that matches the roughness lobe's width at the hit distance. Hits are rejected when the ray
passed further than `ReflectionSettings::Thickness` behind the surface it found, landed on the sky or a back face, or
left the screen. Confidence also fades near screen edges, for rays towards the camera and towards `MaxRoughness`.

The lighting pass blends the result over the prefiltered environment for the base specular lobe by confidence.
Clearcoat, sheen and transparent surfaces keep using the environment only.

## Physical sky

`AtmosphereRenderer` implements Hillaire 2020 ("A Scalable and Production Ready Sky and Atmosphere Rendering
Technique") for an Earth-like planet (`Includes/atmosphere.hlsli`, distances in km). Rayleigh and Mie scattering
thin out exponentially with altitude, and ozone absorbs in a layer around 25 km. `AtmosphereSettings` scales each
relative to Earth.

- The transmittance LUT (256x64) and multiple scattering LUT (32x32) depend only on the medium. They are rebuilt when
  `AtmosphereSettings` changes.
- The sky view LUT (192x108) holds in-scattered light around the camera for the current sun and altitude. It is
  rebuilt every frame. The sky pass samples it per pixel and adds the sun disk (with limb darkening). Below the
  horizon it adds the lit ground, seen through the air in between.
- The environment cube is baked from the same model, without the sun disk, which the directional light provides
  with shadows. It is rebaked when the sun's direction or color changes, or when the camera's altitude changes by
  50 m. The cube holds luminance per lux of sunlight, so changing the sun's intensity does not rebake.
- `SceneRenderer` multiplies the directional light by the CPU-integrated transmittance towards the sun
  (`AtmosphereRenderer::ComputeTransmittance`). Every pass that reads `LightData` therefore sees a dimmer, redder
  sun near the horizon, and no sun after it sets.
- There is no aerial perspective volume: distant geometry is not hazed by the atmosphere itself. Use volumetric fog
  for haze within the scene.

## Volumetric fog

`VolumetricFogRenderer` fills a froxel grid (16x16 pixel tiles, 64 depth slices distributed quadratically up to
`MaxDistance`) with exponential height fog.

- **Inject.** Each froxel computes the light it scatters towards the camera: the sun through a single comparison
  tap of the cascades (`DirectionalShadowSingleTap`), every point light through its cube (`PointShadowSingleTap`),
  and the sky from the irradiance cube, isotropically. The Henyey-Greenstein phase uses `Anisotropy`.
- **Integrate.** Each column is integrated front to back with the analytic per-slice integral.
- **Apply.** The result is composited over the opaque scene and sky (`color * transmittance + in-scattering`). The
  forward pass applies the same volume to transparent surfaces at their own depth.

Froxel sample depths are jittered per frame, and temporal anti-aliasing resolves the noise.

## Shader conventions

- Shared struct layouts live in `Resources/Shaders/Includes/*.hlsli` and are mirrored in C++ (most in
  `Renderer/Features/SceneRenderData.h`). Change both sides together; `static_assert`s guard the sizes.
- Push constants are always `ConstantBuffer<PushConstants> uPC : register(b0, space0)` with `PUSH_CONSTANTS`
  (DX12 reflection finds them by the name `uPC`).
- Sets 1 and 2 are the bindless heaps (`ResourceDescriptorHeap` / `SamplerDescriptorHeap`). Static bindings live in
  set 0, and a pass must set exactly the resources the shader uses: DXC strips unused declarations.
- Vertex inputs are reflected into the input layout, so a vertex shader must reference every `MeshVertex`
  attribute (see `shadowDepth.hlsl`), or the remaining offsets shift.
- A source with `CSMain` is a compute shader; dispatch it through a `ComputePass`.
- Resolve bindless views (`GetBindlessIndex`) before a frame's passes bind the heap, i.e. in a feature's upload
  step: registering a view can grow the heap and invalidate descriptor sets already bound in the command list.
- nvrhi only tracks resource states for resources in binding sets. A pass that reads or writes a texture through
  `ResourceDescriptorHeap` must transition it itself (`setTextureState`), including between dispatches that write
  and then read it.

## Adding a render feature

1. Write the shader(s) in `EppoEditor/Resources/Shaders/` and add the names to `s_EngineShaderNames` in
   `Renderer.cpp` (the exporter packs exactly that list).
2. Add a class under `Renderer/Features/` that creates its passes (`RenderUtils::CreateFullscreenPass`,
   `RenderUtils::CreateComputePass`) and exposes `Prepare` (CPU, main thread), an upload step and `Render`
   (render thread) methods taking the `SceneRenderContext`.
3. Wrap each recorded step in a `ScopedGpuPass` so it shows up in the Scene Renderer panel, and add its row to
   `SceneRenderer::RenderGui`.
4. Call it from `SceneRenderer::PrepareRenderData` / `RecordFrame` and resize it in `SceneRenderer::Resize`.
5. If it has settings, add them to `Scene`, write and read them in `SceneSerializer` (`Serialize` and
   `DeserializeScene`), copy them in `Scene::Copy` and expose them in the Scene Settings panel. See
   [Adding a component](../adding-a-component.md) for how the JSON keys are read.
