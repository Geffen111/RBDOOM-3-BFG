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

Optional NVIDIA DLSS in place of the engine's TAA resolve: DLAA at native resolution, or
super resolution from a lower render resolution up to the window size.

DLSS Ray Reconstruction (DLSS-RR) is the same pass with a denoiser in front: it takes the noisy
ray traced image plus guide buffers (normals, roughness, diffuse and specular albedo) and replaces
super resolution while it is on, in the same quality modes.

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
	int					mode = 0;					// DLSSMode
	int					preset = 0;					// 0 = DLSS default, otherwise NVSDK_NGX_DLSS_Hint_Render_Preset value

	// Ray Reconstruction instead of super resolution. The guides are at render resolution.
	bool				rayReconstruction = false;
	nvrhi::ITexture*	normalRoughness = nullptr;	// world space normal in xyz, linear roughness in w
	nvrhi::ITexture*	diffuseAlbedo = nullptr;
	nvrhi::ITexture*	specularAlbedo = nullptr;
	int					rrPreset = 0;				// 0 = default, otherwise NVSDK_NGX_RayReconstruction_Hint_Render_Preset value
	// fork: optional, for reprojecting reflections: world distance from each pixel's surface to its
	// reflection ray's hit (R32F, render size), with the unjittered world to view and view to clip
	// matrices (OpenGL column major arrays, which is the row major row vector layout NGX takes)
	nvrhi::ITexture*	specularHitDistance = nullptr;
	const float*		worldToView = nullptr;
	const float*		viewToClip = nullptr;
	float				frameTimeMs = 0.0f;
};

// r_dlssMode values
enum DLSSMode
{
	DLSS_MODE_DLAA = 0,						// native resolution, anti-aliasing only
	DLSS_MODE_QUALITY,
	DLSS_MODE_BALANCED,
	DLSS_MODE_PERFORMANCE,
	DLSS_MODE_ULTRA_PERFORMANCE,
	DLSS_MODE_COUNT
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

	// drops the size dependent DLSS feature; the next Render() creates it again
	void				ReleaseFeature();

	bool				IsAvailable() const;
	const char*			GetStatus() const;

	// DLSS Ray Reconstruction: nvngx_dlssd.dll next to the exe and a driver that supports it
	bool				IsRayReconstructionAvailable() const;
	const char*			GetRayReconstructionStatus() const;

	static const char*	GetModeName( int mode );

	// the render size NVIDIA recommends for this output size and mode (DLAA: the output size).
	// Asks NGX, which shares state with Render(), so only call it while no frame is being recorded.
	// Returns false and leaves the output size if DLSS is unavailable.
	bool				GetOptimalRenderSize( int mode, int outputWidth, int outputHeight, int& renderWidth, int& renderHeight, bool rayReconstruction = false );

	// records DLSS into commandList; returns false (and records nothing) if DLSS could not run,
	// in which case the caller falls back to TAA for this frame
	bool				Render( nvrhi::ICommandList* commandList, const DLSSRenderParams& params );

private:
	struct Impl;
	Impl*				impl;
};

#endif
