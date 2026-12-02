# RBDOOM-3-BFG: DLSS and ray tracing fork

This is an independent fork of [RBDOOM-3-BFG](https://github.com/RobertBeckebans/RBDOOM-3-BFG) by Robert Beckebans and contributors, maintained by Geffen111. It adds native NVIDIA DLSS, Reflex and Frame Generation, ray-traced shadows, reflections, ambient occlusion and bounced light, and a set of other rendering features, through NVRHI and without injection tools such as ReShade.

It is not affiliated with or endorsed by id Software, ZeniMax Media, Bethesda, NVIDIA or the upstream RBDOOM-3-BFG project. Questions and bugs about this fork belong here, not upstream.

The upstream readme follows unchanged after this section.

## Scope and testing

This fork is a personal project. It is built and tested on one machine: Windows 11, an RTX 5090, and DX12 (`r_graphicsAPI dx12`). It is public so others can use it or build on it, but nobody else has tested it, and it has never been built on Linux or macOS.

**Vulkan.** Everything ray traced, DLSS, Ray Reconstruction, Reflex, Frame Generation and HDR output is DX12 only. On Vulkan those settings do nothing, and the game falls back to shadow maps, SSAO, the baked light grid and TAA. The raster features compile for Vulkan too, but only the older ones were checked there (the "Vulkan" column below). Parallax occlusion mapping and the newer ones (detail normals, wetness, clear coat, contact shadows, area lights, glass refraction, fog volumes, decal detail) have never been run on Vulkan. Testing Vulkan is not planned here, because the maintainer doesn't play on it. If you run the fork on Vulkan, reports and pull requests are welcome.

## Status

"Tested" means checked with screenshots, and usually timed, on the machine above. "Untested" means the code is built for that API but has never been run on it.

| Feature | DX12 | Vulkan |
|---|---|---|
| Per-object motion vectors | Working | Tested |
| DLSS: DLAA and super resolution (Quality to Ultra Performance), through your own DLSS SDK | Working | DX12 only |
| DLSS Ray Reconstruction | Working | DX12 only |
| NVIDIA Reflex and DLSS Frame Generation (2x to 6x), through your own Streamline SDK | Working | DX12 only |
| Ray-traced shadows: world, movers, skinned characters, alpha-tested surfaces, soft shadows with a denoiser, no shadow maps for lights that don't need them | Working | DX12 only (shadow maps) |
| Ray-traced reflections, through glass and of entities out of view | Working | DX12 only |
| Ray-traced ambient occlusion | Working | DX12 only (SSAO) |
| Ray-traced light grid (bounced light) | First version | DX12 only (baked grid) |
| HDR output (scRGB, or HDR10 with Frame Generation) | Working, not judged by eye | DX12 only (SDR) |
| Volumetric lighting and fog | Working | Tested |
| Fog volumes from Doom 3 fog lights | Working | Untested |
| Soft particles, translucent fog, particle lighting, ambient dust | Working | Tested |
| Parallax occlusion mapping | Working | Untested |
| Detail normals | Working | Untested |
| Specular anti-aliasing | Working | Tested |
| BC7 texture compression | Working | Tested |
| Tone curves (AgX, PBR Neutral) and bloom | Working | Tested |
| Wetness and clear coat | Working | Untested |
| Contact shadows | Working | Untested |
| Sphere area lights | Working | Untested |
| Rough glass refraction | Working | Untested |
| Decal surface detail (blood, scorch marks) | Working | Untested |
| Persistent corpses, crouch options | Working (game code, either API) | |
| Spot reports (Backspace: a screenshot with the position and settings) | Working (game code, either API) | |
| Settings menu rows for the above (BC7, detail normals and spot reports are console only) | Working | Untested |

## Per-object motion vectors (2026-11-29)

Upstream's `_taaMotionVectors` buffer is reconstructed from depth and the camera alone. Monsters, animated meshes and moving brush entities get no motion of their own, and the buffer is all zero while the camera is still. Temporal anti-aliasing and any temporal upscaler therefore smear moving objects.

This fork adds a second pass after the camera pass. It redraws only the surfaces that moved since the previous frame and writes their real screen-space motion:

- **Rigid movers** use the entity's model matrix from the previous frame.
- **GPU-skinned meshes** use the previous frame's joint matrices, bound next to the current ones.
- The pass reproduces the depth prepass's vertex maths exactly and draws with a depth-equal test. It therefore writes only where that surface is the visible one.

Translucent, deforming, subview and 3D GUI surfaces keep the camera-only vectors. The pass only runs with TAA on, which is `r_antiAliasing 2` (the default) in this build: 0 is no anti-aliasing and 1 is SMAA.

New console variables:

| Cvar | Default | Purpose |
|---|---|---|
| `r_taaObjectMotionVectors` | `1` | Enables the per-object motion vector pass |
| `r_showMotionVectors` | `0` | Shows the motion vector buffer on screen: black is no motion, hue is direction, brightness is speed |
| `r_showMotionVectorsScale` | `16` | Motion, in pixels, that shows at full brightness in `r_showMotionVectors` |

Testing note: the `screenshot` command re-renders without advancing the game, so it always shows zero motion. Capture the game window instead.

## Building

Follow the upstream [Compiling on Windows](#compile_windows) steps below. This fork was built with:

- Visual Studio 2022 Build Tools (MSVC 14.44, Windows SDK 10.0.26100)
- CMake 4.4.4
- Vulkan SDK 1.4.363.0
- ISPC 1.32.0, unpacked to `tools/ispc/bin/ispc.exe`

From an empty `build` folder:

	> cmake -G "Visual Studio 17 2022" -A x64 -DFFMPEG=ON -DBINKDEC=OFF ../neo
	> cmake --build . --config Release --parallel

That build has everything except DLSS, Ray Reconstruction, Reflex and Frame Generation, which need NVIDIA SDKs you download yourself. They are switched on with `-DUSE_NGX=ON -DNGX_SDK_PATH=...` (see [DLSS](#dlss-dlaa-and-super-resolution)) and `-DUSE_STREAMLINE=ON -DSTREAMLINE_SDK_PATH=...` (see [Reflex and Frame Generation](#nvidia-reflex-and-dlss-frame-generation)), which can be combined. The shaders are compiled with the build into `base/renderprogs2`; copy that folder along with the exe.

## DLSS: DLAA and super resolution

DLSS replaces the engine's TAA resolve. It takes the same inputs: the HDR frame before tonemapping, the depth buffer, the per-object motion vectors above and the projection jitter. It writes the same output image, so everything after it (tonemapping, bloom, the HUD) is unchanged.

In DLAA mode the 3D view renders at the window size. In the super resolution modes it renders at the smaller size NVIDIA's optimal settings query returns for the mode, and DLSS upscales it to the window size. The HUD, menus and everything after tonemapping stay at the window size.

To build it, download the SDK yourself from [github.com/NVIDIA/DLSS](https://github.com/NVIDIA/DLSS), accept NVIDIA's license, unpack it outside this repository, then configure a separate build folder:

	> cmake -G "Visual Studio 17 2022" -A x64 -DFFMPEG=ON -DBINKDEC=OFF -DUSE_NGX=ON -DNGX_SDK_PATH=C:/path/to/DLSS ../neo
	> cmake --build . --config Release --parallel

The build copies `nvngx_dlss.dll` next to `RBDoom3BFG.exe`. Copy that DLL along with the exe when you install it. `-DNGX_DEV_DLL=ON` copies the SDK's development DLL instead, which adds NVIDIA's CTRL+ALT+F12 debug overlay.

In game:

| Cvar or command | Default | Purpose |
|---|---|---|
| `r_useDLSS` | `0` | Use DLSS instead of TAA. Needs `r_antiAliasing 2` (TAA) and `r_graphicsAPI dx12`. |
| `r_dlssMode` | `0` | 0 = DLAA (native resolution), 1 = Quality, 2 = Balanced, 3 = Performance, 4 = Ultra Performance |
| `r_dlssMipBias` | `1` | Apply NVIDIA's recommended texture mip bias, log2(render width / window width) - 1 |
| `r_dlssMipBiasOffset` | `0` | Added to that bias. Raise it if textures shimmer, lower it for more texture detail |
| `r_dlssPreset` | `0` | DLSS render preset hint: 0 lets DLSS choose, 10 = J, 11 = K, 12 = L, 13 = M |
| `dlssStatus` | | Prints whether DLSS is compiled in, available and in use (with the render size), and why not |
| `r_dlssLog` | `0` | Writes NVIDIA NGX logs under the save path (set at startup) |
| `r_dlssJitterScaleX`, `r_dlssJitterScaleY` | `1` | Debugging only: scale or negate the jitter sent to DLSS |

While DLSS is on, the engine uses a Halton jitter, the pattern NVIDIA trains DLSS on, whatever `r_taaJitter` says. DLAA uses 16 phases. The upscaling modes use NVIDIA's 8 x (window / render size)^2: 18 for Quality, 32 for Performance, 72 for Ultra Performance. If DLSS cannot run on a frame, a DLAA frame falls back to TAA and an upscaled frame is stretched to the window instead.

Tested on an RTX 5090 at 1600x900, with game time frozen and film grain off. Against native rendering without anti-aliasing, DLAA kept more edge sharpness than TAA (13.5 vs 12.5 mean luma gradient; native 15.3) and stayed about half as far from the native image (mean difference 2.3 vs 4.4). The jitter sign was chosen by testing all four sign combinations: the one used here was the sharpest and the closest to native.

Super resolution, same setup and a 1600x900 window. The render sizes are the ones NVIDIA's query returned. Sharpness is the mean luma gradient of the frozen scene (higher is sharper), and the difference is the mean difference from native without anti-aliasing (lower is closer). Both are measured on a crop that leaves out one light that keeps changing brightness even with game time frozen.

| Mode | Renders | Sharpness | Difference from native |
|---|---|---|---|
| Native, no AA | 1600x900 | 12.4 | 0 |
| TAA | 1600x900 | 10.9 | 1.47 |
| DLAA | 1600x900 | 11.2 | 1.35 |
| Quality | 1067x600 | 11.1 | 1.65 |
| Balanced | 928x522 | 11.1 | 1.88 |
| Performance | 800x450 | 11.0 | 2.62 |
| Ultra Performance | 533x300 | 10.0 | 4.74 |

Quality to Performance came out as sharp as TAA at full resolution. With a zombie walking toward the camera, no mode left a ghost trail behind it. During a fast camera turn, Performance and Ultra Performance showed stair-stepped edges on a bright specular highlight that the other modes did not. Setting `r_dlssMipBiasOffset 4` blurred the textures clearly (sharpness 11.2 to 7.5), which shows the bias reaches the material samplers. The recommended bias itself changed little in this scene, where most textures are magnified.

How it works: render targets the 3D view draws into (scene colour, depth, motion vectors, normals, AO, hierarchical Z, `_currentRender`) are created at the render size. They are resized at the frame sync point to the size the frontend used for the frame about to be drawn. `_taaResolved` and the LDR targets stay at the window size.

GPU cost at 3840x2160 on the RTX 5090, same corridor on alphalabs1, from `com_speeds 1` (which now also prints the GPU frame time and the motion vector plus TAA or DLSS time). Averages over two runs of 290 frames per mode, which agreed within 0.01 ms:

| Mode | Renders | GPU ms per frame | Of which TAA or DLSS |
|---|---|---|---|
| TAA | 3840x2160 | 2.11 | 0.28 |
| DLAA | 3840x2160 | 2.98 | 1.17 |
| Quality | 2560x1440 | 2.26 | 1.10 |
| Balanced | 2227x1253 | 2.15 | 1.09 |
| Performance | 1920x1080 | 2.17 | 1.26 |
| Ultra Performance | 1280x720 | 1.79 | 1.07 |

Doom 3 is light enough that rendering the scene at 4K takes under 2 ms on this card, and DLSS costs about 1.1 ms at 4K output whatever the input size. So upscaling roughly breaks even here, and DLAA costs about 0.9 ms more than TAA. Upscaling starts to pay once the scene gets more expensive, for example with ray tracing. The 4K image was also checked by eye in play.

Effects that copy the screen after the 3D view, such as the brief double vision when the player is hit, copy it into `_currentRender`. That image is a 3D render target, so it is smaller than the window while DLSS upscales. The copy used to be made at window size and was clipped to the top-left two thirds of the target, so a hit flashed a magnified block of the screen for a few frames. It is now scaled to the target (`idRenderBackend::CopyRender`). Checked with hits at 3840x2160 in DLSS Quality, with and without Ray Reconstruction and fog, against TAA.

The hell time, berserk and invulnerability effects also squeeze the whole screen into `_accum`, a fixed 512x512 image. The first version of that scaling shrank this copy too, by 512 over the window size (to a third of its width and about half its height at 1600x900, with or without DLSS), and the effects showed a small copy of the screen in a corner. `_accum` now keeps its own size. Checked with `g_testHelltimeFX 0`, `1` and `2` in TAA, DLSS Quality and DLSS Quality with Ray Reconstruction: the effects look the same in all three and line up with the view.

Not done yet: Vulkan.

## DLSS Ray Reconstruction

DLSS Ray Reconstruction (RR) is NVIDIA's denoiser and upscaler in one network. With `r_dlssRR 1` it takes the place of DLSS super resolution or DLAA, in whichever `r_dlssMode` is set, so soft ray-traced shadows (`r_rtShadowsLightRadius` above 0) come out clean instead of grainy. It needs `r_useDLSS 1` and `nvngx_dlssd.dll` next to the exe; the build copies it from the SDK with `nvngx_dlss.dll`.

RR needs guide buffers that describe the surfaces, so it can tell noise from texture detail. RBDOOM-3-BFG renders forward and had only a normals buffer, so while RR is on, the geometry buffer pass draws with `gbuffer_rr.ps.hlsl` into three more render-size targets:

- `_rrNormalRoughness`: world space shading normal, with linear roughness in alpha (NVIDIA's packed mode).
- `_rrDiffuseAlbedo`: diffuse albedo.
- `_rrSpecularAlbedo`: specular albedo, computed with the formula in the appendix of NVIDIA's RR integration guide.

The shader uses the ambient IBL pass's vertex shader, binding layout and material decode. It reads the same textures, texture matrices and parallax offset, and turns PBR and legacy Doom 3 specular maps into roughness the same way the lighting does. It also writes `_currentNormals` exactly as the normal geometry buffer shader does, so SSAO and SSR see no difference. Pixels without an opaque lit surface (sky, emissive-only and translucent surfaces) keep the guide's recommended sky values.

RR assumes every pixel's noise is independent. The soft shadow rays used interleaved gradient noise, a screen-space pattern TAA averages well but RR would read as structure. While RR is on they switch to a PCG hash of pixel, frame and light position. RR also gets at least 32 jitter phases, as the guide recommends.

| Cvar | Default | Purpose |
|---|---|---|
| `r_dlssRR` | `0` | Use Ray Reconstruction instead of DLSS super resolution or DLAA |
| `r_dlssRRPreset` | `0` | RR preset hint: 0 = default, 4 = D, 5 = E (NVIDIA recommends the default) |
| `r_dlssRRShowGuide` | `0` | Debugging: show a guide instead of the image, 1 = normals (negative components black), 2 = diffuse albedo, 3 = specular albedo. The view still goes through the tonemapper, so brightness is not to scale |

`dlssStatus` also prints whether RR is available and in use. If RR cannot start, it switches itself off and DLSS super resolution carries on.

Tested on the RTX 5090 on alphalabs1 with the HD texture mod, game time frozen, at 1600x900 DLAA:

- **Hard shadows:** RR matches DLSS by eye and is slightly sharper (mean luma gradient 17.2 against 16.4).
- **Soft shadows** (`r_rtShadowsLightRadius 12` and `24`): DLSS leaves diagonal hatching from the noise pattern across the penumbra, and RR is clean.
- **Panning** at 0.75 degrees per frame: RR kept the floor detail at least as well as DLSS, with no ghosting.
- **Frame-to-frame change:** higher with RR, almost all of it in the light that keeps pulsing even with game time frozen. RR follows the light's brightness more closely than DLSS's history does.

Cost at 3840x2160, same corridor, averages of two runs of 290 frames each:

| Mode | Renders | GPU ms per frame | Of which DLSS or RR |
|---|---|---|---|
| DLSS Quality, hard RT shadows | 2560x1440 | 2.68 | 1.12 |
| RR Quality, hard RT shadows | 2560x1440 | 4.66 | 3.12 |
| RR Quality, soft RT shadows (radius 8) | 2560x1440 | 4.68 | 3.13 |
| DLAA, hard RT shadows | 3840x2160 | 3.68 | 1.21 |
| RR DLAA, hard RT shadows | 3840x2160 | 7.98 | 5.62 |

RR costs about 2 ms more than DLSS in Quality mode at 4K, in line with NVIDIA's published figures. The extra geometry buffer targets and the soft shadow rays cost almost nothing.

System Options has a Ray Reconstruction row under NVIDIA DLSS. It shows "Needs DLSS" while DLSS is off, and why when RR is not available.

Not done yet:

- The optional colour-before-transparency guide, for particle ghosting.
- Vulkan.
- A GPL-clean denoiser for builds without the NVIDIA SDK.

## Ray-traced shadows

`r_rtShadows 1` traces a shadow ray per pixel and light, with inline ray queries (DXR 1.1) through NVRHI. It needs DX12, a GPU with DXR 1.1 support and `r_useShadowAtlas 1` (the default). It works without DLSS and needs no NVIDIA SDK.

It is a hybrid. Static and rigid moving geometry (the world, doors, lifts, props), alpha-tested static surfaces such as grates and catwalks, and GPU-skinned characters go into the ray tracing acceleration structures and are left out of the shadow maps. Alpha-tested materials whose test the shadow rays cannot repeat (animated, cinematic or generated textures, and blinking light decals), CPU-deformed models and entities with per-view shadow suppression still cast into the shadow map atlas, and the interaction shader multiplies the two shadows.

Alpha-tested surfaces are non-opaque in the acceleration structure. When a shadow ray meets one, it looks the triangle up in the same tables the reflections use (vertices, texture coordinates, material) and tests the material's alpha-test texture, so light passes through the holes. The volumetric fog's light injection does the same, so light shafts come through grates. Many Doom 3 grates are marked `noshadows`, but RBDOOM-3-BFG makes alpha-tested surfaces cast shadow maps anyway (`r_forceShadowMapsOnAlphaTestedSurfaces 1`, its default). The rays follow the same rule, so the two agree.

`noselfshadow` surfaces shadow everything except their own entity. Characters and static props both use them. Such surfaces are non-opaque too, and the shadow ray ignores them when it lights their own entity. Skinned characters are skinned a second time each frame by a compute shader (`rt_skinning.cs.hlsl`, the same maths as the vertex shaders), and each character gets one acceleration structure that is refitted every frame. Doom 3's character materials are alpha-tested and `noselfshadow`. The alpha test only trims edges, so characters are traced as opaque.

**Lights with no shadow map.** A light whose shadow casters are all in the ray-traced scene gets no shadow map at all: no space in the atlas and no depth pass. Its shadows come only from the rays (`r_rtShadowsSkipShadowMaps`, on by default). `rtStatus` prints how many lights in the last view were shadow mapped and how many were traced only. `r_rtShadowsListMapCasters 1` prints, once, the first caster that keeps each light in view in the shadow maps, and why.

**Soft shadow denoiser.** With a light size above 0 (`r_rtShadowsLightRadius`, 4 by default), each pixel traces one ray to a random point on a sphere round the light, which is noisy. Without Ray Reconstruction, a denoiser that runs on any GPU with ray queries cleans it up (`Passes/ShadowDenoisePass.cpp`, `builtin/rt/shadow_temporal` and `shadow_atrous`). Each light's visibility goes into a mask first. The mask is blended with its reprojected history, clamped to the new samples' spread so moving shadows don't trail, and filtered by a few à-trous passes. The interaction then reads the filtered mask. Under Ray Reconstruction it is off by default, because Ray Reconstruction denoises the whole image itself.

| Cvar or command | Default | Purpose |
|---|---|---|
| `r_rtShadows` | `0` | Turn ray-traced shadows on |
| `r_rtShadowsSkinned` | `1` | Also ray trace skinned characters; 0 leaves them in the shadow maps |
| `r_rtShadowsAlphaTested` | `1` | Also ray trace alpha-tested static surfaces (grates, fences), tested against their texture; 0 leaves them in the shadow maps |
| `r_rtShadowsNoSelfShadow` | `1` | Honour `noselfshadow`; 0 lets those surfaces shadow their own entity, as the shadow maps do |
| `r_rtShadowsSkipShadowMaps` | `1` | No shadow map for lights whose casters are all ray traced |
| `r_rtShadowsListMapCasters` | `0` | Debugging: print once why each light in view still needs a shadow map |
| `r_rtShadowsLightRadius` | `4` | Light size in game units. 0 gives hard shadows; larger values soften them with one noisy ray per pixel, which the denoiser or Ray Reconstruction smooths |
| `r_rtShadowsDenoise` | `1` | The soft shadow denoiser; `r_rtShadowsDenoiseWithRR` runs it under Ray Reconstruction too |
| `r_rtShadowsDenoiseHistory`, `r_rtShadowsDenoiseClamp`, `r_rtShadowsDenoisePasses`, `r_rtShadowsDenoiseSlots` | `0.1`, `1.5`, `3`, `12` | Weight of each new frame, history clamp in standard deviations, à-trous passes, and how many lights keep a history (the rest get the blur alone) |
| `r_rtShadowsSkipRays` | `0` | Debugging: keep the ray-traced casters out of the shadow maps but do not trace, to show what the rays contribute |
| `r_rtShadowsSkinnedCache` | `1` | Keep a skinned character's acceleration structure while its joints do not change (corpses at rest, idle characters) instead of skinning and refitting it every frame |
| `rtStatus` | | Prints availability and the size of the last view's scene, including how many skinned structures were kept, refitted or built and how many lights were shadow mapped |

How it works: each static model gets one bottom-level acceleration structure, built the first time a view needs it and kept until the level changes. Every view rebuilds the top-level structure from its shadow-casting entities, so movers follow their entity. The ray-traced shaders (`interactionRT.*.hlsl`, which include the normal shadow map shader) are compiled for shader model 6.5 by a separate `ShadersRT` target; every other shader stays at shader model 6.0.

Tested on the RTX 5090 on alphalabs1. With rays skipped, light leaks under wall panels, along the floor and onto the ceiling. With rays on, the image matches the shadow-mapped one closely (mean difference 0.8 on a 0-255 scale). Cost at 3840x2160, measured with `com_speeds`: TAA 2.09 ms with shadow maps, 2.13 ms with ray tracing; DLSS Quality 2.29 ms either way. The shadow map atlas no longer draws the static geometry, which offsets most of the ray cost.

With a zombie in view and game time frozen (4K, TAA, two runs of 230 frames each): shadow maps 2.01 ms, ray tracing without characters 2.09 ms, with characters 2.14 ms. A first version that built one acceleration structure per surface from scratch every frame cost 2.52 ms; one refitted structure per character removed nearly all of that.

Alpha-tested surfaces were tested on the catwalks of erebus5 with a light spawned above one. With rays skipped and the grates out of the shadow maps, the pool under the catwalk is lit through it; with rays on, the slats' shadows are back and match the shadow-mapped image. On alphalabs1 the images with and without them differ only in fine edge detail. Cost at 3840x2160 with DLSS Quality and Ray Reconstruction, soft shadows and fog: 4.46 ms either way (two runs of 230 frames each).

Lights without a shadow map were tested at three views of alphalabs1, with game time frozen and DLSS Quality, Ray Reconstruction, ray-traced reflections, ambient occlusion and GI, fog and contact shadows on. At first no light qualified. Grates marked `noshadows` and `noselfshadow` props were drawn into the shadow maps but left out of the rays, so every light still needed a map. With those traced, 11 of 16 lights in the first view, 4 of 14 in the second and 1 of 5 in the third need no shadow map. The rest are kept in by a desk model with no traced model and by blinking light decals. Images with and without the skip differ by 0.4 to 0.6 on a 0-255 scale, with no pixel over 24, which is run-to-run noise. At 3840x2160 with the same settings (two runs of 590 frames each), the first view's GPU time fell from 5.70 to 5.62 ms.

Not done yet: Vulkan.

This work also fixed an engine bug: the binding set cache compared each request with the descriptor NVRHI stored. NVRHI stores the unwrapped acceleration structure pointer, so a set holding one never matched, and a new descriptor set was created on every draw until D3D12 reported "Failed to grow a descriptor heap!". The cache now keeps the descriptor it was asked for.

## Ray-traced reflections

`r_rtReflections 1`, or "Ray Traced Reflections" in System Options (DX12, a GPU with DXR 1.1). Glossy surfaces reflect the level instead of a generic environment probe. Three compute passes run after the opaque scene is lit, before the fog and translucent surfaces (`neo/renderer/Passes/RTReflectionsPass.cpp`, `builtin/rt/reflections_*.cs.hlsl`):

1. **Trace.** Each pixel with a roughness below `r_rtReflectionsMaxRoughness` traces one ray into the ray-traced scene, from the normal, roughness and specular albedo the Ray Reconstruction guide pass writes. With Ray Reconstruction the ray samples the GGX lobe, a new sample each frame, and Ray Reconstruction averages them. Without it, rays take the mirror direction only, on surfaces up to `r_rtReflectionsMaxRoughnessNoRR` (0.3). Rays leave above the surface's real plane (from the depth buffer), as normal maps often send a mirror ray into the surface at grazing angles. Alpha-tested surfaces such as grates are tested against their texture, so rays pass through their holes.
2. **Shade.** A hit that the lit scene shows on screen takes its colour, which already has every Doom 3 lighting effect in it. Other hits are lit like the interaction passes light surfaces: one dispatch per light stage, with the light's projection and falloff textures, its colour and a shadow ray (diffuse only). The lights are the view's, plus the nearest lights that light nothing in view (a lamp behind the camera), up to `r_rtReflectionsExtraLights`, in areas connected to the view and within `r_rtReflectionsLightDistance` of it (`R_AddRTReflectionLights`). They also get what their material gives off (lamps, screens) and the irradiance probe's ambient light, as the lit scene gets it. Rays that leave the level take the radiance probe.
3. **Composite.** The reflected light times each pixel's specular albedo is added to the HDR scene. The ambient pass fades its probe specular out by the same weight, so the two do not add up. The composite also writes each ray's hit distance, which Ray Reconstruction gets with the unjittered view and projection matrices, so it can reproject reflections as the camera moves and judge how sharp they should be.

What the rays see:
- static models, movers, and skinned characters that cast shadows into the view's lights;
- every world area, also out of view, so reflections behind the camera are not empty;
- drawn surfaces that cast no ray-traced shadow (alpha-tested, `noshadows`) as well. They sit in a second acceleration structure per model that shadow rays skip, so the ray-traced shadows are unchanged. Tested: with nothing reflected, the image with reflections on is identical to the image with them off.

Hit shading needs the surface's texture coordinates and material at any hit, so the ray-traced scene now keeps one geometry per surface, with a geometry table, a material table (first diffuse stage, alpha test, first additive or unlit stage as emission) and a bindless descriptor table of the textures and buffers they use (`RayTracingScene`, `builtin/rt/rt_tables.inc.hlsl`).

**Glass.** Translucent surfaces (glass, glowing panels) are non-opaque geometry that reflection rays pass through. The trace folds the two nearest such layers over what lies behind them, as their filter, blend and additive stages would draw them. Glass with an environment stage also adds the radiance probe's sheen, weighted by its mask. Other rays (shadows, ambient occlusion, GI) ignore glass. `rtListTranslucent [count] [filter] [all]` lists the translucent surfaces near the view (`all` adds decals).

**Entities out of view.** Static entities in areas connected to the view, within `r_rtReflectionsEntityDistance`, go into the scene as reflection-only instances, so a reflection can show a prop behind the camera. Entities with a per-frame render callback (smoke trails, breakable glass) are left out, because the game thread rebuilds their models while the renderer reads them.

**The view weapon** keeps the probe's reflection. It is drawn with its depth compressed (a quarter of its window depth), so a position rebuilt from that depth lands just in front of the eye. Rays from there reflected the wrong part of the room, which can show as bright specks along the gun's edges.

Not reflected yet: particles and decals, and characters that cast no shadow into a view light. Vulkan is not supported.

| Cvar | Default | Purpose |
|------|---------|---------|
| `r_rtReflections` | `0` | Ray-traced reflections |
| `r_rtReflectionsMaxRoughness` | `0.5` | Rougher surfaces keep the probe reflections; the ray-traced ones fade out over the last fifth |
| `r_rtReflectionsMaxRoughnessNoRR` | `0.3` | The same without Ray Reconstruction, where rays only take the mirror direction |
| `r_rtReflectionsIntensity` | `1` | Scales the reflections |
| `r_rtReflectionsScreenReuse` | `1` | Hits the lit scene shows on screen take its colour |
| `r_rtReflectionsShadows` | `1` | Shadow rays from off-screen hits to the lights |
| `r_rtReflectionsAmbient` | `1` | Scales the probe ambient off-screen hits get; 1 = as the lit scene gets it |
| `r_rtReflectionsDistance` | `4096` | How far a ray looks, in game units |
| `r_rtReflectionsExtraLights` | `8` | How many lights that light nothing in view also light the reflection hits, nearest first; 0 = only the view's lights |
| `r_rtReflectionsLightDistance` | `1024` | How far from the view such lights may be, in game units |
| `r_rtReflectionsRRHitDistance` | `1` | Give Ray Reconstruction the rays' hit distance |
| `r_rtReflectionsGlass` | `1` | Rays pass through glass and glows, which tint and add to what they reflect |
| `r_rtReflectionsEntityDistance` | `1536` | How far from the view static entities out of view are still in the scene for reflections and ambient occlusion, in game units; 0 = only the view's entities |
| `r_rtReflectionsMaxExtraEntities` | `512` | The most entities out of view the scene takes, nearest first |
| `r_rtReflectionsDebug` | `0` | 1 what the rays hit, 2 the reflected light, 3 what is added, 4 hit distance and screen reuse, 5 normals facing the eye. Under Ray Reconstruction these views come out with the scene's own texture detail, because Ray Reconstruction rebuilds detail from its albedo guide; use them with DLSS off. |

Tested on alphalabs1 on the RTX 5090. Cost at 3840x2160 with DLSS Quality and Ray Reconstruction, ray-traced shadows and fog on: +0.45 ms (4.58 to 5.03 ms, two runs of 230 frames each). The corridor's metal walls are fairly rough, so there the reflections are soft and subtle. Smoother floors and panels elsewhere should show them more, but they have not been looked at yet.

Lights out of view and the hit distance for Ray Reconstruction were tested in the same corridor. With a light spawned behind the camera, `rtStatus` reports 7 lights out of view lighting reflection hits (8 at most); the reflected light (`r_rtReflectionsDebug 2`, TAA) changes where rays point back at them, here mostly along the near wall. With the hit distance, Ray Reconstruction's still image changes a little (crisper highlights on the wall panels); a sideways strafe looked clean with and without it, as the reflections in this rough corridor are faint. Cost at 3840x2160 (same settings, two runs each): 8 lights out of view +0.21 ms (4.98 to 5.20 ms), the hit distance +0.02 ms.

## Ray-traced ambient occlusion

`r_rtao 1`, or "Ray Traced Ambient Occlusion" in System Options (DX12, a GPU with DXR 1.1). It takes the place of SSAO. Like SSAO it darkens only the ambient light (the light grid and probes), never the direct light of Doom 3's lamps. Two compute passes run after the geometry buffer pass and before the ambient pass, and write the same ambient occlusion target SSAO writes, so the ambient shaders are unchanged (`neo/renderer/Passes/RTAOPass.cpp`, `builtin/rt/ao_*.cs.hlsl`):

1. **Trace.** Each pixel traces `r_rtaoSamples` short rays (2) into the ray-traced scene, spread over the hemisphere around the Ray Reconstruction guide normal (cosine weighted, a low-discrepancy pattern turned per pixel and per frame). A hit closer than `r_rtaoRadius` (48 units, about 1.2 m) occludes, and the closer the hit, the more: 1 - (distance / radius)². Rays leave from just above the surface's real plane taken from the depth buffer. Alpha-tested surfaces are tested against their texture, so grates occlude only where they are solid. The weapon is skipped, as its depth is compressed.
2. **Filter.** A depth- and normal-aware blur (`r_rtaoFilter`, 2 pixels) that does not mix surfaces across edges. `r_rtaoPower` is applied after it. TAA or Ray Reconstruction average what is left, since the pattern changes every frame.

Unlike SSAO, it sees what is off screen and behind other surfaces: the inside of floor grates, corners whose second wall is out of view, the floor under a character. The ray-traced scene is the one the shadows and reflections use, including the surfaces that cast no ray-traced shadow. To have it ready, the scene is now built before the ambient pass instead of after it. The player's own body is not in it (its shadow is suppressed in the player's view by default), so standing near something does not darken it.

Not seen by the rays: translucent surfaces. Entities that cast no shadow (spawned with `noshadows` or `noselfshadow`, or with their shadow suppressed for a light, such as a lamp model) are in the ray-traced scene for ambient occlusion and reflections only, in the part shadow rays skip; `rtStatus` counts them. Vulkan uses SSAO.

| Cvar | Default | Purpose |
|------|---------|---------|
| `r_rtao` | `0` | Ray-traced ambient occlusion in place of SSAO |
| `r_rtaoRadius` | `48` | How far a ray looks, in game units |
| `r_rtaoSamples` | `2` | Rays per pixel and frame |
| `r_rtaoPower` | `1` | Strength: the occlusion is raised to this power |
| `r_rtaoFilter` | `2` | Blur radius in pixels; 0 = none |
| `r_rtaoFilterDepth` | `0.05` | How different in depth a neighbour may be, as a fraction of the distance, and still be blurred with |

Tested on alphalabs1 on the RTX 5090. With interactions off (`r_skipInteractions 1`, ambient light only), dividing by the image without any ambient occlusion gives the occlusion alone: a scanline across the corridor floor reads 1.0 in the middle and 0.63 to 0.85 towards the walls, and the grates and the zombie's feet darken. SSAO darkens the normal-mapped bumps more and the corners less. In the lit scene the difference is subtle, because the ambient light is a small part of the corridor's light. Frame-to-frame change in a still view is the same as SSAO under Ray Reconstruction; under TAA a little speckle remains in dark areas. Cost at 3840x2160 with DLSS Quality and Ray Reconstruction, ray-traced shadows, reflections and fog on (two runs of 230 frames each): SSAO 0.14 ms, ray-traced ambient occlusion 0.26 ms with 1 ray, 0.36 ms with 2, 0.57 ms with 4. `rtStatus` reports whether it is in use.

## Ray-traced light grid (bounced light)

`r_rtgi 1`, or "Ray Traced GI" in System Options (DX12, a GPU with DXR 1.1). RBDOOM's ambient light comes from a light grid baked into each area: probes a grid step apart (`_rbdoom_global_illumination_data.pk4`), each holding the light it receives from every direction, baked from the level as the bake saw it. So the bounced light never changes: a lamp that goes out, a door that opens or the flashlight leaves the ambient light as it was. With `r_rtgi` the probes are traced again while you play (`neo/renderer/Passes/RTGIPass.cpp`, `builtin/rt/gi_*.cs.hlsl`), in the pattern of NVIDIA's DDGI on RBDOOM's own grid:

1. **Copy.** The first time an area is traced, its baked atlas is copied into a runtime atlas with the same layout, which the ambient pass then reads instead (`ambient_lightgrid_IBL` is unchanged). Probes not traced yet keep their baked light.
2. **Trace.** Each frame a budget of probes (`r_rtgiProbesPerFrame`, 256) from the areas the view's surfaces use, an equal share per area, nearest first and round robin within each, sends `r_rtgiRays` rays (64) over the whole sphere. The pattern is turned at random each frame. A hit keeps what its material gives off (screens, lit panels) plus the light the grid already lends it, so light keeps bouncing from update to update (`r_rtgiBounce`). A ray that hits the back of a surface means the probe sits in a wall: if a quarter of them do, the probe is stored black, which the ambient shader skips, as it skips the bake's probes in walls.
3. **Light.** The hits are lit by the same light stages as the reflection hits (the view's lights, then the nearest lights out of view), with Doom 3's light model and a shadow ray each.
4. **Integrate.** Each probe's rays become the irradiance of each texel of its octahedral tile and are blended with what was there (`r_rtgiHysteresis`, 0.85 kept per update).

| Cvar | Default | Purpose |
|------|---------|---------|
| `r_rtgi` | `0` | Trace the light grid at run time |
| `r_rtgiProbesPerFrame` | `256` | Probes traced each frame, shared over the areas in view |
| `r_rtgiRays` | `64` | Rays per probe update (up to 256) |
| `r_rtgiHysteresis` | `0.85` | How much of a probe's old light each update keeps; higher is steadier, slower to follow changes |
| `r_rtgiBounce` | `1` | How much of the grid's own light a hit passes on; 0 = one bounce only |
| `r_rtgiIntensity` | `1` | Scales the traced light |
| `r_rtgiDistance` | `2048` | How far a probe's rays look |
| `r_rtgiShadows` | `1` | Shadow rays from the hits to the lights |
| `r_rtgiDebug` | `0` | 1 = probes show what their rays found (red backs of surfaces, green hits, blue misses), 2 = new light only, not blended |

Tested on alphalabs1 on the RTX 5090, with interactions off (`r_skipInteractions 1`, ambient light only):

- **Unchanged level:** the traced grid comes out close to the bake. In engine screenshots its mean colour is 15.0 / 17.4 / 18.9 against 15.3 / 18.1 / 19.2, and it is slightly warmer where an orange alarm light bounces.
- **A red point light** spawned in the corridor (`testPointLight 400 _color "1 0.1 0.05"`): the ambient light turns red round it (mean red 25.7 against 16.2), and the baked grid, as expected, does not change.
- **Stability:** frame-to-frame change in a still view is the same as with the baked grid.
- **Cost:** 0.13 ms per frame for the default budget (it depends on the probe count, not the resolution).

Limits:
- Only areas that have a baked grid are traced; without the bake there is nothing to copy the layout from.
- Hits are lit by the view's lights and the nearest few out of view (`r_rtReflectionsExtraLights`), so light from far lamps reaches them only through the grid's earlier bounces.
- The grid is about a metre per probe, so the bounced light is soft; it does not replace the direct light or the ambient occlusion.
- Vulkan keeps the baked grid.

## HDR output

`r_hdrOutput 1`, or "HDR Output" in System Options (DX12). It takes effect at the next start, and only when Windows has the display the game window is on in HDR mode. The swap chain is then scRGB (linear FP16, BT.709 primaries), so highlights such as lamps, fires, muzzle flashes and screens are shown above SDR white, up to the display's peak, instead of being clipped at it. With the display in SDR mode, or on Vulkan, the game stays SDR, and the menu row says why.

How it works:
- **Tone mapping.** The SDR curve (exposure, then ACES) is kept exactly up to a knee, `r_hdrKnee` (half of SDR white). Above it, each pixel is scaled by how much brighter an HDR curve is than the SDR one at its luminance. The HDR curve continues from the knee with the same slope and levels off at the peak brightness. So darks and midtones look as in SDR, and only highlights change.
- **Everything after the tone mapper stays as it is.** The tone mapped image, the filmic post processing, SMAA and the GUI keep working in gamma 2.2 values, where 1.0 is the GUI's paper white. Their images are FP16, so values above 1.0 survive. The final copy to the swap chain turns those values into scRGB (`builtin/hdr_output.ps.hlsl`).
- **Paper white.** The HUD, menus and PDA are shown at `r_hdrUIPaperWhite` nits. The scene's SDR white is shown at `r_hdrPaperWhite` nits.

| Cvar | Default | Purpose |
|------|---------|---------|
| `r_hdrOutput` | `0` | HDR output; takes effect at the next start |
| `r_hdrPeakNits` | `0` | The brightest highlights, in nits; 0 = what the display reports (1000 if it reports nothing) |
| `r_hdrPaperWhite` | `203` | Nits of the scene's SDR white: the overall brightness |
| `r_hdrUIPaperWhite` | `203` | Nits of white in the HUD, menus and other GUIs |
| `r_hdrKnee` | `0.5` | Up to this fraction of SDR white the image is tone mapped as in SDR |

The startup log prints a line such as "HDR output : on, scRGB (display in HDR mode, reports 1499 nits peak)".

With Frame Generation loaded (below), the swap chain is HDR10 instead (PQ, BT.2020), because DLSS Frame Generation does not take scRGB; the log line then says "HDR10". The final copy encodes PQ, and nothing else changes.

The display the window is on is looked up before the swap chain exists, so an HDR swap chain is created FP16 from the start. A swap chain created 8-bit and switched to FP16 afterwards makes Windows treat the game as SDR and offer Auto HDR. If the lookup fails, the game falls back to switching, and the log line then ends "(switched after creation)".

Tested on alphalabs1 on the RTX 5090 with a 1499-nit display:
- **HDR off.** The image is unchanged from the previous build (only frozen sparks differ between runs).
- **HDR on.** The game's own screenshot (the FP16 image clipped to 8 bits) matches SDR in the darks and midtones and is brighter only in the bright areas: lamps, the lit floor and the cyan grate light.
- **Not checked.** Window captures cannot show HDR, so how it looks on the display has not been judged here. Screenshots taken with HDR output on are SDR, with highlights clipped.
- **Overlays.** ReShade add-ons that turn the SDR output into HDR (such as RenoDX's upgrade add-on) should be turned off while it is on, and so should Windows Auto HDR.

## Volumetric lighting and fog

`r_volumetricFog 1` fills the air with a thin haze that every light lights, so lamps glow, light falls in shafts and the flashlight shows its cone. Walls, props and characters shadow the haze through the shadow map atlas, and also through shadow rays when `r_rtShadows 1` is on, because ray tracing leaves its casters out of the atlas. It works without DLSS and ray tracing.

How it works: a froxel volume covers the view, with one column per 16x16 pixel tile and 64 depth slices spaced exponentially out to 4096 units. Each light adds its scattered light to the froxels inside its volume, using the same projection texture, falloff texture and shadow map as the interaction shaders. The volume is blended with last frame's reprojected volume to hide the per-frame sample jitter, integrated front to back, and applied to the HDR image at each pixel's depth before TAA or DLSS (`VolumetricFogPass`, `builtin/fog/volumetric_*.cs.hlsl`).

| Cvar | Default | Purpose |
|---|---|---|
| `r_volumetricFog` | `0` | Turn the fog on. The System Options menu sets it with the density: Light 0.03, Medium 0.05, Heavy 0.1 |
| `r_volumetricFogDensity` | `0.05` | Extinction per 1000 game units. Doom 3's lights keep their brightness across their whole volume and overlap a lot, so small values are enough; 0.3 turns the screen white |
| `r_volumetricFogIntensity` | `1` | Scales the scattered light |
| `r_volumetricFogAnisotropy` | `0.3` | Henyey-Greenstein g: 0 scatters evenly, nearer 1 brightens the fog when looking into a light |
| `r_volumetricFogShadows` | `1` | Shadow the fog |
| `r_volumetricFogTileSize`, `r_volumetricFogSlices`, `r_volumetricFogFar` | `16`, `64`, `4096` | Volume resolution and reach |
| `r_volumetricFogTemporal` | `0.9` | Weight of last frame's volume |
| `r_volumetricFogDebug` | `0` | 1 shows only the fog's light, 2 only its transmittance |

Tested on alphalabs1 on the RTX 5090. With fog shadows off, the cyan light under the floor grates leaks up into the corridor air; with shadow maps or ray tracing it stays below and around the grates. A camera turn shows no smearing from the temporal blend. Cost at 3840x2160 with `com_speeds`: +0.16 ms with shadow maps (2.02 to 2.18 ms), +0.18 ms with ray-traced shadows, +0.11 ms at DLSS Quality, +0.25 ms with 8 pixel tiles.

Translucent surfaces are fogged at their own depth (next section). Not done yet: post-process surfaces (glass distortion, heat haze) are not fogged.

**Fog volumes.** Doom 3 fogs rooms with fog lights: boxes whose own pass darkens what is inside them, but which nothing lights. With `r_volumetricFogVolumes` above 0, up to 8 fog lights in view also add density to the volumetric fog inside their boxes, in the fog's colour, scaled from its fog distance, so the lamps in a fogged room light its fog. Maps with fog lights include recycling2, enpro, caverns1, hell1, site3, delta1 and hellhole. The added fog only scatters light: the fog light's own pass still dims the scene, unless `r_volumetricFogVolumesDim` moves part of that into the volume. `listRenderLightDefs fog` lists the fog lights with their positions. Without fog lights the fog is computed exactly as before.

| Cvar | Default | Purpose |
|---|---|---|
| `r_volumetricFogVolumes` | `0.15` | Scales the density fog lights add (System Options: Off, Light 0.15, Medium 0.3, Heavy 0.6); needs `r_volumetricFog 1` |
| `r_volumetricFogVolumesDim` | `0` | Share of that density that also dims the scene behind it |

Tested at recycling2's player start, by mean image brightness: 25.8 with no volumetric fog, 57.0 with it, 66.6 with fog volumes at 0.15 (84 at 0.5; 2 turns the screen white). On delta1, whose fog layers are small, under 0.5% of pixels change. Light shafts through the slats of a lit grate were not visible on erebus5. The fog's cells (about 6 units across at mid distance, blended over frames) are too coarse to hold them.

## Soft particles, translucent fog, particle lighting and ambient dust

**Soft particles** (`r_softParticles 1`, on by default): smoke, steam and other particle sprites fade out over the last 12 units in front of the wall or floor behind them, instead of cutting a hard line where their quads meet geometry. It applies to `.prt` particle systems and `deform particle` surfaces, works with or without the fog, and other translucent surfaces (decals, glass) are left alone.

**Translucent surfaces fogged at their own depth** (`r_volumetricFogTranslucents 1`): with the volumetric fog on, the opaque scene is fogged first, then translucent surfaces draw on top and each one looks the fog up at its own depth. Smoke in a hazy corridor now hides some of the haze behind it, where before the far wall's haze was laid over the smoke as well. Alpha-blended, premultiplied and additive stages are exact; modulating stages fade towards no effect with distance. Custom-program stages (`program` / `vertexProgram`), screen texgen, cinematic and GUI stages are not fogged.

**Particle lighting** (`r_particleEnvTint 0.3`, needs `r_volumetricFog 1`): Doom 3 particles are unlit, so smoke kept its authored grey under a red alarm light. Now alpha-blended and premultiplied particles (smoke, steam, dust clouds) take on part of the colour of the light at their own position, and a little of its brightness. The light comes from the fog's per-froxel light, the same light the ambient dust uses, so it includes dynamic and flickering lights and their shadows. Additive particles (fire, sparks, muzzle flashes) give off light and are left as they are. A strongly coloured light is moved towards white before it is used, the colour fades out in near darkness where it is mostly noise, and the brightness change stays within 0.25 to 2 times the authored brightness. It is in System Options as "Particle Lighting": Off, Subtle (0.3), Medium (0.6) or Strong (1.0).

Without the volumetric fog there is no light volume, and particles stay as authored. Baked light grids could serve then, but the stock maps ship without them.

All three use `builtin/texture_color_fog`, which replaces `builtin/texture_color` for the affected stages, and a linear depth copy of the opaque scene made before the translucent surfaces draw (`builtin/fog/linear_depth.cs.hlsl`).

**Ambient dust** (`r_ambientDust 1`, needs `r_volumetricFog 1`): a few thousand motes float in a box that travels with the camera. Each mote is lit only by the light the fog gathered at its position, so the air looks empty in the dark and motes glint in light shafts and lamp glow. Everything comes from a hash of the instance id in the vertex shader, so there is no vertex data or CPU work. With TAA or DLSS the motes are drawn after the temporal resolve, at output resolution, because motes a pixel or two wide have no motion vectors of their own and the resolve averaged them away in a camera turn (`builtin/fog/ambient_dust.*.hlsl`).

| Cvar | Default | Purpose |
|---|---|---|
| `r_softParticles` | `1` | Fade particles into geometry |
| `r_softParticleDistance` | `12` | Fade distance in game units |
| `r_softParticleDebug` | `0` | 1 fade, 2 scene depth, 3 stage colour, 4 fog transmittance, 5 fog light, 6 the light at the particle, 7 the particle lighting tint (halved), drawn opaque on the affected stages |
| `r_particleEnvTint` | `0.3` | How far blended particles take on the colour and level of the light round them; 0 = as authored |
| `r_particleEnvTintLevel` | `1` | The light level at which a particle's brightness is left as authored |
| `r_volumetricFogTranslucents` | `1` | Draw translucent surfaces after the fog and fog each at its own depth |
| `r_ambientDust` | `0` | Turn the motes on |
| `r_ambientDustDensity` | `40` | Motes per 100x100x100 units |
| `r_ambientDustBrightness` | `2` | Scales the light the motes reflect |
| `r_ambientDustSize`, `r_ambientDustSpeed`, `r_ambientDustRange` | `0.2`, `1.5`, `384` | Mote radius, drift speed and the edge of the box round the camera, in game units |

Tested on alphalabs1 with a spawned `alphalabs1_hall_smoke` emitter on the RTX 5090, on DX12 and Vulkan. Without particles in view the old and new fog orders give the same image. Cost at 3840x2160 with `com_speeds`: soft particles +0.04 ms, which includes the linear depth pass; translucents fogged at their own depth +0.02 ms; ambient dust +0.006 ms.

Particle lighting, tested the same way with a red light spawned next to the smoke. At 0.3 the smoke turns slightly pink under the red light and slightly cooler in the white corridor, and at 1.0 clearly red. In the white corridor the smoke is about 4% darker at 0.3. Cost at 3840x2160 with the camera inside the smoke: +0.06 ms (3.00 to 3.06 ms, two runs of 230 frames each). On Vulkan the smoke turns red the same way.

## Persistent corpses

In the original game, a killed demon falls as a ragdoll, then burns away and is removed about 2 to 5 seconds later. Zombies already stay. `g_corpses N` keeps the last N demon bodies instead. When a new body would go over the cap, the oldest one burns away as before. It is also in Game Options as "Corpses (SP)": Burn Away, Keep 8, 16, 32 or 64.

| Cvar | Default | Purpose |
|------|---------|---------|
| `g_corpses` | `0` | 0 burns bodies away as in the original game; N keeps the last N |

How it works: a monster's script enters `monster_base::state_Dead` to burn and remove the body. The game holds a dead monster just before that state and keeps it in an oldest-first list (`idAI::HoldScriptState`, `idGameLocal::UpdateCorpses`). When the cap is exceeded, or lowered, the oldest bodies are let go into the stock `state_Dead`, so they burn away exactly as before. A body out of the player's sight is removed at once.

Left to the stock script:
- monsters with their own `state_Dead`, such as bosses and the RoE bruiser, whose chest screen switches off on death;
- archvile minions that can be resurrected;
- soul-harvest bodies;
- the lost soul, which has no ragdoll.

Because this is done in the engine, it works with any mod's scripts, and needs no script or savegame format changes. A held body is marked in its spawn args, which savegames already store.

Bodies at rest cost almost nothing with ray-traced shadows. Each skinned entity now has its own acceleration structure, kept as it is while the entity's joints are unchanged (the frontend hashes them each frame), and rebuilt in full once after it settles so the structure stays tight. Tested on alphalabs1 with 16 dead imps and two other characters, game time frozen, at 3840x2160 with TAA and ray-traced shadows (two runs of 230 frames each): 2.872 ms with the cache, 2.918 ms when every skinned mesh is skinned and refitted each frame. Images with and without the cache differ no more than two captures of the same frame do.

Tested: 6 imps killed with `g_corpses 4` leave 4 bodies, and the 2 oldest burn away. Setting `g_corpses 0` then burns the rest. With `g_corpses 0` the stock burn-away is unchanged.

Testing note: game-logic tests in the capture harness need `+set com_smp 0`. With the game on its own thread, prints from game code do not reach the console log, and in the unfocused test window monster scripts did not advance.

## Crouch options

Two rows in Settings > Controls:
- **Toggle Crouch** (`in_toggleCrouch`, an existing engine cvar with no menu row until now): pressing crouch once crouches, pressing it again stands. It applies to the keyboard and the gamepad.
- **Gamepad B Button Crouch** (`in_joyBCrouch`, new): the B button (Circle on PlayStation pads) crouches too. Right-stick click still does.

| Cvar | Default | Purpose |
|------|---------|---------|
| `in_toggleCrouch` | `0` | crouch is a toggle instead of held |
| `in_joyBCrouch` | `0` | gamepad B crouches while it has no binding of its own |

B has no in-game binding in the stock controller layouts, and `joy_360_0.cfg` clears it (`bind "JOY2" ""`) each time a layout loads, for example when lefty flip changes. So B-button crouch is not written as a bind: the input code treats an unbound B as crouch while the option is on. If you bind B to something yourself, your binding wins. B stays "back" in the menus.

Tested: both rows toggle and are saved to the config. With Toggle Crouch on, one tap of C on alphalabs1 crouched the player, who stayed down until the next tap. B-button crouch has not been tried with a real controller yet.

## Parallax occlusion mapping

`r_parallaxOcclusion 1` gives surfaces depth: each pixel marches a ray into the material's height map and shifts its normal, specular and base colour lookups to where the ray hits, so panels, rings and recesses shift against each other as the view moves. Every light pass of a surface and the ambient/IBL pass march the same ray, so Doom 3's additive lighting stays aligned. It is pure shader work and needs no NVIDIA SDK.

Where the height map comes from:

- A `parallaxmap <image> [depth]` line in the material, if there is one.
- Otherwise world materials (`textures/...`) derive one from their own normal map on the GPU (`ParallaxHeightPass`). Doom 3 keeps most of its relief only in normal maps baked from high-polygon models, so this is what makes walls and floors work. The slopes are integrated into heights by relaxing a Poisson equation from a coarse grid up to the full size, and the result keeps its real depth range, so a shallow texture stays shallow. Heights are derived the first time a material is drawn, a few per frame, and dropped when the level changes. Doom 3's normal maps were baked panel by panel, so their slopes don't add up across a tiled texture, and the integrated heights carry broad bowls and ramps under the real relief. Parallax mapping turns those into displacement that grows across the surface, which bent straight floor seams. The solver's coarse grid level holds that broad shape, so it is subtracted at the end (`r_parallaxDeriveHighPass`).
- Otherwise models use the source image of the `heightmap()` call in their bump map, when that file exists. Character and model textures are UV atlases, whose seams would tear derived heights.

Decals and other blended surfaces are left flat so they do not slide over the surface under them.

| Cvar or command | Default | Purpose |
|---|---|---|
| `r_parallaxOcclusion` | `0` | Turn parallax occlusion mapping on |
| `r_parallaxDerivedScale` | `0.5` | Depth of derived height maps, relative to the relief the normal map implies. 1 warps floor strips at grazing angles |
| `r_parallaxDepth` | `0.03` | Depth of `heightmap()` and `parallaxmap` height maps, in texture repeats |
| `r_parallaxSteps`, `r_parallaxMinSteps` | `32`, `8` | Ray steps at grazing angles and head on |
| `r_parallaxDerivePerFrame` | `4` | Height maps derived per frame (about 0.9 ms each) |
| `r_parallaxDeriveSize`, `r_parallaxDeriveIterations` | `512`, `48` | Derived height map size and solver iterations per grid level |
| `r_parallaxDeriveHighPass` | `2` | Keeps only derived relief finer than this many halvings of the height map (2 = a quarter of its size); 0 keeps the broad bulges that bend seams |
| `r_parallaxDebug` | `0` | Show height maps instead of lit surfaces (shadow-mapped lights only) |
| `parallaxStatus [filter]` | | Lists the loaded materials with height maps, and how many have been derived |

Tested on alphalabs1 with the HD texture mod on the RTX 5090: 297 world materials derive height maps. The sign of the normal maps' y slope was checked by measuring the curl of the slope field, which is lower with the sign the engine decodes on all 12 maps tested. Cost at 3840x2160: corridor 2.41 to 2.90 ms per frame, close-up 2.15 to 2.38 ms.

Limits: a normal map cannot record a sudden step in height, so a feature lying across another (a bar over pipes) inherits its curves and looks wavy at grazing angles. There is no depth write or self-shadowing, so shadows, SSAO and ray tracing still see the flat surface.

## Detail normals

Up close, even the HD textures run out of resolution and surfaces go smooth. Detail normals blend a fine tiling grain onto a material's bump-mapped normal in every lighting pass (the light interactions, the ambient/IBL pass and the Ray Reconstruction guide buffer), so metal stays pitted or brushed when you walk up to it. The grain texture is generated by the engine (`_detailNormal`: wrapping value noise), so there is no extra art to ship.

A material opts in with one line:

```
textures/base_wall/example
{
	detailNormal pitted 0.5 8		// type, strength, repeats per bump map repeat (default 8)
	bumpmap		textures/base_wall/example_local
	...
}
```

Types: `pitted` (isotropic, for cast or worn metal, paint, concrete), `brushedU` and `brushedV` (fine streaks along the texture's u or v axis, for polished trims). The grain fades out where its texels shrink below a pixel, so it adds no shimmer at a distance, and where one texel spreads over many pixels right up against a wall.

| Cvar | Default | Purpose |
|---|---|---|
| `r_detailNormal` | `1` | Scales the grain of materials with a `detailNormal` line; 0 turns it off |
| `r_detailNormalUntagged` | `0` | Pitted grain on world materials (`textures/...`) without a `detailNormal` line |
| `r_detailNormalScale` | `8` | Repeats of that untagged grain per bump map repeat |

Stock and HD mod materials have no `detailNormal` lines, so nothing changes until a material file adds them (for example in a personal mod folder over the HD mod).

Tagging every material by hand doesn't scale (the single-player and multiplayer maps use about 1,900 world materials). A personal content folder can tag them by machine instead. In testing, a nearest-neighbour classifier on image statistics of each material's diffuse and specular maps, trained on the hand-tagged alphalabs1 set below, sorted the HD mod's materials into the same categories. Its leave-one-out accuracy was about 65 to 68%: most mistakes are between bare metal, paint and worn paint, so uncertain materials get a strength blended by the vote. Name rules skip lights, screens, signs, glass, gore and liquids. That tagged 979 materials across all maps. Like the HD mod itself, such files stay out of this repository.

Tested on alphalabs1 with the HD texture mod and 231 world materials tagged by category (bare metal pitted 0.5, polished trims brushed 0.4, grates 0.4, painted panels 0.25, worn paint 0.35, concrete 0.6, hoses and cables 0.2): GPU time in a close-up 1.860 to 1.916 ms at 2304x1536 on the RTX 5090, and no added shimmer in a slow camera turn without anti-aliasing (score 2.424 to 2.427).

## Specular anti-aliasing

A pixel on a finely bumped, shiny surface (grating, panel seams, metal trim) covers many slightly different surface angles. With a sharp highlight, the one angle the pixel samples catches the light in one frame and misses it in the next, so the highlight sparkles and crawls as the view moves. DLSS and TAA can't fully settle it because the flicker is in the shading itself.

`r_specularAA` (on by default, and "Specular Anti-Aliasing" in System Options: Disabled, Normal, Strong) follows Tokuyoshi and Kaplanyan, "Stable Geometric Specular Antialiasing with Projected-Space NDF Filtering" (2021). It measures, with screen-space derivatives, how far the half vector moves relative to the bump-mapped normal across the pixel, and adds that spread to the GGX lobe's width. So the pixel shows the highlight's average instead of a random sample of it. The light interactions use the half vector against the shading normal, which counts both the normal map's detail and the surface's own curvature. The image-based ambient light, which has no single half vector, uses the spread of the world-space normal. The ray-traced reflection fade keeps the material's own roughness, so the reflections and the probe still hand over where they did. It needs no texture changes. Upstream had a disabled stub of the same filter in `interactionSM.ps.hlsl`, which assigned alpha squared to the perceptual roughness. It is replaced.

| Cvar | Default | Purpose |
|---|---|---|
| `r_specularAA` | `1` | Strength: scales the measured spread. `0` is off, `2` is the menu's Strong |
| `r_specularAAMax` | `0.18` | The most it may add to GGX alpha squared, so grazing angles don't turn a surface fully rough |

Tested on alphalabs1 with the HD texture mod, 1600x900, by turning the camera in 12 steps of about a quarter pixel and scoring the frame-to-frame second difference of each pixel. Smooth motion scores near zero; a highlight flicking on and off scores high (`scripts\shimmer.ps1`).

| Scene, no anti-aliasing | Off | Normal | Strong |
|---|---|---|---|
| Floor grating | 1.55 | 1.26 (-19%) | 1.23 (-21%) |
| Studded wall | 1.90 | 1.80 (-5%) | 1.82 (-4%) |
| Corridor floor plates | 0.56 | 0.53 (-6%) | 0.53 (-6%) |
| Whole frame, three views | 0.97 to 1.09 | -4% to -13% | -4% to -15% |

With TAA the gain is 8 to 14%; with DLSS and Ray Reconstruction it is 3 to 5%, because they already average most of the flicker. The rest of the shimmer is geometry edges and diffuse bump detail, which this doesn't touch. The brightest highlights lose about 1 to 3% of their peak. There is no measurable cost at 3840x2160, with or without DLSS. With it off, the image matches the build before it.

## BC7 texture compression

`image_useBC7 1` (the default) compresses diffuse maps and other colour textures (decals, particles, glow layers) as BC7 instead of DXT5, with Intel's ISPC encoder, which the tree already builds for BC6H. BC7 takes the same memory as DXT5. Diffuse maps are stored as plain RGB rather than the YCoCg layout DXT5 uses; the draw tells the lighting shaders which layout a diffuse map has (the sign of `rpSpecularAA.y`), and the ray tracing tables read it from the image. Normal maps and specular maps keep their formats.

Only images with a source file (`.tga`, `.png`, `.jpg`, for example the HD texture mod's) are rebuilt as BC7. The game's own pre-compressed images in its `.resources` files have no source, so they are used as they are. Images made in code stay DXT5.

| Cvar | Default | Purpose |
|---|---|---|
| `image_useBC7` | `1` | BC7 for colour textures with a source file. Changing it rebuilds the generated `.bimage` cache as images load |
| `image_highQualityCompression` | `0` | Also picks ISPC's slower "basic" BC7 profile instead of "veryfast" |

Measured on 16 of the HD mod's diffuse maps against their sources (RMS error, 8-bit levels): DXT5 YCoCg 1.68, BC7 in the YCoCg layout 1.50, BC7 as plain RGB 1.13 (veryfast) or 1.09 (basic). The first load of a level after the switch rebuilds its textures (alphalabs1 with the HD mod: 695 images, a 67 s load instead of 40 s), once. In game the images match DXT5 except for compression differences, on DX12 and Vulkan, with and without Ray Reconstruction.

## Tone curves and bloom

"Tone Mapping" and "Bloom" in System Options.

- **`r_tonemap`**: `0` is the default curve (Reinhard on luminance, then ACES). `1` is AgX (Troy Sobotka's display transform, in Benjamin Wrensch's polynomial fit): softer contrast, and bright colours run to white instead of clipping to saturated hues. `2` is Khronos PBR Neutral: nearly linear up to about 0.76, then a soft shoulder that keeps hues. AgX and Neutral are scaled so a mid grey (0.18) comes out where the default curve puts it, so switching changes contrast and colour, not overall brightness. They also work with HDR output: the HDR shoulder is built on the chosen curve.
- **`r_bloom`**: blends a blurred copy of the scene in before tone mapping, so bright lights glow. The blur is a pyramid: 13-tap downsamples to `r_bloomLevels` (6) levels below half resolution, the first with a Karis average against single-pixel fireflies, then tent-filtered upsamples added back up (Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare", 2014). The menu's Subtle, Medium and Strong are 0.02, 0.04 and 0.08. It is off by default: Doom 3's glows are drawn by its materials.

| Cvar | Default | Purpose |
|---|---|---|
| `r_tonemap` | `0` | Tone curve: 0 default, 1 AgX, 2 PBR Neutral |
| `r_bloom` | `0` | Bloom strength, 0 = off |
| `r_bloomLevels` | `6` | Pyramid levels below half resolution (more = wider glow) |

Cost at 3840x2160 with DLSS Quality, Ray Reconstruction, ray-traced shadows and reflections and fog: bloom 0.09 ms, AgX and Neutral not measurable. With both off, the image matches the build before them.

## Wetness and clear coat

"Wetness" and "Clear Coat" in System Options. Both are off by default and are pure shader work, applied the same way in the light interactions, the ambient/IBL pass and the Ray Reconstruction guides (`builtin/lighting/wetness.inc.hlsl`).

- **`r_wetness`** (Dry, Damp, Wet, Soaked = 0, 0.35, 0.7, 1): porous surfaces darken, everything gets glossier and a thin water film adds a sharp highlight. Surfaces facing up (floors) get the most. `r_wetnessPuddles` covers part of the floors with standing water in a pattern `r_wetnessPuddleSize` units across.
- **`r_clearCoat`** (0 or 1): a clear lacquer coat, a second sharp highlight on glossy non-metal surfaces.

| Cvar | Default | Purpose |
|---|---|---|
| `r_wetness` | `0` | How wet surfaces look; 0 = dry |
| `r_wetnessPuddles` | `0.5` | How much of the floors standing water covers while `r_wetness` is on |
| `r_wetnessPuddleSize` | `96` | Size of the puddle pattern in game units |
| `r_clearCoat` | `0` | Clear coat strength |

Checked with screenshots on alphalabs1 on DX12, with and without ray-traced shadows. Cost not measured.

## Contact shadows

"Contact Shadows" in System Options (Off, Short, Medium, Long = `r_contactShadows` 0, 4, 8, 16). Shadow maps are biased away from their casters, and shadow rays start a game unit above the surface, so small things (cables, debris, feet, the gap under a prop) can float with no shadow under them. For every shadowing light, each pixel takes a few steps towards the light through the depth buffer. A step that lands behind a surface no thicker than `r_contactShadowsThickness` puts the pixel in shadow. It works with shadow maps and ray-traced shadows alike. The view weapon is skipped, because its depth is compressed.

| Cvar | Default | Purpose |
|---|---|---|
| `r_contactShadows` | `0` | How far the march looks, in game units; 0 = off |
| `r_contactShadowsThickness` | `6` | How thick the depth buffer's surfaces are taken to be, in game units |
| `r_contactShadowsSteps` | `12` | Steps of the march |

Checked with screenshots on alphalabs1 on DX12, with shadow maps and with ray-traced shadows. Because it reads the depth buffer, it only sees casters that are on screen.

## Sphere area lights

"Light Size" in System Options (Point, or Match Shadows). Doom 3's lights are points, so on a glossy surface a lamp shows as a pinpoint highlight however big the fixture is. With `r_areaLightRadius` the specular highlight comes from a sphere of that radius instead, using the representative-point method (the point on the sphere nearest the reflection ray). Highlights then spread to the size of the light, as the soft shadows do. Diffuse light is unchanged.

| Cvar | Default | Purpose |
|---|---|---|
| `r_areaLightRadius` | `-1` | Sphere radius in game units; -1 = the soft shadow radius (`r_rtShadowsLightRadius`), 0 = point lights |

Checked with screenshots on alphalabs1 on DX12.

## Rough glass refraction

"Glass Refraction" in System Options, on by default. Glass materials (the `glass` surface type, drawn blended, with plain stages) now refract. When the first such glass surface is drawn, the scene behind it is copied into a mipmapped image. The glass then draws that copy again, shifted by its normal map and blurred by its roughness. Grime in the glass's mask texture makes it rougher. Glass that had a heat haze stage distorting the screen gets this instead. Glass with any other custom program, or screen-mapped stages, is left as it was.

| Cvar | Default | Purpose |
|---|---|---|
| `r_glassRefraction` | `1` | Rough refraction for glass |
| `r_glassRoughness` | `0.02` | Roughness of clean glass |
| `r_glassGrimeRoughness` | `0.12` | Roughness the grime in the mask adds |
| `r_glassThickness` | `0.6` | How far glass shifts what lies behind it |

Checked with screenshots on DX12. Cost not measured.

## Decal surface detail

"Decal Detail" in System Options, on by default. Blood, scorch and impact decals are flat colour in Doom 3, so a pool of blood is as rough as the floor under it. Now decals that only blend colour (no lighting stages of their own) are drawn first into a screen-space buffer, right after the depth pass, as a height gradient and a roughness offset. The light interactions, the ambient/IBL pass and the Ray Reconstruction guides fold that into the surface's normal and roughness. Blood is raised and glossy, and scorch marks and impacts are sunk.

| Cvar | Default | Purpose |
|---|---|---|
| `r_decalDetail` | `1` | Decals add relief and wetness |
| `r_decalDetailHeight` | `1.0` | Depth of the relief in game units (blood is raised half as much) |
| `r_decalDetailBloodRoughness` | `-0.45` | Roughness change under blood (negative = glossier) |
| `r_decalDetailDebug` | `0` | Print once which decal stages the buffer draws |

Tested on alphalabs1 on blood streaks on a door frame: the difference follows the streaks as raised, glossy relief, also with ray-traced reflections and ambient occlusion. In views without such decals, the image differs from the build before it by at most 1 on a 0-255 scale. Not covered: decals on characters, and bullet holes that already have bump stages.

## NVIDIA Reflex and DLSS Frame Generation

"NVIDIA Reflex" and "Frame Generation" in System Options. DX12 only, in builds made with your own Streamline SDK:

	> cmake -G "Visual Studio 17 2022" -A x64 -DFFMPEG=ON -DBINKDEC=OFF -DUSE_STREAMLINE=ON -DSTREAMLINE_SDK_PATH=C:/path/to/streamline/sdk ../neo

Download the SDK from [github.com/NVIDIA-RTX/Streamline/releases](https://github.com/NVIDIA-RTX/Streamline/releases) and unpack it outside this repository. Only `sys/win32/win_streamline.cpp` and `win_streamline_security.cpp` read its headers, and nothing links against it. The build copies Streamline's DLLs (`sl.interposer`, `sl.common`, `sl.reflex`, `sl.pcl`, `sl.dlss_g`, `nvngx_dlssg`) next to the exe. Copy them with it. Tested with Streamline 2.14.16.

Streamline is loaded at startup only when `r_reflex` or `r_frameGen` asks for it. It is loaded from the exe's folder after its NVIDIA signature has been checked. With both off, the build runs exactly as one without Streamline.

- **Reflex** (`r_reflex 1`, or `2` for on + boost): at the start of each game frame, Reflex holds the game back until the GPU is nearly ready for it. Input is then sampled later, and fewer frames wait in the queue. PC latency markers go round the simulation, render and present.
- **Frame Generation** (`r_frameGen` 2 to 6 frames shown per rendered frame, up to what the GPU supports: RTX 40 series for 2x, RTX 50 for more). It needs TAA or DLSS, and turns Reflex on. It gets the render-size depth and motion vectors, the unjittered camera, and a copy of the frame before the HUD is drawn, so the HUD isn't smeared. It switches off on frames with no game view (menus, loading). With it loaded, HDR output uses HDR10 (see [HDR output](#hdr-output)).

Switching either from off to on takes effect at the next start; the menu offers it.

| Cvar or command | Default | Purpose |
|---|---|---|
| `r_reflex` | `0` | 0 = off, 1 = on, 2 = on + boost |
| `r_reflexFrameLimit` | `0` | Frame rate cap in rendered frames per second, paced by the driver; 0 = none |
| `r_frameGen` | `0` | 0 = off, 2 to 6 = frames shown per rendered frame |
| `r_slLog` | `0` | Streamline's messages in the console: 0 warnings and errors, 1 info, 2 verbose, 3 verbose plus Streamline's own console window |
| `slStatus` | | Prints whether Streamline, Reflex and Frame Generation are loaded and in use, and why not |

Tested on the RTX 5090 at 1600x900 windowed with DLSS Quality. 2x, 3x, 4x and 6x showed 2.00, 3.00, 4.00 and 6.00 frames per rendered frame, with no errors. A steady camera pan looked clean and the HUD stayed intact. HDR10 with Frame Generation and `vid_restart` worked. Reflex alone loads without the Frame Generation plugin. With both off, the image matches the build before them, apart from animated lights and screens. Not checked: Reflex's latency numbers (which need NVIDIA's measuring tools), and HDR10 brightness by eye. The screenshot command pauses Frame Generation for a few frames, as it re-renders the view. At exit, Streamline logs "NGX release feature failed", which is harmless: the DLSS pass has already shut NGX down.

## Spot reports

Press Backspace in game (`com_spotReportKey`; empty for none) and the game writes two files to `base\screenshots` in the game folder (the mod's folder when `fs_game` is set): `spot-<map>-<date>-<time>.png`, a screenshot, and a `.txt` beside it holding:

- the map;
- the view and player position, with a `setviewpos x y z yaw pitch` line that puts you back on the spot;
- the window size;
- every renderer cvar, with changed ones marked and their defaults;
- every other changed cvar.

It is meant for reporting rendering problems: send both files. The console command is `spotReport`. ReShade effects and generated frames are not in the screenshot, which the text file notes. `setviewpos` now also takes the pitch.

## NVIDIA DLSS and Streamline are not included

This repository contains no NVIDIA DLSS SDK headers, libraries or DLLs, and it never will. The NVIDIA RTX SDKs license forbids using the SDK in a way that makes it subject to an open source license, and this project is GPL-3.0.

DLSS is an optional build setting (`USE_NGX`), off by default. Only `neo/renderer/Passes/DLSSPass.cpp` includes the SDK headers, and only from `NGX_SDK_PATH`. A clean clone builds and runs without any NVIDIA material, and `dlssStatus` then reports that DLSS is not compiled in.

**Keep DLSS builds to yourself.** A `USE_NGX` build links NVIDIA's proprietary NGX library into the executable. GPL-3.0 does not allow distributing a binary that combines GPL code with a proprietary library unless every copyright holder grants an exception, and none has. Building it for your own use is fine. Do not share or publish DLSS-enabled executables. This is a reading of the two licenses, not legal advice.

NVIDIA's license asks builds that include SDK source code to say so with this notice: "This software contains source code provided by NVIDIA Corporation." NVIDIA and DLSS are trademarks of NVIDIA Corporation.

**Streamline (Reflex and Frame Generation)** is the same in practice. The Streamline SDK's own code is MIT licensed, but none of it is in this repository either. It is an optional build setting (`USE_STREAMLINE`, off by default), read only from `STREAMLINE_SDK_PATH`. A `USE_STREAMLINE` build links nothing of NVIDIA's, and loads Streamline's DLLs at run time only when asked. Those DLLs, and the Frame Generation plugin `nvngx_dlssg.dll` above all, are NVIDIA's binaries under NVIDIA's terms. Don't commit them, and treat builds that ship with them like DLSS builds: for your own use.

## Acknowledgements

- **id Software:** the Doom 3 BFG Edition GPL source code, Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
- **Robert Beckebans and the RBDOOM-3-BFG contributors:** the engine this fork builds on, including its NVRHI renderer, TAA and PBR work. Individual contributors are credited in the file headers and in the git history.
- **NVIDIA:** NVRHI and the Donut-derived passes that upstream already uses, under the MIT license. See `LICENSE_EXCEPTIONS.md`.
- **Third-party code:** every other component and its license is listed in `LICENSE_EXCEPTIONS.md`.

## License

Same as upstream: the GNU General Public License version 3 (`LICENSE.md`), plus id Software's additional terms, with the exceptions listed in `LICENSE_EXCEPTIONS.md`. As GPL-3.0 section 5(a) requires, every file this fork changes carries the line `Copyright (C) 2026 Geffen111` in its header, and this section and the git history record what changed and when.

---

```
    ____   ____   ____                           _____  ____   ______ ______
   / __ \ / __ ) / __ \ ____   ____   ____ ___  |__  / / __ ) / ____// ____/
  / /_/ // __  |/ / / // __ \ / __ \ / __ `__ \  /_ < / __  |/ /_   / / __  
 / _, _// /_/ // /_/ // /_/ // /_/ // / / / / /___/ // /_/ // __/  / /_/ /  
/_/ |_|/_____//_____/ \____/ \____//_/ /_/ /_//____//_____//_/     \____/   
_______________________________________________________________________
```

RBDOOM-3-BFG Readme - https://github.com/RobertBeckebans/RBDOOM-3-BFG 

Download it from the [RBDOOM-3-BFG Mod DB Page](https://www.moddb.com/mods/rbdoom-3-bfg) 

<a href="https://www.moddb.com/mods/rbdoom-3-bfg" title="View RBDOOM-3-BFG on Mod DB" target="_blank"><img src="https://button.moddb.com/popularity/medium/mods/49231.png" alt="RBDOOM-3-BFG" /></a>

For discussions join the id Tech 4 Discord: https://discord.gg/Q3E9rUFnnP , #rbdoom3bfg

<img src="https://i.imgur.com/nSWBSUB.png">


# Table of Contents

This file contains the following sections:

1. [About the Port](#about)
2. [".plan"](#plan)
3. [Renderer Features Explained](#render)
4. [TrenchBroom Mapping Support](#trenchbroom)
5. [General Notes](#notes)
6. [License](#license)
7. [Getting the Source Code ](#source)
8. [Compiling on Windows](#compile_windows)
9. [Compiling on Linux](#compile_linux)
10. [Compiling on macOS](#compile_macos)
11. [Installation](#installation)
12. [New Console Variables](#console)
13. [Bug Reports](#reports)
14. [FAQ](#faq)
	



---
# About the Port <a name="about"></a>

`RBDOOM-3-BFG is a modernization effort of DOOM-3-BFG.`

RBDOOM-3-BFG is based on DOOM-3-BFG and the goal of this port is to bring DOOM-3-BFG up to latest technology in 2025 making it closer to Doom 2016 while still remaining a DOOM 3 port regarding the gameplay.

I started this project in 2012 and focused on making this code being future proof so other cool projects can build interesting things on top of it without the need to fix a lot of stuff first. Over 40 people all over the world contributed cool patches. Some results are:

## Gaming / Graphics Related
* DX12 / Vulkan support through NVRHI (NVIDIA Rendering Hardware Interface) (thanks to Stephen Pridham for major porting effort)
* Physically Based Rendering using GGX Cook-Torrence as in other modern engines (UE4, Unity) and 3D authoring tools like Blender 3.x or Adobe Substance
* Baked Global Illumination using Irradiance Volumes and Image Based Lighting that fix the pitch black areas
* Significantly improved performance with Intel's Masked Software Occlusion Culling (MOC) – hides non-visible objects more efficiently, perfectly 
* Soft shadows using a fat shadow mapping atlas: 
	* All 3 light types (point, spot, parallel/sun) are supported which means parallel lights (sun) use
	scene independent cascaded shadow mapping.complementing the classic BSP portal culling method
* Internal 64 bit HDR lighting with filmic ACES tone mapping and gamma-correct rendering in linear RGB space
* SMAA and Temporal Antialiasing (TAA) as cheap alternatives for MSAA
* Filmic post process effects like Chromatic Aberration and Dithering
* Retro Rendering modes for the nostalgia of the 8-bit and 16-bit eras including the Commodore 64, Amstrad CPC 6128, Sega Genesis and Sony PSX
* Screen Space Ambient Occlusion used to only dim down the Global Illumination contribution like in the Frostbite engine
* Bink video playback through libbinkdec (thanks to Daniel Gibson) or FFmpeg (thanks to Carl Kenner)
* Cinematic sequences can be skipped (thanks to Biel Bestué de Luna)
* Netcode fixes to allow multiplayer sessions to friends with +connect <ip of friend> (manual port forwarding required)
* Classic flashlight support
* More realistic blood effects including Screen Space Reflections

## Programming and Code Quality
* Flexible build system using CMake allowing to add optional features like FFmpeg for videos or OpenAL for sound
* Linux support for both GCC and Clang with a proper SDL 2 OS layer including gamepad support
* Win64 support and Visual Studio support up to VS 2019-2022
* macOS support (updated in 2023 thanks to Stephen Saunders)
* OpenAL Soft sound backend primarily developed for Linux but works on Windows as well
* Sourcecode cleanup using the Artistic Style C++ beautifier to ensure the Git diffs and logs are clean
* Fixed tons of warnings using the Clang compiler
* Fast compile times using precompiled header support which allows to compile the entire engine and builtin tools in less than 30 seconds on a Ryzen 9
* Although not really supported but runs on exotic hardware like MIPS64, PPC64, ARM64 and E2K architectures
* Updated idRenderLog with new markers to support RenderDoc and Nvidia's Nsight

## Modding Support
RBDOOM-3-BFG allows mod editing and has many tiny fixes so custom content can be put into mod directories and the engine accepts it like vanilla Doom 3.

* TrenchBroom Mapping Support - see more information in the TrenchBroom section
* New PBR related material keywords like basecolormap, normalmap, rmaomap
* invertGreen( normalmap.png ) material keyword to allow flipping the Y-Axis for tangent space normal maps 
* glTF2 .glb model support for static and skinned models (thanks to Harrie van Ginneken)
* Standalone `rbdmap.exe` BSP compiler that has the aas navigation compiler included
* Changed dmap to support compiling maps straight from glTF2 .glb models instead of .map files using a new polygon based workflow
* Wavefront OBJ model support to make it easier getting static models from Blender/Maya/3D Studio Max into TrenchBroom
* Added in-engine Flash debugging tools and new console variables
* Added support for Mikkelsen tangent space standard for new assets (thanks to Stephen Pridham)
* Bumped the static vertex cache limit of 31 MB to roughly ~ 64 MB to help with some custom models and maps by the Doom 3 community
* com_showFPS bigger than 1 uses ImGui to show more detailed renderer stats like the original console prints with r_speeds
* .png .exr .hdr image support
* .ogg sound file support
* .pk4 archive support
* Reworked virtual filesystem so .resources and .pk4 archives in mod directories have a higher priority than in base/
* Native C++ AI & Weapons framework instead of Doomscript in the IcedHellfire mod by Justin Marshall (`mods/icedhellfire` Git branch)


If you want to start mod from a directory, you should first specify your mod directory adding the following command to the launcher:

"+set fs_game modDirectoryName"

so it would end up looking like: RBDoom3BFG +set fs_game modDirectoryName

IMPORTANT: RBDOOM-3-BFG does not support old Doom 3 modifications that include sourcecode modifications in binary form (.dll)
You can fork RBDOOM-3-BFG and create a new renamed binary that includes all required C++ game code modifications. 

---
# ".plan" <a name="plan"></a>

If you want to see what is planned or in progress in a Trello/Kanban style manner look here: [RBDOOM-3-BFG projects](https://github.com/RobertBeckebans/RBDOOM-3-BFG/projects)

---
# Renderer Features Explained <a name="render"></a>

## Physically Based Rendering

Implementing Physically Based Rendering (PBR) in Doom 3 is a challenge and comes with a few compromises because the Doom 3 content was designed to work with the hardware constraints in 2004 and that even meant to run on a Geforce 3.

The light rigs aren't made for PBR but it is possible to achieve good PBR lighting even with the old content by tweaking the light formulars with a few good magic constants. However I also want to support the modding scene to allow them to create brand new PBR materials made with Substance Designer/Painter or other modern tools so multiple rendering paths have been implemented.

PBR allows artists to create textures that are based on real world measured color values and they look more or less the same in any renderer that follows the PBR guidelines and formulars.

***RBDOOM-3-BFG only supports the standard PBR Roughness/Metallic workflow.***

Adding PBR is a requirement to make the new content look the same in RBDOOM-3-BFG as in Blender 3.x with Cycles or Eevee and Substance Designer. PBR became the standard material authoring since 2014. With RBDOOM-3-BFG modders can work with modern tools and expect that their content looks as expected.

The PBR implementation is restricted to standard PBR using the Roughness/Metallic workflow for now. Specialized rendering paths for skin, clothes and vegetation will be in future releases.

<img src="https://i.imgur.com/DqTEbzU.jpg" width="384"> <img src="https://media.moddb.com/images/mods/1/50/49231/rbdoom-3-bfg-20210409-221842-001.png" width="384">

## PBR Texture format

<img src="https://i.imgur.com/j8nYYls.png" width="640">

In Doom 3 a classic simple materials looks like this:
```
textures/base_wall/snpanel2rust
{
  qer_editorimage		textures/base_wall/snpanel2rust.tga
	
  bumpmap           textures/base_wall/snpanel2_local.tga
  diffusemap        textures/base_wall/snpanel2rust_d.tga
  specularmap       textures/base_wall/snpanel2rust_s.tga
}
```

It's usually rendered with Blinn-Phong specular with a fixed specular exponent.
Specularmaps are more or less Gloss maps.

In RBDOOM-3-BFG it uses the PBR GGX Cook-Torrence formular and you can vary the roughness along the material like in other modern engines and you usually define a texture with the _rmao suffix.

RMAO Image Channels             | Description
:-----------------------------  | :------------------------------------------------
Red                             | Roughness
Green                           | Metalness
Blue                            | Ambient Occlusion

Example material:
```
models/mapobjects/materialorb/orb
{
  qer_editorimage   models/mapobjects/pbr/materialorb/substance/metal04_basecolor.png
  
  basecolormap      models/mapobjects/pbr/materialorb/substance/metal04_basecolor.png
  normalmap         models/mapobjects/pbr/materialorb/substance/metal04_normal.png
  rmaomap           models/mapobjects/pbr/materialorb/substance/metal04_rmao.png
}
```

The engine will also look for _rmao.[png/tga] overrides for old materials and if it finds those it will render them using a better PBR path. Old school specularmaps also go through a GGX pipeline but the roughness is estimated from the glossmap.

The Ambient Occlusion will be mixed with the Screen Space Ambient Occlusion and will only affect indirect lighting contributed by the environment probes.

## Baked Global Illumination using Irradiance Volumes and Image Based Lighting

*To achieve the typical PBR look from an artistic point of view it also means to that it is necessary to add indirect lighting.
Doom 3 and even Doom 3 BFG had no indirect lighting.*

Doom 3 BFG is a big game. Doom 3, Resurrection of Evil and Lost Missions sum up to 47 big single player levels with an average of ~60 - 110 BSP portal areas or let's call them rooms / floors. Each room can have up to 50 shadow casting lights and most of them are point lights.
I needed a good automatic solution that fixes the pitch black areas without destroying the original look and feel of the game.
I also needed to add environment probes for each room so PBR materials can actually reflect the environment.

So RBDOOM-3-BFG comes with 2 systems to achieve this and both are automatic approaches so everything can be achieved in a reasonable amount of time.
The first system are environment probes which are placed into the center of the rooms. They can also be manually tweaked by adding env_probe entities in the maps. They use L4 spherical harmonics for diffuse reflections and GGX convolved mip maps for specular reflections.
The second system refines this by using a light grid for each room which provides a sort of a localized/improved version of the surrounding light for each corner of the room.

### Irradiance Volumes aka Light Grids

RBDOOM-3-BFG 1.3.0 brings back the Quake 3 light grid but this time the grid points feature spherical harmonics encoded as octahedrons and it can be evaluated per pixel. This means it can be used on any geometry and serves as an irradiance volume.
Unlike Quake 3 this isn't radiosity which is limited to diffuse only reflections. The diffuse reflectivity is built using all kinds of incoming light: diffuse, specular and emissive (sky, light emitting GUIs, VFX).

<img src="https://i.imgur.com/DKoBaP6.png" width="384"> <img src="https://i.imgur.com/Yrhh28g.png" width="384">

Lightgrids can be baked after loading the map and by typing:

```
bakeLightGrids [<switches>...]
<Switches>
 limit[num] : max probes per BSP area (default 16384)
 bounce[num] : number of bounces or number of light reuse (default 1)
 grid( xdim ydim zdim ) : light grid size steps into each direction (default 64 64 128)
```

This will generate a ***.lightgrid*** file next to your .map file and it will also store a light grid atlas for each BSP area under ***env/maps/<path/to/your/map/>***

<img src="https://i.imgur.com/HeXnVLs.jpg" width="640">

Limit is 16384 by default and means the maximum number of light grid points in a single light grid.
Quake 3 had one light grid that streched over the entire map and distributed lighting every 64 x 64 x 128 units by default.
If the maps were too big then q3map2 made the default grid size broader like 80 x 80 x 144, 96 x 96 x 160 and so on until the maximum number of light grid points was reached.

The Quake 3 approach wouldn't work with Doom 3 because the maps are too big and it would result in up to 800k probes for some maps or the grid density would very coarse.

RBDOOM-3-BFG uses the bounding size of the BSP portal areas and puts smaller light grids into those BSP areas.

<img src="https://i.imgur.com/pTR06dH.png" width="640">

This way we can maintain a good grid density and avoid wasting storage because of light grid points that are in empty space.

> But what is an Irradiance Volume or Light Grid exactly?

It tells each model or lit pixel how the indirect diffuse lighting is coming from any direction. The Probulator page by Yuri O'Donnell has some good examples:

Left: The captured view using a panorama layout. Right: The Diffuse lighting using Level 4 Spherical Harmonics aka Irradiance.
<img src="https://i.imgur.com/4i52c4k.png" width="384"> <img src="https://i.imgur.com/Qq2HYuK.png" width="384">

Now think of this for each of the grid points in RBDOOM-3-BFG. If a model is placed between those probes the lighting will be interpolated by the nearest 8 grid points similar like in Quake 3.

Quake 3 only stored the dominant light direction, the average light color of that direction and an ambient color term for each grid point.
In RBDOOM-3-BFG you basically can have the diffuse lighting information for **any** world space direction instead.
This is a way more advanced technique.

### Image Based Lighting and Environment Probes

Environment probes supplement the light grids. While light grids provide diffuse lighting information the signal isn't good enough to provide plausible specular light reflections. This is where environment probes are needed.

If a level designer doesn't put any env_probe entities into a map then they are automatically distributed through the map using the BSP area bounds and placed in the center of them.

Environment probes can be computed after loading the map and by typing:
```
bakeEnvironmentProbes
```

This will generate EXR files in ***env/maps/<path/to/your/map/>***.

The environment probes use an octahedron encoding and the specular mipmaps are convolved using the Split Sum Approximation by Brian Karris [Epic 2013]. Convolving the environment probes is done on the CPU using the id Tech 5 multi threading code so it will consume all your available cores.

For artists this basically means if you increase the roughness in your material then you increase the mip map level of the environment probe it samples light from and it gets blurier.

### Fallback for Missing Data

If you haven't downloaded the additional baked light data from the [RBDOOM-3-BFG ModDB Page](https://www.moddb.com/mods/rbdoom-3-bfg) and just run RBDOOM-3-BFG.exe with the required DLLs (or you built it yourself) it will use an internal fallback.
RBDOOM-3-BFG.exe has one prebaked environment probe that is compiled into the executable.

<img src="https://i.imgur.com/Q9ONWaq.jpg" width="384"> <img src="https://i.imgur.com/tM0aEIV.png" width="384"> 

It's the light data from the Mars City 1 lobby in the screenshot above. Using this data for the entire game is inacurrate but a better compromise than using a fixed global light direction and some sort of Rim lighting hack like in version 1.2.0.
The default irradiance / radiance data gives the entire game a warmer look and it fits for being on Mars all the time.


### Some Examples of Indirect Lighting

<img src="https://i.imgur.com/DqTEbzU.jpg" width="384"> <img src="https://media.moddb.com/images/mods/1/50/49231/rbdoom-3-bfg-20210409-221842-001.png" width="384">

Single spot light render with direct lighting only

<img src="https://i.imgur.com/IRfNeoF.png" width="384"> 

Single spot light render causing indirect light bounce using the new irradiance light grid in RBDOOM-3-BFG combined with SSAO

<img src="https://media.moddb.com/images/mods/1/50/49231/rbdoom-3-bfg-20210510-144932-005.png" width="384">

`Raytraced` reference in Blender 2.83 with Cycles raytracing

<img src="https://media.moddb.com/images/mods/1/50/49231/test_radiosity2_2.png" width="384"> 

Left: No global illumination. Ambient is pitch black like in original Doom 3. Right: Extra ambient pass for global illumination with r_forceAmbient 0.5.

<img src="https://i.imgur.com/LRJBJwV.png" width="384"> <img src="https://i.imgur.com/GPD2aIr.png" width="384">

<!--
<img src="https://i.imgur.com/PVAXGui.png" width="384"> <img src="https://i.imgur.com/NleLuWY.png" width="384">

<img src="https://i.imgur.com/vxAgY2S.png" width="384"> <img src="https://i.imgur.com/8avH7DY.png" width="384">

<img src="https://i.imgur.com/KESmZld.png" width="384"> <img src="https://i.imgur.com/lHc7Pb9.png" width="384">
-->
<img src="https://i.imgur.com/qIq1xPi.png" width="384"> <img src="https://i.imgur.com/tGoceNP.png" width="384">

<img src="https://i.imgur.com/45YCeSf.png" width="384"> <img src="https://i.imgur.com/GBDbml1.png" width="384">

<!--
Some examples that show additional environment lighting on all assets.

<img src="https://i.imgur.com/xBPa2Y8.png" width="384"> <img src="https://i.imgur.com/MCjwFE7.png" width="384">


## HDR

Left: Wrong original Blinn-Phong in sRGB gamma space. Right: Gamma correct HDR rendering in linear RBG + ACES Film Tonemapping 

<img src="https://i.imgur.com/z5GRIFa.png" width="384"> <img src="https://i.imgur.com/4WJGNzX.png" width="384">

<img src="https://i.imgur.com/6R42aoG.png" width="384"> <img src="https://i.imgur.com/A7VLpRM.png" width="384">

## Screen Space Ambient Occlusion
r_useSSAO 1 darkens the corners of the scene and also removes too much ambient added by the Global Illumination.

<img src="https://i.imgur.com/AP2tBVd.png" width="384"> <img src="https://i.imgur.com/dJ1dY4X.png" width="384">
"""
-->
## Filmic Post Processing
If you enable it with r_useFilmicPostFX 1 then you play DOOM 3 BFG the optics of a Zack Snyder movie.

It adds chromatic abberation and filmic dithering using Blue Noise.
The effect is heavy and is usually aimed in Film production to mix real camera footage with CG generated content.

Dithering demonstration: left side is quantized to 3 bits for each color channel. Right side is also only 3 bits but dithered with chromatic Blue Noise. The interesting fact about the dithering here is shown in the upper debug bands.
The first top band is the original signal. The second shows just 8 blocks and if you dither the those blocks with Blue Noise then it is close to the original signal which is surprising.

<img src="https://i.imgur.com/QJv2wH2.png" width="384"> <img src="https://i.imgur.com/MaXqld4.png" width="384">


# TrenchBroom Mapping Support <a name="trenchbroom"></a>

<img src="https://i.imgur.com/3sUxOZi.jpg" width="640">

***The goal of the TrenchBroom support is to make mapping for RBDOOM-3-BFG as easy as for Quake 1.***

Mapping for Doom 3 BFG using TrenchBroom requires an extended unofficial build that is bundled with the official RBDOOM-3-BFG 7z package.
You can find the customized TrenchBroomBFG version under tools/trenchbroom/.

More information about this custom TrenchBroomBFG and the source code is here:

https://github.com/RobertBeckebans/TrenchBroomBFG

Doom 3 BFG also requires some extensions in order to work with TrenchBroom. 
The Quake 1/2/3 communities already adopted the Valve 220 .map format in the BSP compilers and I did the same with dmap in RBDOOM-3-BFG.

### TrenchBroomBFG speficic Changes
* idMapFile and dmap were changed to support the Valve 220 .map format to aid mapping with TrenchBroom
* Added exportFGD `[nomodels]` console command which exports all def/*.def entityDef declarations to base/_tb/fgd/ as Forge Game Data files. TrenchBroom has native support to read those files https://developer.valvesoftware.com/wiki/FGD.
If the nomodels argument is not given then it will also export all needed models by entity declarations to base/_tb/ as Wavefront OBJ files.
* Support ***angles*** keyword again for TrenchBroom like in Quake 3
* Added cmd convertMapToValve220 `<map>`
* Added cmd exportImagesToTrenchBroom which decompresses and saves all .bimage images to _tb/*.png files
* Added cmd exportModelsToTrenchBroom which saves all .base|.blwo|.bmd5mesh models to _tb/*.obj files


---
# General Notes <a name="notes"></a>

A short summary of the file layout:

Directory                          | Description
:--------------------------------- | :------------------------------------------------
RBDOOM-3-BFG/base/                 | Doom 3 BFG media directory ( models, textures, sounds, maps, etc. )
RBDOOM-3-BFG/neo/                  | RBDOOM-3-BFG source code ( renderer, game code for multiple games, OS layer, etc. )
RBDOOM-3-BFG/build/                | Build folder for CMake
RBDOOM-3-BFG/tools/trenchbroom     | TrenchBroomBFG level editor customized for DOOM 3 and RBDOOM-3-BFG
RBDOOM-3-BFG/tools/bfgpakexlorer   | BFG Resource File Manager by George Kalampokis aka Mr.GK
RBDOOM-3-BFG/tools/optick-profiler | Optick is a super-lightweight C++ profiler for Games
RBDOOM-3-BFG/tools/runtimedeps     | Visual Studio C++ Redistributables if you have problems to start the engine or the tools

The GPL release does not contain any game data, the game data is still
covered by the original EULA and must be obeyed as usual.

You must patch the game to the latest version.

You can purchase Doom 3 BFG Edition from GOG (DRM Free):
https://www.gog.com/game/doom_3_bfg_edition

Or the game can be purchased from Steam (with DRM):
http://store.steampowered.com/app/208200/


## Steam
The Doom 3 BFG Edition GPL Source Code release does not include functionality for integrating with 
Steam.  This includes roaming profiles, achievements, leaderboards, matchmaking, the overlay, or
any other Steam features.

## Bink Video playback
The RBDOOM-3-BFG Edition GPL Source Code release includes functionality for rendering Bink Videos through FFmpeg or libbinkdec.

---
# License <a name="license"></a>
See LICENSE.md for the GNU GENERAL PUBLIC LICENSE Version 3, 29 June 2007

ADDITIONAL TERMS:  The Doom 3 BFG Edition GPL Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU GPL which accompanied the Doom 3 BFG Edition GPL Source Code.  If not, please request a copy in writing from id Software at id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

See LICENSE_EXCEPTIONS.md for all parts of the code that are not covered by the GPL.

---
# Getting the Source Code <a name="source"></a>

This project's GitHub.net Git repository can be checked out through Git with the following instruction set: 

	> git clone --recursive https://github.com/RobertBeckebans/RBDOOM-3-BFG.git DoomCode

Existing repositories can be updated manually:

	> git submodule update --init --recursive




---
# Compiling on Windows <a name="compile_windows"></a>

1. Download and install the Visual Studio 2022 Community Edition.

2. Download and install the latest CMake and make sure cmake.exe is added to your global or user PATH.

3. Download and install the latest Vulkan SDK from LunarG: https://www.lunarg.com/vulkan-sdk/
You can skip this step if you compile with DX12 only by adding -DUSE_VULKAN=OFF to the CMake options.

4. Download ISPC from https://github.com/ispc/ispc/releases and unpack the binary to `DoomCode/tools/ispc/bin/ispc.exe`

5. Generate the VS2022 projects using CMake by doubleclicking a matching configuration .bat file in the `DoomCode/neo/` folder.
Recommended in this case is `cmake-vs2022-win64-no-ffmpeg.bat`

6. Use the VS2022 solution to compile what you need:
	`DoomCode/build/RBDoom3BFG.sln`
	

## Optional if you want to use FFmpeg

6. Download ffmpeg-4.2.2-win64-shared.zip from https://github.com/advancedfx/ffmpeg.zeranoe.com-builds-mirror/releases

7. Extract the FFmpeg DLLs to the `DoomCode/` main folder


---
# Compiling on and Running on Linux <a name="compile_linux"></a>

1. Go to https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.8.2405 and download the DXC binaries for Linux and put them into your local PATH.
	
	E.g. Unpack linux_dxc_2024_05_24.x86_64.tar.gz to `~/.local` and make `~/.local/bin/dxc` as executable with chmod +x

	As an alternative you can add `-DDXC_CUSTOM_PATH=<path-to-dxc-binary>` to the CMake options.  Please make sure to specify only the **directory path** to dxc, and don't include the binary name itself.

2. You need the following dependencies in order to compile RBDoom3BFG with all features:

	On Debian or Ubuntu:

		> sudo apt install cmake libsdl2-dev libopenal-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libvulkan-dev libncurses-dev
		> sudo snap install ispc
	
	On Fedora
		
		> sudo dnf install cmake clang ispc SDL2-devel openal-soft-devel ffmpeg-free-devel ncurses-devel vulkan-devel
	
	On ArchLinux 
	
		> sudo pacman -S sdl2 cmake ispc openal ffmpeg

	On openSUSE
	
		> sudo zypper install cmake ispc libSDL2-devel openal-soft-devel

	You don't need FFmpeg to be installed. You can turn it off by adding -DFFMPEG=OFF and -DBINKDEC=ON to the CMake options. It is enabled by default because the bundled libbinkdec is slow during development if compiled for Debug mode.

3. Checkout the source code into a new `DoomCode` directory

		> git clone --recursive https://github.com/RobertBeckebans/RBDOOM-3-BFG.git DoomCode

4. Generate the Makefiles using CMake:

		> cd DoomCode/neo/
		> ./cmake-linux-release.sh
	
5. Compile the engine and tools in `DoomCode/build/` with

		> make -j<number of your cores>

6. Copy the base folder of your `Steam/steamapps/common/DOOM 3 BFG Edition/base/` over to `DoomCode/base/` See also [Installation](#installation)

7. Download the 7z from https://github.com/RobertBeckebans/RBDOOM-3-BFG/releases/tag/v1.6.0 and unpack the base/*.pk4 files into your `DoomCode/base/` folder

8. Copy `DoomCode/build/RBDoom3BFG` to `DoomCode/`

9. Start the game in `DoomCode/`

---
# Compiling on macOS <a name="compile_macos"></a>

1.	Download and install Homebrew (https://brew.sh) for single architecture builds on macOS Catalina (10.15) or later, or MacPorts (https://www.macports.org/install.php) for universal architecture builds on macOS Big Sur (11.0) or later.

2.	You need the following dependencies in order to compile RBDoom3BFG with all features:

		> brew install cmake ispc sdl2 openal-soft ffmpeg (for single arch libraries only)
		or
		> sudo port install cmake ispc libsdl2 +universal openal-soft +universal (for universal arch libraries)
		
	You don't need FFmpeg to be installed. You can turn it off by adding -DFFMPEG=OFF and -DBINKDEC=ON to the CMake options. For debug builds FFmpeg is enabled by default because the bundled libbinkdec is slow during development if compiled for Debug mode.  For release, retail and universal builds FFmpeg is disabled and libbinkdec is enabled by default.
	
	The Vulkan SDK 1.3.275.0 (minimum) or 1.3.296.0 (min recommended) or later must be installed and can be obtained from https://vulkan.lunarg.com/sdk/home#mac
	
3. Checkout the source code into a new `DoomCode` directory (now contains performance optimizations for macOS):

		> git clone --recursive https://github.com/RobertBeckebans/RBDOOM-3-BFG.git DoomCode

4. Generate the Makefiles using CMake:

	For command line builds:

		> cd DoomCode/neo/
		> ./cmake-macos-release.sh
	
	For Xcode builds:
	
		> cd DoomCode/neo/
		> ./cmake-xcode-release.sh	
		or
		> ./cmake-xcode-universal.sh (universal build on macOS Big Sur / Xcode 12.2 or later)
	
	Xcode release and universal builds now automatically package the executable into a macOS app bundle, defining an Info.plist file and copying the base directory and custom icon into the application bundle's Contents/Resources folder.  This is controlled by adding -DMACOSX_BUNDLE=ON to the CMake options.
	
	For single architecture builds (debug, release, retail) the default openal-soft paths are set for Homebrew, while for universal builds the default paths are set for MacPorts. The single architecture build scripts are now portable and automatically detect Homebrew's openal-soft path prefix for x86 and Apple Silicon.  The universal build script remains portable since MacPorts uses the same openal-soft installation path on x86 and Apple Silicon.
	
5. Compile RBDOOM-3-BFG targets:

	For command line builds:

		> cd ../build
		> make -j<number of your cores>
	
	For Xcode builds double click on `DoomCode/xcode-<buildtype>/RBDoom3BFG.xcodeproj` and start the build. The generated Xcode project file is pre-configured with the correct targets and build settings.

---
# Installation <a name="installation"></a>

## For 99% of all users:

1. Download the newest version from the [RBDOOM-3-BFG ModDB Page](https://www.moddb.com/mods/rbdoom-3-bfg) 

<a href="https://www.moddb.com/mods/rbdoom-3-bfg" title="View RBDOOM-3-BFG on Mod DB" target="_blank"><img src="https://button.moddb.com/popularity/medium/mods/49231.png" alt="RBDOOM-3-BFG" /></a>

2. Make a new `DoomBFG` folder

3. Copy `base/` from your Steam Doom 3 BFG folder into `DoomBFG`

4. Extract it over `DoomBFG`

This should also work fine with your GOG installation.

---
## The following instructions are primarily intended for `Linux` and `macOS` users and all hackers on other operating systems.

Linux users are advised to compile the engine from the Github source code and to put the `base/` data from the retail game into the `DoomCode/base/` or `$XDG_DATA_HOME/rbdoom3bfg/base` directory. macOS users are also advised to compile the engine from the Github source code but to put the `base/` data from the retail game into their `~/Library/Application Support/RBDOOM-3-BFG/base/` directory. For both Linux and macOS you must also copy the `base/*.pk4` files from the unzipped RBDOOM-3-BFG ModDB download (or the [RBDOOM-3-BFG 1.6.0 Release](https://github.com/RobertBeckebans/RBDOOM-3-BFG/releases/download/v1.6.0/RBDOOM-3-BFG-1.6.0.22-full-win64-20250510-git-ba39ba6.7z)) into your `DoomCode/base/` directory.

On Linux and macOS the easiest way to install is with SteamCMD: https://developer.valvesoftware.com/wiki/SteamCMD.
See the description on https://developer.valvesoftware.com/wiki/SteamCMD#Linux (macOS is directly below that) on how to install SteamCMD on your system. You won't have to create a new user.

Then you can download Doom 3 BFG with

	> ./steamcmd.sh +@sSteamCmdForcePlatformType windows +login <YOUR_STEAM_LOGIN_NAME> +force_install_dir ./doom3bfg/ +app_update 208200 validate +quit

(replace <YOUR_STEAM_LOGIN_NAME> with your steam login name)
When it's done you should have the normal windows installation of Doom 3 BFG in ./doom3bfg/ and the needed files in ./doom3bfg/base/
That number is the "AppID" of Doom 3 BFG; if you wanna use this to get the data of other games you own, you can look up the AppID at https://steamdb.info/

NOTE that we've previously recommended using download_depot in the Steam console to install the game data. That turned out to be unreliable and result in broken, unusable game data. So use SteamCMD instead, as described above.

Alternatively with the GOG installer, you can use Wine to install the game. See https://winehq.org/download for details on how to install wine for Linux and macOS.

Once Wine is installed and configured on your system install Doom 3 BFG edition using the downloaded installers from gog.com:

	> wine setup_doom_3_bfg_1.14_\(13452\)_\(g\).exe

(there will be several .exe files from GOG, make sure all of them are in the same directory)

Once this is complete, by default you can find your Doom 3 BFG `base/` directory at `.wine/drive_c/GOG\ Games/DOOM\ 3\ BFG/base`.

Note that you may want to create a autoexec.cfg file in the `DoomCode/base/` directory with the following content:

* set sys_lang "english"

This will ensure the game and its menus are in english and don't default to something else. Alternatives include:

* set sys_lang "english"
* set sys_lang "french"
* set sys_lang "german"
* set sys_lang "italian"
* set sys_lang "japanese"
* set sys_lang "spanish"

On macOS the RBDoom3BFG executable will also search for game data within an app bundle's Contents/Resources/base folder, and as a last resort, within the absolute path /Applications/RBDoom3BFG.app/Contents/Resources/base.  In addition, if you want the game to be standalone without dependencies on pre-installed dynamic libs, you can use macdylibbundler to bundle all external dylib dependencies into the app bundle (see https://github.com/auriamg/macdylibbundler or simply install via "brew install dylibbundler" or "sudo port install dylibbundler").  For example, the following command will copy all external dylib dependencies to the Contents/libs directory of the game's app bundle and adjust the rpaths within the RBDoom3BFG executable and copied dylibs.

	> dylibbundler -od -b -x RBDoom3BFG.app/Contents/MacOS/RBDoom3BFG -d RBDoom3BFG.app/Contents/libs/

After running dylibbundler you may need to re-sign the modified executable and dylibs if planning to run on **Apple Silicon** machines.  Newer versions of dylibbundler now do this automatically.  The output of dylibbundler will indicate which executable and dylibs (if any) require re-signing.  This code signing step is not needed for x86-based Macs.

	> codesign -s - --force RBDoom3BFG.app/Contents/libs/lib<modified-by-dylibbundler>.dylib
	...
	> codesign -s - --force RBDoom3BFG.app/Contents/MacOS/RBDoom3BFG

---
# New Console Variables and Commands <a name="console"></a>


## Gaming Related
Name                                   | Description
:--------------------------------------| :------------------------------------------------
r_graphicsAPI                          | Default DX12, can be either DX12 or Vulkan on Windows
r_antiAliasing                         | Different Anti-Aliasing modes
r_exposure [0 .. 1]                    | Default 0.5, controls brightness and affects HDR -> sRGB Rec. 709 exposure key. This is what you change in the video brightness options
r_useSSAO [0, 1]                     | Use Screen Space Ambient Occlusion to darken the corners in the scene and give it more depth
r_forceAmbient                         | Default 0.5, controls additional brightness by Global Illumination 
r_useFilmicPostFX [0, 1]               | Apply several post process effects to mimic a filmic look
r_useCRTPostFX [0 .. 2]                | CRT monitor/TV filter
r_renderMode [0 .. 9]				   | Default 0 = Doom, 1 = CGA, 2 = CGA Highres, 3 = Commodore 64, 4 = Commodore 64 Highres, 5 = Amstrad CPC 6128, 6 = Amstrad CPC 6128 Highres, 7 = Sega Genesis, 8 = Sega Genesis Highres, 9 = Sony PSX

## Modding Support
Name                              | Description
:--------------------------------------| :------------------------------------------------
listCvars `[new]`                      | Option that lists all cvars that have been added to this sourceport
dmap mapfile                           | Command: Compiles a .map to its corresponding BSP .proc, Collision .cm files and Area Awareness System (AI navigation) .aas files. Just type dmap to list all options
dmap `[glview]` mapfile                | DMap option that exports the BSP areas and portals to .obj for debugging purposes
bakeEnvironmentProbes `mt[num]`        | Command after loading a map. Captures all env_probe entities and stores them to disc
bakeLightGrids [`<switches>`...]       | `<Switches>` limit[num] : max probes per BSP area (default 16384) bounce[num] : number of bounces or number of light reuse (default 1) grid( xdim ydim zdim ) : light grid size steps into each direction (default 64 64 128) mt[num] : number of threads used for baking (default max logical cores)
exportScriptEvents                     | Command: Generates a new script/doom_events.script that reflects all registered class events in the idClass C++ system. The gamecode still needs to be extended to add the original comments of the events
exportFGD `[nomodels]`                 | Command: Exports all entity defs to base/_tb/*.fgd for usage in convertMapToValve220 `<map>`           | 
exportImagesToTrenchBroom              | Command: Decompresses and saves all TB relevant .bimage images to base/_tb/*.png files
exportModelsToTrenchBroom              | Command: Saves all binarized models to base/_tb/*.obj files
convertMapToValve220 `<map>`           | Command: Saves *_valve220.map version of the given map. This makes it editable with TrenchBroomBFG. 
convertMapQuakeToDoom `<map>`          | Command: Expects a Quake 1 .map in the Valve220 format and does some Doom 3 specific fixes
exportEntityDefsToBlender              | Command: Exports all entity and model defs to base/_bl/entities.json for usage in Blender before loading a map.
exportMapToOBJ                         | Command: Convert .map file to .obj/.mtl
swf_show                               | Cvar: Draws the bounding box of instanced Flash sprites in red and their names
makeMaterials `<folder>`               | Command: Make a .mtr file based on PBR naming conventions
makeZooMapForModels                    | Command: Makes a Source engine style zoo map with mapobject/models like .blwo, .base et cetera and saves it to maps/zoomaps/zoo_models.map. This helps mappers to get a good overview of the trememdous amount of custom models available in Doom 3 BFG by sorting them into categories and arranging them in 3D. It also filters models so that only modular models are picked that can be reused in new maps.

# Bug Reports <a name="reports"></a>

The best way for telling about a bug is by submitting a bug report at our GitHub bug tracker page:

	https://github.com/RobertBeckebans/RBDOOM-3-BFG/issues?state=open

If you want to report an issue with the game, you should make sure that your report includes all information useful to characterize and reproduce the bug.

* Search on Google
* Include the computer's hardware and software description ( CPU, RAM, 3D Card, distribution, kernel etc. )
* If appropriate, send a console log, a screenshot, an strace ..
* If you are sending a console log, make sure to enable developer output:

> RBDoom3BFG.exe +set developer 1 +set logfile 2

You can find your qconsole.log on Windows in C:\Users\<your user name>\Saved Games\id Software\RBDOOM 3 BFG\base\
	
---
# FAQ <a name="faq"></a>

**Q**: Why bother with DOOM-3-BFG in 2025?
**A**: It is fun, period. Doom 3 is from 2004 but it is still an impressive and entertaining game. In 2011 id Software added many results from the development of Rage like its own Flash SWF and ActionScript 2 interpreter, proper support for gamepads and widescreens. It also combines the gamecode for Doom 3 and its missionpacks and runs it in a seperate thread and it has many multithreaded rendering optimizations. 
DOOM-3 and DOOM-3-BFG are some of the most transparent games available where you can open all files and inspect how the game was built.
Unlike Quake 1-3, DOOM-3-BFG shipped with all level .map sources for 47 single player maps.
There is plenty of stuff you can learn from it like solid run & gun core gameplay, AI, animations, client/server multiplayer, level design or simple and elegant engine design.

**Q**: Why bother with the DOOM-3-BFG engine in 2025?
**A**: The engine compiles faster than opening a project in Unity or Unreal. Maybe you just appreciate that it doesn't require more than 300 MB of RAM and 3072 MB of VRAM while running a complex game like Doom 3. Maybe it is just nice that it can run Epic's Sun Temple demo with over 230 fps @ 1080p on a Geforce 2070 Super unlike UE4.

<!-- 
<img src="https://i.imgur.com/cwwr4z5.png" width="800">
-->

**Q**: Can I use this engine to make a commercial game?
**A**: You can but don't bother me to give you free support and you probably should use Unreal Engine 4/5. I am a full time game developer and usually don't have time for any free support. I recommend that you have moderate C++ skills even if you are an artist. Technical designers (coders who became artists) might benefit most from this engine. Keep in mind that the GPL license will lock you out of the console markets because you can't use proprietary APIs covered by NDAs. However you can sell your game on Steam without problems.

Some people already work on total conversions and there is a community on the id Tech 4 Discord server where you can ask questions and get some support:
https://discord.gg/Q3E9rUFnnP

**Q**: How do I know what code you've changed?
**A**: Apart from the Git log diffs, you can look for `// RB` in the source code. Many other contributors commented their changes in the same way. I enforced the usage of Astyle in this project which also makes it alot easier to compare it against other ports of DOOM-3-BFG. Simply format the other ports with Astyle like I do in neo/astyle-code.bat and you can compare the code easily in WinMerge or KDiff3.

**Q**: How do I open the .resource files?
**A**: If you install this package you can start the engine, open the console and run exec extract_resources.cfg. This will create a baseref/ folder next to your base/ folder with the indidividual files like .mtr materials or .def entity declarations.

