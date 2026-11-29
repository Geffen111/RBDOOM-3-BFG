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

#ifndef RENDERER_PASSES_DLSSPASS
#define RENDERER_PASSES_DLSSPASS

#include <nvrhi/nvrhi.h>

/*
================================================================================================

DLSSPass

Optional NVIDIA DLSS (DLAA mode) in place of the engine's TAA resolve.

This header deliberately declares no NVIDIA types. The NGX SDK is not part of this
repository: it is only included by DLSSPass.cpp, and only when the engine is built with
USE_NGX=ON and NGX_SDK_PATH pointing at the user's own copy of the SDK. Without it the
pass compiles to a stub that always reports DLSS as unavailable, so TAA stays in use.

================================================================================================
*/

struct DLSSRenderParams
{
	nvrhi::ITexture*	color = nullptr;			// HDR scene colour, render resolution
	nvrhi::ITexture*	depth = nullptr;			// standard (non-reversed) depth, render resolution
	nvrhi::ITexture*	motionVectors = nullptr;	// RG16F, pixels, current -> previous frame
	nvrhi::ITexture*	output = nullptr;			// HDR, output resolution, UAV capable

	int					renderX = 0;				// view rectangle inside the input textures
	int					renderY = 0;
	int					renderWidth = 0;
	int					renderHeight = 0;
	int					outputWidth = 0;
	int					outputHeight = 0;

	float				jitterX = 0.0f;				// sub-pixel jitter in render pixels, DLSS convention
	float				jitterY = 0.0f;
	bool				reset = false;				// history is invalid (first frame, level load, camera cut)
	int					preset = 0;					// 0 = DLSS default, otherwise NVSDK_NGX_DLSS_Hint_Render_Preset value
};

class DLSSPass
{
public:
	DLSSPass();
	~DLSSPass();

	// true when this build was compiled with USE_NGX
	static bool			IsCompiledIn();

	// initialises NGX on the DX12 device; safe to call once, returns IsAvailable()
	bool				Init( nvrhi::IDevice* device );
	void				Shutdown();

	bool				IsAvailable() const;
	const char*			GetStatus() const;

	// records DLSS into commandList; returns false (and records nothing) if DLSS could not run,
	// in which case the caller falls back to TAA for this frame
	bool				Render( nvrhi::ICommandList* commandList, const DLSSRenderParams& params );

private:
	struct Impl;
	Impl*				impl;
};

#endif
