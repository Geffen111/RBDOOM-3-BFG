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

#ifndef RENDERER_PASSES_RTGIPASS
#define RENDERER_PASSES_RTGIPASS

#include <nvrhi/nvrhi.h>
#include <vector>

class BindingCache;
class CommonRenderPasses;
class RayTracingScene;
class LightGrid;
struct viewDef_t;
struct RTReflectionLight;

/*
================================================================================================

RTGIPass

Ray traced light grid refresh: the light grid probes the ambient pass lights surfaces with get
their irradiance from rays into the ray traced scene every few frames, instead of only from the
bake, so the indirect light follows lights that switch, flicker or move, doors that open, the
flashlight, and screens and other glowing surfaces (DX12, inline ray queries; DDGI's pattern on
RBDOOM's grid).

Each area keeps a runtime copy of its baked atlas (LightGrid::giImage, the same layout, so
builtin/lighting/ambient_lightgrid_IBL reads it unchanged). Every frame, before the ambient pass:

1. Trace: a budget of probes from the areas the view's surfaces sample, nearest areas first and
   round robin within each, send rays over the sphere. Hits keep position, normal and albedo, and
   start with what they give off plus the light the grid already lends them, so light bounces on
   from update to update (builtin/rt/gi_trace).
2. AddLight, once per light stage: Doom 3's light model at the hits, with a shadow ray
   (builtin/rt/gi_light), as the reflection passes light their hits.
3. Integrate: each probe's rays become the irradiance of its tile's texels, blended into the
   atlas with what was there (builtin/rt/gi_integrate).

================================================================================================
*/

// matches gi_common.inc.hlsl
struct RTGIConstants
{
	idVec4	params;
	idVec4	jobs;
	idVec4	gridOrigin;
	idVec4	gridSize;
	idVec4	gridBounds;
	idVec4	atlasSize;
	idVec4	rotation0;
	idVec4	rotation1;
	idVec4	rotation2;
	idVec4	lightProjectionS;
	idVec4	lightProjectionT;
	idVec4	lightProjectionQ;
	idVec4	lightFalloffS;
	idVec4	lightColor;
	idVec4	lightOrigin;
};

struct RTGIProbeJob
{
	idVec4		position;
	uint32_t	tile[4];
};

class RTGIPass
{
public:
	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// step 1; false when nothing was traced (no grid in view, no hit tables, shaders missing)
	bool					Trace( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* scene, uint32_t frame );

	// step 2, after Trace
	void					AddLight( nvrhi::ICommandList* commandList, const RTReflectionLight& light );

	// step 3: the probes' new irradiance into their areas' atlases
	void					Integrate( nvrhi::ICommandList* commandList );

	int						GetNumProbes() const
	{
		return numJobs;
	}
	int						GetNumAreas() const
	{
		return int( areas.size() );
	}
	int						GetNumLights() const
	{
		return numLights;
	}

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	struct AreaUpdate
	{
		const LightGrid*	grid;
		int					firstJob;
		int					numJobs;
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless );
	bool					InitPipelines( nvrhi::IBindingLayout* bindless );
	void					CreateTargets( int rays, int jobs );
	bool					PrepareArea( nvrhi::ICommandList* commandList, const LightGrid* grid );
	void					SetGrid( const LightGrid* grid );

	nvrhi::IDevice*			device = nullptr;
	CommonRenderPasses*		commonPasses = nullptr;
	BindingCache*			bindingCache = nullptr;

	ComputeShader			copy;
	ComputeShader			trace;
	ComputeShader			light;
	ComputeShader			integrate;
	bool					pipelinesFailed = false;
	nvrhi::IBindingLayout*	pipelineBindless = nullptr;

	nvrhi::BufferHandle		constantBuffer;
	nvrhi::BufferHandle		jobBuffer;
	int						jobCapacity = 0;

	// the rays' hits, one row per probe
	nvrhi::TextureHandle	hitPosition;
	nvrhi::TextureHandle	hitNormal;
	nvrhi::TextureHandle	hitAlbedo;
	nvrhi::TextureHandle	radiance;
	int						targetRays = 0;
	int						targetJobs = 0;

	RTGIConstants			constants;
	RayTracingScene*		scene = nullptr;
	std::vector<AreaUpdate>	areas;
	int						numJobs = 0;
	int						numRays = 0;
	int						numLights = 0;
	bool					traced = false;
};

#endif
