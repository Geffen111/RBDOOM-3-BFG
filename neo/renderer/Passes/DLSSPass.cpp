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

#include "precompiled.h"
#pragma hdrstop

#include "renderer/RenderCommon.h"
#include "DLSSPass.h"

idCVar r_dlssLog( "r_dlssLog", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_INIT, "write NVIDIA NGX logs to <fs_savepath>/<game>/ngx (takes effect at startup)" );

const char* DLSSPass::GetModeName( int mode )
{
	static const char* names[DLSS_MODE_COUNT] = { "DLAA", "Quality", "Balanced", "Performance", "Ultra Performance" };
	return ( mode >= 0 && mode < DLSS_MODE_COUNT ) ? names[mode] : "unknown";
}

#if defined( USE_NGX )

// The NVIDIA NGX SDK is not part of this repository. This include resolves to the
// user's own copy of the SDK via NGX_SDK_PATH (see neo/CMakeLists.txt, option USE_NGX).
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_dlssd_d3d.h>

// GUID-like project id for NVSDK_NGX_ENGINE_TYPE_CUSTOM, generated once for this fork
static const char* DLSS_PROJECT_ID = "be5cef67-96bf-4fc7-8699-90fc37d8a0cb";

static idStr NGXResultToString( NVSDK_NGX_Result result )
{
	idStr str;
	const wchar_t* wide = GetNGXResultAsString( result );
	if( wide )
	{
		for( ; *wide; wide++ )
		{
			str.Append( ( *wide < 128 ) ? char( *wide ) : '?' );
		}
	}
	return va( "0x%08x %s", ( unsigned int )result, str.c_str() );
}

static NVSDK_NGX_PerfQuality_Value DLSSModeToPerfQuality( int mode )
{
	switch( mode )
	{
		case DLSS_MODE_QUALITY:
			return NVSDK_NGX_PerfQuality_Value_MaxQuality;
		case DLSS_MODE_BALANCED:
			return NVSDK_NGX_PerfQuality_Value_Balanced;
		case DLSS_MODE_PERFORMANCE:
			return NVSDK_NGX_PerfQuality_Value_MaxPerf;
		case DLSS_MODE_ULTRA_PERFORMANCE:
			return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
		default:
			return NVSDK_NGX_PerfQuality_Value_DLAA;
	}
}

struct DLSSPass::Impl
{
	nvrhi::IDevice*			device = nullptr;
	ID3D12Device*			d3dDevice = nullptr;
	NVSDK_NGX_Parameter*	params = nullptr;
	NVSDK_NGX_Handle*		feature = nullptr;

	bool					initAttempted = false;
	bool					ngxInitialised = false;
	bool					available = false;
	idStr					status = "not initialised";

	bool					rrAvailable = false;
	idStr					rrStatus = "not initialised";

	int						featureRenderWidth = 0;
	int						featureRenderHeight = 0;
	int						featureOutputWidth = 0;
	int						featureOutputHeight = 0;
	int						featureMode = -1;
	int						featurePreset = -1;
	bool					featureRR = false;

	// last optimal settings query, so the per-frame call is free
	int						optimalMode = -1;
	bool					optimalRR = false;
	int						optimalOutputWidth = 0;
	int						optimalOutputHeight = 0;
	int						optimalRenderWidth = 0;
	int						optimalRenderHeight = 0;

	void ReleaseFeature()
	{
		if( feature )
		{
			device->waitForIdle();
			NVSDK_NGX_D3D12_ReleaseFeature( feature );
			feature = nullptr;
		}
	}

	void Fail( const char* what, NVSDK_NGX_Result result )
	{
		status = va( "%s failed: %s", what, NGXResultToString( result ).c_str() );
		common->Warning( "DLSS: %s", status.c_str() );
		available = false;
	}
};

bool DLSSPass::IsCompiledIn()
{
	return true;
}

DLSSPass::DLSSPass()
	: impl( new Impl )
{
}

DLSSPass::~DLSSPass()
{
	Shutdown();
	delete impl;
}

bool DLSSPass::Init( nvrhi::IDevice* device )
{
	if( impl->initAttempted )
	{
		return impl->available;
	}
	impl->initAttempted = true;
	impl->device = device;

	if( device->getGraphicsAPI() != nvrhi::GraphicsAPI::D3D12 )
	{
		impl->status = "DLSS is only implemented for DX12 so far (set r_graphicsAPI dx12)";
		common->Printf( "DLSS: %s\n", impl->status.c_str() );
		return false;
	}

	impl->d3dDevice = static_cast<ID3D12Device*>( device->getNativeObject( nvrhi::ObjectTypes::D3D12_Device ).pointer );
	if( !impl->d3dDevice )
	{
		impl->status = "no native D3D12 device";
		return false;
	}

	// NGX keeps logs and its model cache here; keep it inside the save path
	idStr dataPath = fileSystem->RelativePathToOSPath( "ngx", "fs_savepath" );
	fileSystem->CreateOSPath( idStr( dataPath ) + "/ngx.dir" );
	idList<wchar_t> wideDataPath;
	for( int i = 0; i < dataPath.Length(); i++ )
	{
		wideDataPath.Append( ( wchar_t )( unsigned char )dataPath[i] );
	}
	wideDataPath.Append( 0 );

	NVSDK_NGX_FeatureCommonInfo commonInfo = {};
	commonInfo.LoggingInfo.MinimumLoggingLevel = r_dlssLog.GetBool() ? NVSDK_NGX_LOGGING_LEVEL_ON : NVSDK_NGX_LOGGING_LEVEL_OFF;

	NVSDK_NGX_Result result = NVSDK_NGX_D3D12_Init_with_ProjectID( DLSS_PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, ENGINE_VERSION,
							  wideDataPath.Ptr(), impl->d3dDevice, &commonInfo );
	if( NVSDK_NGX_FAILED( result ) )
	{
		impl->Fail( "NGX init", result );
		return false;
	}
	impl->ngxInitialised = true;

	result = NVSDK_NGX_D3D12_GetCapabilityParameters( &impl->params );
	if( NVSDK_NGX_FAILED( result ) || !impl->params )
	{
		impl->Fail( "NGX capability query", result );
		return false;
	}

	int available = 0;
	result = NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSampling_Available, &available );
	if( NVSDK_NGX_FAILED( result ) || !available )
	{
		int needsDriver = 0;
		int initResult = 0;
		NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver );
		NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult );
		impl->status = va( "DLSS not available on this system%s (feature init result %s; is nvngx_dlss.dll next to the exe?)",
						   needsDriver ? ", driver update required" : "", NGXResultToString( ( NVSDK_NGX_Result )initResult ).c_str() );
		common->Warning( "DLSS: %s", impl->status.c_str() );
		return false;
	}

	impl->available = true;
	impl->status = "ready";
	common->Printf( "DLSS: NGX initialised, DLSS available\n" );

	// Ray Reconstruction is a separate feature with its own DLL, nvngx_dlssd.dll
	int rrAvailable = 0;
	result = NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &rrAvailable );
	if( NVSDK_NGX_SUCCEED( result ) && rrAvailable )
	{
		impl->rrAvailable = true;
		impl->rrStatus = "ready";
		common->Printf( "DLSS: Ray Reconstruction available\n" );
	}
	else
	{
		int needsDriver = 0;
		int initResult = 0;
		NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &needsDriver );
		NVSDK_NGX_Parameter_GetI( impl->params, NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &initResult );
		impl->rrStatus = va( "Ray Reconstruction not available%s (feature init result %s; is nvngx_dlssd.dll next to the exe?)",
							 needsDriver ? ", driver update required" : "", NGXResultToString( ( NVSDK_NGX_Result )initResult ).c_str() );
		common->Printf( "DLSS: %s\n", impl->rrStatus.c_str() );
	}
	return true;
}

void DLSSPass::Shutdown()
{
	if( impl->device )
	{
		impl->ReleaseFeature();
	}

	if( impl->params )
	{
		NVSDK_NGX_D3D12_DestroyParameters( impl->params );
		impl->params = nullptr;
	}

	if( impl->ngxInitialised )
	{
		NVSDK_NGX_D3D12_Shutdown1( impl->d3dDevice );
		impl->ngxInitialised = false;
	}

	impl->available = false;
	impl->rrAvailable = false;
	impl->initAttempted = false;
	impl->status = "shut down";
	impl->rrStatus = "shut down";
}

void DLSSPass::ReleaseFeature()
{
	if( impl->device )
	{
		impl->ReleaseFeature();
	}
}

bool DLSSPass::IsAvailable() const
{
	return impl->available;
}

const char* DLSSPass::GetStatus() const
{
	return impl->status.c_str();
}

bool DLSSPass::IsRayReconstructionAvailable() const
{
	return impl->available && impl->rrAvailable;
}

const char* DLSSPass::GetRayReconstructionStatus() const
{
	return impl->available ? impl->rrStatus.c_str() : impl->status.c_str();
}

bool DLSSPass::GetOptimalRenderSize( int mode, int outputWidth, int outputHeight, int& renderWidth, int& renderHeight, bool rayReconstruction )
{
	renderWidth = outputWidth;
	renderHeight = outputHeight;

	if( !impl->available || mode <= DLSS_MODE_DLAA || mode >= DLSS_MODE_COUNT )
	{
		return impl->available;
	}

	rayReconstruction = rayReconstruction && impl->rrAvailable;

	if( impl->optimalMode != mode || impl->optimalRR != rayReconstruction || impl->optimalOutputWidth != outputWidth || impl->optimalOutputHeight != outputHeight )
	{
		unsigned int optimalWidth = 0, optimalHeight = 0, maxWidth = 0, maxHeight = 0, minWidth = 0, minHeight = 0;
		float sharpness = 0.0f;
		NVSDK_NGX_Result result;
		if( rayReconstruction )
		{
			// the sharpness output must be ignored for Ray Reconstruction
			result = NGX_DLSSD_GET_OPTIMAL_SETTINGS( impl->params, outputWidth, outputHeight, DLSSModeToPerfQuality( mode ),
					 &optimalWidth, &optimalHeight, &maxWidth, &maxHeight, &minWidth, &minHeight, &sharpness );
		}
		else
		{
			result = NGX_DLSS_GET_OPTIMAL_SETTINGS( impl->params, outputWidth, outputHeight, DLSSModeToPerfQuality( mode ),
					 &optimalWidth, &optimalHeight, &maxWidth, &maxHeight, &minWidth, &minHeight, &sharpness );
		}

		impl->optimalMode = mode;
		impl->optimalRR = rayReconstruction;
		impl->optimalOutputWidth = outputWidth;
		impl->optimalOutputHeight = outputHeight;

		if( NVSDK_NGX_FAILED( result ) || optimalWidth == 0 || optimalHeight == 0 )
		{
			// the query is the documented way; the published scale factors are the fallback
			static const float scales[DLSS_MODE_COUNT] = { 1.0f, 1.0f / 1.5f, 0.58f, 0.5f, 1.0f / 3.0f };
			impl->optimalRenderWidth = idMath::Ftoi( outputWidth * scales[mode] + 0.5f );
			impl->optimalRenderHeight = idMath::Ftoi( outputHeight * scales[mode] + 0.5f );
			common->Warning( "DLSS: optimal settings query for %s failed (%s), using %dx%d", GetModeName( mode ),
							 NGXResultToString( result ).c_str(), impl->optimalRenderWidth, impl->optimalRenderHeight );
		}
		else
		{
			impl->optimalRenderWidth = optimalWidth;
			impl->optimalRenderHeight = optimalHeight;
			common->Printf( "DLSS%s: %s at %dx%d renders %dx%d (dynamic range %dx%d .. %dx%d)\n", rayReconstruction ? " RR" : "", GetModeName( mode ), outputWidth, outputHeight,
							optimalWidth, optimalHeight, minWidth, minHeight, maxWidth, maxHeight );
		}
	}

	renderWidth = Max( impl->optimalRenderWidth, 32 );
	renderHeight = Max( impl->optimalRenderHeight, 32 );
	return true;
}

static bool TextureCovers( nvrhi::ITexture* texture, int width, int height )
{
	const nvrhi::TextureDesc& desc = texture->getDesc();
	return int( desc.width ) >= width && int( desc.height ) >= height;
}

bool DLSSPass::Render( nvrhi::ICommandList* commandList, const DLSSRenderParams& p )
{
	if( !impl->available )
	{
		return false;
	}

	// DLSS refuses outputs below 32x32; sub-rectangle views (r_screenFraction) are not wired up yet
	if( p.renderWidth < 32 || p.renderHeight < 32 || p.outputWidth < 32 || p.outputHeight < 32 || p.renderX != 0 || p.renderY != 0 )
	{
		return false;
	}

	// DLSS upscales, it does not downscale; and in the frame where the render size changes the
	// view and its render targets can briefly disagree
	if( p.renderWidth > p.outputWidth || p.renderHeight > p.outputHeight ||
			!TextureCovers( p.color, p.renderWidth, p.renderHeight ) || !TextureCovers( p.depth, p.renderWidth, p.renderHeight ) ||
			!TextureCovers( p.motionVectors, p.renderWidth, p.renderHeight ) || !TextureCovers( p.output, p.outputWidth, p.outputHeight ) )
	{
		return false;
	}

	ID3D12GraphicsCommandList* d3dCommandList = static_cast<ID3D12GraphicsCommandList*>( commandList->getNativeObject( nvrhi::ObjectTypes::D3D12_GraphicsCommandList ).pointer );
	if( !d3dCommandList )
	{
		return false;
	}

	const bool rayReconstruction = p.rayReconstruction;
	if( rayReconstruction )
	{
		if( !impl->rrAvailable || !p.normalRoughness || !p.diffuseAlbedo || !p.specularAlbedo ||
				!TextureCovers( p.normalRoughness, p.renderWidth, p.renderHeight ) || !TextureCovers( p.diffuseAlbedo, p.renderWidth, p.renderHeight ) ||
				!TextureCovers( p.specularAlbedo, p.renderWidth, p.renderHeight ) )
		{
			return false;
		}
	}

	bool reset = p.reset;
	const int preset = rayReconstruction ? p.rrPreset : p.preset;

	if( !impl->feature || impl->featureRR != rayReconstruction || impl->featureRenderWidth != p.renderWidth || impl->featureRenderHeight != p.renderHeight ||
			impl->featureOutputWidth != p.outputWidth || impl->featureOutputHeight != p.outputHeight ||
			impl->featureMode != p.mode || impl->featurePreset != preset )
	{
		impl->ReleaseFeature();

		// colour is linear HDR (before tonemapping), motion vectors are at render resolution and
		// computed from unjittered matrices, depth is standard 0 = near .. 1 = far
		NVSDK_NGX_Result result;
		if( rayReconstruction )
		{
			// the preset hint is per quality mode, so set them all
			const unsigned int rrPreset = ( unsigned int )Max( preset, 0 );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA, rrPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality, rrPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced, rrPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance, rrPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance, rrPreset );

			NVSDK_NGX_DLSSD_Create_Params createParams = {};
			createParams.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
			createParams.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;	// roughness in normals.w
			createParams.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
			createParams.InWidth = p.renderWidth;
			createParams.InHeight = p.renderHeight;
			createParams.InTargetWidth = p.outputWidth;
			createParams.InTargetHeight = p.outputHeight;
			createParams.InPerfQualityValue = DLSSModeToPerfQuality( p.mode );
			// Ray Reconstruction has no exposure handling, so no auto exposure flag
			createParams.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
			createParams.InEnableOutputSubrects = false;

			result = NGX_D3D12_CREATE_DLSSD_EXT( d3dCommandList, 1, 1, &impl->feature, impl->params, &createParams );
		}
		else
		{
			// DLSS picks the preset hint that matches the quality mode, so set them all
			const unsigned int srPreset = ( unsigned int )Max( preset, 0 );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, srPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, srPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, srPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, srPreset );
			NVSDK_NGX_Parameter_SetUI( impl->params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, srPreset );

			NVSDK_NGX_DLSS_Create_Params createParams = {};
			createParams.Feature.InWidth = p.renderWidth;
			createParams.Feature.InHeight = p.renderHeight;
			createParams.Feature.InTargetWidth = p.outputWidth;
			createParams.Feature.InTargetHeight = p.outputHeight;
			createParams.Feature.InPerfQualityValue = DLSSModeToPerfQuality( p.mode );
			createParams.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
			createParams.InEnableOutputSubrects = false;

			result = NGX_D3D12_CREATE_DLSS_EXT( d3dCommandList, 1, 1, &impl->feature, impl->params, &createParams );
		}

		// NGX records its own state on the native command list
		commandList->clearState();

		if( NVSDK_NGX_FAILED( result ) )
		{
			impl->feature = nullptr;
			if( rayReconstruction )
			{
				// keep DLSS SR usable: only Ray Reconstruction is switched off
				impl->rrStatus = va( "Ray Reconstruction feature creation failed: %s", NGXResultToString( result ).c_str() );
				common->Warning( "DLSS: %s", impl->rrStatus.c_str() );
				impl->rrAvailable = false;
			}
			else
			{
				impl->Fail( "DLSS feature creation", result );
			}
			return false;
		}

		impl->featureRR = rayReconstruction;
		impl->featureRenderWidth = p.renderWidth;
		impl->featureRenderHeight = p.renderHeight;
		impl->featureOutputWidth = p.outputWidth;
		impl->featureOutputHeight = p.outputHeight;
		impl->featureMode = p.mode;
		impl->featurePreset = preset;
		reset = true;

		common->Printf( "DLSS: created %s%s feature %dx%d -> %dx%d, preset %d\n", rayReconstruction ? "Ray Reconstruction " : "", GetModeName( p.mode ),
						p.renderWidth, p.renderHeight, p.outputWidth, p.outputHeight, preset );
	}

	// DLSS expects its inputs readable by a compute shader and the output in UAV state,
	// and it puts them back into those states when it is done
	commandList->setTextureState( p.color, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	commandList->setTextureState( p.depth, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	commandList->setTextureState( p.motionVectors, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	if( rayReconstruction )
	{
		commandList->setTextureState( p.normalRoughness, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
		commandList->setTextureState( p.diffuseAlbedo, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
		commandList->setTextureState( p.specularAlbedo, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
		if( p.specularHitDistance )
		{
			commandList->setTextureState( p.specularHitDistance, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
		}
	}
	commandList->setTextureState( p.output, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess );
	commandList->commitBarriers();

	auto native = []( nvrhi::ITexture * texture )
	{
		return static_cast<ID3D12Resource*>( texture->getNativeObject( nvrhi::ObjectTypes::D3D12_Resource ).pointer );
	};

	NVSDK_NGX_Result result;
	if( rayReconstruction )
	{
		NVSDK_NGX_D3D12_DLSSD_Eval_Params evalParams = {};
		evalParams.pInColor = native( p.color );
		evalParams.pInOutput = native( p.output );
		evalParams.pInDepth = native( p.depth );
		evalParams.pInMotionVectors = native( p.motionVectors );
		evalParams.pInNormals = native( p.normalRoughness );
		evalParams.pInRoughness = native( p.normalRoughness );
		evalParams.pInDiffuseAlbedo = native( p.diffuseAlbedo );
		evalParams.pInSpecularAlbedo = native( p.specularAlbedo );
		if( p.specularHitDistance && p.worldToView && p.viewToClip )
		{
			evalParams.pInSpecularHitDistance = native( p.specularHitDistance );
			evalParams.pInWorldToViewMatrix = const_cast<float*>( p.worldToView );
			evalParams.pInViewToClipMatrix = const_cast<float*>( p.viewToClip );
		}
		evalParams.InJitterOffsetX = p.jitterX;
		evalParams.InJitterOffsetY = p.jitterY;
		evalParams.InRenderSubrectDimensions.Width = p.renderWidth;
		evalParams.InRenderSubrectDimensions.Height = p.renderHeight;
		evalParams.InReset = reset ? 1 : 0;
		evalParams.InMVScaleX = 1.0f;
		evalParams.InMVScaleY = 1.0f;
		evalParams.InFrameTimeDeltaInMsec = p.frameTimeMs;

		result = NGX_D3D12_EVALUATE_DLSSD_EXT( d3dCommandList, impl->feature, impl->params, &evalParams );
	}
	else
	{
		NVSDK_NGX_D3D12_DLSS_Eval_Params evalParams = {};
		evalParams.Feature.pInColor = native( p.color );
		evalParams.Feature.pInOutput = native( p.output );
		evalParams.pInDepth = native( p.depth );
		evalParams.pInMotionVectors = native( p.motionVectors );
		evalParams.InJitterOffsetX = p.jitterX;
		evalParams.InJitterOffsetY = p.jitterY;
		evalParams.InRenderSubrectDimensions.Width = p.renderWidth;
		evalParams.InRenderSubrectDimensions.Height = p.renderHeight;
		evalParams.InReset = reset ? 1 : 0;
		evalParams.InMVScaleX = 1.0f;
		evalParams.InMVScaleY = 1.0f;

		result = NGX_D3D12_EVALUATE_DLSS_EXT( d3dCommandList, impl->feature, impl->params, &evalParams );
	}

	commandList->clearState();

	if( NVSDK_NGX_FAILED( result ) )
	{
		if( rayReconstruction )
		{
			impl->rrStatus = va( "Ray Reconstruction evaluate failed: %s", NGXResultToString( result ).c_str() );
			common->Warning( "DLSS: %s", impl->rrStatus.c_str() );
			impl->rrAvailable = false;
		}
		else
		{
			impl->Fail( "DLSS evaluate", result );
		}
		impl->ReleaseFeature();
		return false;
	}

	return true;
}

#else // !USE_NGX

struct DLSSPass::Impl
{
};

bool DLSSPass::IsCompiledIn()
{
	return false;
}

DLSSPass::DLSSPass()
	: impl( nullptr )
{
}

DLSSPass::~DLSSPass()
{
}

bool DLSSPass::Init( nvrhi::IDevice* device )
{
	return false;
}

void DLSSPass::Shutdown()
{
}

void DLSSPass::ReleaseFeature()
{
}

bool DLSSPass::IsAvailable() const
{
	return false;
}

const char* DLSSPass::GetStatus() const
{
	return "this build was compiled without DLSS (configure CMake with -DUSE_NGX=ON -DNGX_SDK_PATH=<your DLSS SDK>)";
}

bool DLSSPass::IsRayReconstructionAvailable() const
{
	return false;
}

const char* DLSSPass::GetRayReconstructionStatus() const
{
	return GetStatus();
}

bool DLSSPass::GetOptimalRenderSize( int mode, int outputWidth, int outputHeight, int& renderWidth, int& renderHeight, bool rayReconstruction )
{
	renderWidth = outputWidth;
	renderHeight = outputHeight;
	return false;
}

bool DLSSPass::Render( nvrhi::ICommandList* commandList, const DLSSRenderParams& params )
{
	return false;
}

#endif // USE_NGX
