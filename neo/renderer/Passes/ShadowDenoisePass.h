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

#ifndef RENDERER_PASSES_SHADOWDENOISEPASS
#define RENDERER_PASSES_SHADOWDENOISEPASS

#include <nvrhi/nvrhi.h>
#include <unordered_map>

class BindingCache;
class CommonRenderPasses;
struct viewDef_t;

/*
================================================================================================

ShadowDenoisePass

A denoiser for soft ray traced shadows that needs no NGX and runs on any GPU with inline ray
queries. A light with a radius (r_rtShadowsLightRadius) traces one jittered ray per pixel, which is
noise. Per light, the interaction shader first writes that raw visibility into a screen mask
(_rtShadowMask); this pass then

1. accumulates it over time (builtin/rt/shadow_temporal): the light's history from last frame is
   reprojected with the camera (world position from depth), rejected where the depth there was
   different (disocclusion), and clamped to the spread of the new samples around the pixel, so
   moving shadows do not smear;
2. blurs it with a few a-trous passes that stay on the pixel's surface plane (builtin/rt/shadow_atrous).

The interaction shader then reads the result instead of tracing. Each light needs its own history,
so a few history slots are kept, reused by the lights not drawn for the longest.

================================================================================================
*/

struct ShadowDenoiseConstants
{
	idVec4	viewOrigin;			// xyz, w = zNear
	idVec4	viewForward;
	idVec4	viewRight;			// scaled by tan( fov_x / 2 )
	idVec4	viewUp;				// scaled by tan( fov_y / 2 )
	idVec4	prevOrigin;			// the previous frame's view, w = 1 when the history is valid
	idVec4	prevForward;		// w = previous zNear
	idVec4	prevRight;
	idVec4	prevUp;
	idVec4	renderSize;			// width, height, 1 / width, 1 / height
	idVec4	params;				// x = new sample weight, y = clamp spread, z = a-trous step, w = depth tolerance
};

class ShadowDenoisePass
{
public:
	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// start of a view's lights: false when the pass cannot run (then lights trace directly)
	bool					BeginView( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, nvrhi::ITexture* depth );

	// denoises one light's raw mask; returns the texture to read, nullptr on failure
	nvrhi::ITexture*		Denoise( nvrhi::ICommandList* commandList, int lightKey, nvrhi::ITexture* mask );

	// end of the view: keep its depth and camera for the next frame's reprojection
	void					EndView( nvrhi::ICommandList* commandList );

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	struct HistorySlot
	{
		nvrhi::TextureHandle	texture;
		int						lightKey = -1;
		int						lastFrame = -100;
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc );
	bool					InitPipelines();
	nvrhi::TextureHandle	CreateTarget( const char* name, nvrhi::Format format );

	nvrhi::IDevice*			device = nullptr;
	CommonRenderPasses*		commonPasses = nullptr;
	BindingCache*			bindingCache = nullptr;

	ComputeShader			temporal;
	ComputeShader			atrous;
	bool					pipelinesFailed = false;

	nvrhi::BufferHandle		constantBuffer;

	nvrhi::TextureHandle	targets[2];		// the temporal result, then the a-trous ping-pong
	nvrhi::TextureHandle	prevDepth;		// last frame's scene depth
	idList<HistorySlot>		slots;
	int						textureWidth = 0;
	int						textureHeight = 0;

	// this view
	const viewDef_t*		viewDef = nullptr;
	nvrhi::ITexture*		depth = nullptr;
	int						width = 0;
	int						height = 0;
	int						frame = 0;
	ShadowDenoiseConstants	viewConstants;

	// the previous frame's camera
	bool					prevValid = false;
	int						prevFrame = -100;
	idVec4					prevOrigin;
	idVec4					prevForward;
	idVec4					prevRight;
	idVec4					prevUp;
};

#endif
