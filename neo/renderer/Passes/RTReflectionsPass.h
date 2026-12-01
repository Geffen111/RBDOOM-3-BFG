/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 2026 Geffen111

This file is part of the Doom 3 BFG Edition GPL Source Code ("Doom 3 BFG Edition Source Code").

Doom 3 BFG Edition Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 BFG Edition Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 BFG Edition Source Code.  If not, see <http://www.gnu.org/licenses/>.

===========================================================================
*/

#ifndef RENDERER_PASSES_RTREFLECTIONSPASS
#define RENDERER_PASSES_RTREFLECTIONSPASS

#include <nvrhi/nvrhi.h>

class BindingCache;
class CommonRenderPasses;
class RayTracingScene;
struct viewDef_t;

/*
================================================================================================

RTReflectionsPass

Ray traced reflections on glossy surfaces (DX12, inline ray queries), in three steps after the
opaque scene is lit and before the fog and translucent surfaces:

1. Trace: every pixel whose specular lobe is narrow enough (Ray Reconstruction's normal, roughness
   and specular albedo guides) traces one ray into the ray traced scene, mirror or GGX sampled. A
   hit that the lit scene shows on screen takes its colour; others keep position, normal, albedo
   and emission for shading (builtin/rt/reflections_trace).
2. AddLight, once per light stage: Doom 3's light model at the hits, with a shadow ray
   (builtin/rt/reflections_light).
3. Composite: the reflected light times the specular albedo is added to the HDR scene; the ambient
   pass leaves its probe specular out by the same weight (builtin/rt/reflections_composite).

Ray Reconstruction denoises the result with the rest of the image.

================================================================================================
*/

struct RTReflectionConstants
{
	idVec4	viewOrigin;
	idVec4	viewForward;
	idVec4	viewRight;
	idVec4	viewUp;
	idVec4	renderSize;
	idVec4	params;
	idVec4	params2;
	idVec4	lightProjectionS;
	idVec4	lightProjectionT;
	idVec4	lightProjectionQ;
	idVec4	lightFalloffS;
	idVec4	lightColor;
	idVec4	lightOrigin;
	idVec4	params3;
};

// one light stage, set up as the interaction passes set it up; planes in world space
struct RTReflectionLight
{
	idPlane					projection[4];		// S, T, Q and the falloff S
	idVec3					color;
	idVec3					origin;
	bool					ambient;			// an ambient light: no N.L and no shadow
	bool					shadow;				// trace a shadow ray
	nvrhi::ITexture*		falloffImage;
	nvrhi::ITexture*		projectionImage;
};

class RTReflectionsPass
{
public:
	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// step 1; false when nothing was traced (no hit tables, shaders missing)
	bool					Trace( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* scene, nvrhi::ITexture* depth,
								   nvrhi::ITexture* normalRoughness, nvrhi::ITexture* specularAlbedo, nvrhi::ITexture* sceneColor, uint32_t frame );

	// step 2, after Trace
	void					AddLight( nvrhi::ICommandList* commandList, const RTReflectionLight& light );

	// step 3: adds the reflections to color, the HDR scene (a UAV)
	void					Composite( nvrhi::ICommandList* commandList, nvrhi::ITexture* color );

	int						GetNumLights() const
	{
		return numLights;
	}

	// the hit distance of each pixel's ray (w; 0 no ray, -1 a miss), for Ray Reconstruction
	nvrhi::ITexture*		GetHitPositionTexture() const
	{
		return hitPosition;
	}

	// fork: the specular hit distance Ray Reconstruction takes (R32F, render size): world distance from
	// the surface to the reflection ray's hit, the trace distance for misses, 0 where no ray was
	// traced. Null unless this view's Composite wrote it.
	nvrhi::ITexture*		GetHitDistanceTexture() const
	{
		return composited ? hitDistance.Get() : nullptr;
	}

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless );
	bool					InitPipelines( nvrhi::IBindingLayout* bindless );
	void					CreateTargets( int width, int height );

	nvrhi::IDevice*			device = nullptr;
	CommonRenderPasses*		commonPasses = nullptr;
	BindingCache*			bindingCache = nullptr;

	ComputeShader			trace;
	ComputeShader			light;
	ComputeShader			composite;
	bool					pipelinesFailed = false;
	nvrhi::IBindingLayout*	pipelineBindless = nullptr;	// the bindless layout the pipelines were made with

	nvrhi::BufferHandle		constantBuffer;
	RTReflectionConstants	constants;

	nvrhi::TextureHandle	hitPosition;
	nvrhi::TextureHandle	hitNormal;
	nvrhi::TextureHandle	hitAlbedo;
	nvrhi::TextureHandle	radiance;
	nvrhi::TextureHandle	hitDistance;
	int						targetWidth = 0;
	int						targetHeight = 0;

	// this view's, between Trace and Composite
	RayTracingScene*		scene = nullptr;
	nvrhi::ITexture*		specularAlbedoTexture = nullptr;
	nvrhi::ITexture*		normalRoughnessTexture = nullptr;
	int						numLights = 0;
	bool					traced = false;
	bool					composited = false;	// Composite wrote this view's hit distance
};

#endif
