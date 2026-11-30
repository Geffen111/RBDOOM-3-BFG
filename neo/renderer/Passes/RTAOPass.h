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

#ifndef RENDERER_PASSES_RTAOPASS
#define RENDERER_PASSES_RTAOPASS

#include <nvrhi/nvrhi.h>

class BindingCache;
class CommonRenderPasses;
class RayTracingScene;
struct viewDef_t;

/*
================================================================================================

RTAOPass

Ray traced ambient occlusion (DX12, inline ray queries), in place of SSAO. It runs after the
geometry buffer pass and before the ambient pass, and writes the ambient occlusion target the
ambient pass reads (_ao0), so only the ambient and probe light is darkened, as with SSAO:

1. Trace: a few short cosine distributed rays per pixel from the Ray Reconstruction guide normals
   into the ray traced scene; close hits occlude more (builtin/rt/ao_trace).
2. Filter: a depth and normal aware blur into _ao0 (builtin/rt/ao_filter).

The pattern changes every frame, so TAA or Ray Reconstruction average what the blur leaves.

================================================================================================
*/

struct RTAOConstants
{
	idVec4	viewOrigin;
	idVec4	viewForward;
	idVec4	viewRight;
	idVec4	viewUp;
	idVec4	renderSize;
	idVec4	params;
	idVec4	params2;
};

class RTAOPass
{
public:
	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// writes output (the ambient occlusion target, a UAV); false when nothing was written
	bool					Render( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* scene, nvrhi::ITexture* depth,
									nvrhi::ITexture* normalRoughness, nvrhi::ITexture* output, uint32_t frame );

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless );
	bool					InitPipelines( nvrhi::IBindingLayout* bindless );

	nvrhi::IDevice*			device = nullptr;
	CommonRenderPasses*		commonPasses = nullptr;
	BindingCache*			bindingCache = nullptr;

	ComputeShader			trace;
	ComputeShader			filter;
	bool					pipelinesFailed = false;
	nvrhi::IBindingLayout*	pipelineBindless = nullptr;	// the bindless layout the trace pipeline was made with

	nvrhi::BufferHandle		constantBuffer;

	nvrhi::TextureHandle	occlusion;		// the traced occlusion before the filter
	int						targetWidth = 0;
	int						targetHeight = 0;
};

#endif
