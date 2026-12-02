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

/*
fork: NVIDIA Reflex and DLSS Frame Generation through NVIDIA Streamline (see renderer/Streamline.h).

This is the only file that includes Streamline's headers, from the user's own SDK (STREAMLINE_SDK_PATH).
Nothing links against Streamline: sl.interposer.dll is loaded at run time from the executable's
folder, only when r_reflex or r_frameGen asks for it and only when its NVIDIA signature checks out,
and every Streamline function is looked up from it. Streamline runs in its "manual hooking" mode:
the engine creates its own D3D12 device and gives Streamline the device (for queue creation) and
the DXGI factory (for the swap chain) to wrap.
*/

#include "precompiled.h"
#pragma hdrstop

#include "renderer/Streamline.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <nvrhi/nvrhi.h>

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss_g.h>
#include <sl_reflex.h>
#include <sl_pcl.h>

extern idCVar r_reflex;
extern idCVar r_frameGen;

idCVar r_slLog( "r_slLog", "0", CVAR_RENDERER | CVAR_INIT | CVAR_INTEGER, "Streamline: 0 = warnings and errors in the console, 1 = also its info messages, 2 = verbose, 3 = verbose plus Streamline's own console window", 0, 3 );
idCVar r_reflexFrameLimit( "r_reflexFrameLimit", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "Reflex frame rate cap in rendered frames per second (0 = none); the driver paces to it", 0, 1000 );

// in win_streamline_security.cpp, which compiles Streamline's signature check without the engine's headers
bool SL_VerifySignature( const wchar_t* path );

namespace
{

// the Streamline API, looked up from sl.interposer.dll
PFun_slInit*					pInit;
PFun_slShutdown*				pShutdown;
PFun_slIsFeatureSupported*		pIsFeatureSupported;
PFun_slSetFeatureLoaded*		pSetFeatureLoaded;
PFun_slSetTagForFrame*			pSetTagForFrame;
PFun_slSetConstants*			pSetConstants;
PFun_slGetFeatureFunction*		pGetFeatureFunction;
PFun_slGetNewFrameToken*		pGetNewFrameToken;
PFun_slSetD3DDevice*			pSetD3DDevice;
PFun_slUpgradeInterface*		pUpgradeInterface;
PFun_slGetNativeInterface*		pGetNativeInterface;

PFun_slReflexSleep*				pReflexSleep;
PFun_slReflexSetOptions*		pReflexSetOptions;
PFun_slReflexGetState*			pReflexGetState;
PFun_slPCLSetMarker*			pPCLSetMarker;
PFun_slPCLGetState*				pPCLGetState;
PFun_slDLSSGSetOptions*			pDLSSGSetOptions;
PFun_slDLSSGGetState*			pDLSSGGetState;

HMODULE		slModule = NULL;
bool		slActive = false;
bool		dlssgRequested = false;		// the DLSS-G plugin was asked for at slInit
bool		dlssgLoaded = false;		// ... and is supported on this device, so the swap chain goes through it
bool		reflexSupported = false;
bool		pclSupported = false;
uint32_t	pclMessage = 0;

// frame tracking, see Streamline.h
uint32_t	simFrame = 0;
uint32_t	lastSimEnded = 0;
uint32_t	renderFrame = 0;
uint32_t	presentFrame = 0;
uint32_t	taggedFrame = ~0u;
bool		presentHasInputs = false;
uint32_t	lastPresentStart = ~0u;

// what Streamline currently has
int			reflexModeSet = -1;
int			reflexLimitSet = -1;
int			frameGenSet = -1;			// frames shown per rendered frame, 1 = off
int			frameGenMax = 1;
int			frameGenSuspend = 0;		// presents to keep frame generation off for (resize, mode switch, screenshot)
uint32_t	dlssgStatus = 0;
uint32_t	presentedSum = 0;			// frames DLSS-G reports shown, over the last presentedCount presents
uint32_t	presentedCount = 0;
float		presentedAverage = 0.0f;

const sl::ViewportHandle mainViewport( 0 );

// Streamline logs from its own threads: keep the messages for the main thread
std::mutex					logMutex;
std::vector<std::string>	logQueue;
std::map<std::string, int>	logRepeats;		// a message repeated every frame is shown a few times only

void SL_LogCallback( sl::LogType type, const char* msg )
{
	if( type == sl::LogType::eInfo && r_slLog.GetInteger() < 1 )
	{
		return;
	}
	std::lock_guard<std::mutex> lock( logMutex );

	// Streamline's lines start with a time stamp; the rest says whether it was seen before
	std::string text( msg );
	const size_t stamp = text.find( "us]" );
	int& seen = logRepeats[ ( stamp != std::string::npos ) ? text.substr( stamp + 3 ) : text ];
	if( ++seen > 3 )
	{
		return;
	}
	if( logQueue.size() < 256 )
	{
		std::string line = ( type == sl::LogType::eError ) ? "Streamline error: " : ( type == sl::LogType::eWarn ) ? "Streamline warning: " : "Streamline: ";
		line += msg;
		logQueue.push_back( line );
	}
}

void FlushLog()
{
	std::vector<std::string> lines;
	{
		std::lock_guard<std::mutex> lock( logMutex );
		lines.swap( logQueue );
	}
	for( const std::string& line : lines )
	{
		idStr text( line.c_str() );
		text.StripTrailingWhitespace();
		common->Printf( "%s\n", text.c_str() );
	}
}

const char* ResultName( sl::Result result )
{
	switch( result )
	{
		case sl::Result::eOk:
			return "ok";
		case sl::Result::eErrorDriverOutOfDate:
			return "the driver is too old";
		case sl::Result::eErrorOSOutOfDate:
			return "Windows is too old or hardware GPU scheduling is off";
		case sl::Result::eErrorNoSupportedAdapterFound:
			return "no supported GPU";
		case sl::Result::eErrorAdapterNotSupported:
			return "this GPU does not support it";
		case sl::Result::eErrorFeatureMissing:
			return "the plugin is missing";
		case sl::Result::eErrorFeatureNotSupported:
			return "not supported";
		case sl::Result::eErrorOSDisabledHWS:
			return "hardware-accelerated GPU scheduling is off in Windows";
		default:
			return "failed";
	}
}

template<typename T>
bool GetCoreFunction( T*& function, const char* name )
{
	function = reinterpret_cast<T*>( GetProcAddress( slModule, name ) );
	if( function == nullptr )
	{
		common->Warning( "Streamline: sl.interposer.dll has no %s", name );
		return false;
	}
	return true;
}

template<typename T>
void GetFeatureFunction( T*& function, sl::Feature feature, const char* name )
{
	void* address = nullptr;
	function = ( pGetFeatureFunction( feature, name, address ) == sl::Result::eOk ) ? reinterpret_cast<T*>( address ) : nullptr;
}

sl::FrameToken* Token( uint32_t index )
{
	sl::FrameToken* token = nullptr;
	pGetNewFrameToken( token, &index );
	return token;
}

void Marker( sl::PCLMarker marker, uint32_t index )
{
	if( pclSupported && pPCLSetMarker )
	{
		sl::FrameToken* token = Token( index );
		if( token )
		{
			pPCLSetMarker( marker, *token );
		}
	}
}

// frame generation needs Reflex on
int WantedReflexMode()
{
	const int mode = idMath::ClampInt( 0, 2, r_reflex.GetInteger() );
	return ( dlssgLoaded && r_frameGen.GetInteger() >= 2 && mode == 0 ) ? 1 : mode;
}

void UpdateReflexOptions()
{
	if( !reflexSupported || pReflexSetOptions == nullptr )
	{
		return;
	}
	const int mode = WantedReflexMode();
	const int limit = r_reflexFrameLimit.GetInteger();
	if( mode == reflexModeSet && limit == reflexLimitSet )
	{
		return;
	}

	sl::ReflexOptions options = {};
	options.mode = ( mode == 2 ) ? sl::ReflexMode::eLowLatencyWithBoost : ( mode == 1 ) ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
	options.frameLimitUs = ( limit > 0 ) ? uint32_t( 1000000 / limit ) : 0;
	const sl::Result result = pReflexSetOptions( options );
	if( result == sl::Result::eOk )
	{
		common->Printf( "Reflex: %s%s\n", ( mode == 2 ) ? "on + boost" : ( mode == 1 ) ? "on" : "off", ( mode != r_reflex.GetInteger() ) ? " (frame generation needs it)" : "" );
	}
	else
	{
		common->Warning( "Reflex: setting the mode failed (%s)", ResultName( result ) );
	}
	reflexModeSet = mode;
	reflexLimitSet = limit;
}

void SetFrameGen( int multiplier )
{
	if( !dlssgLoaded || pDLSSGSetOptions == nullptr || multiplier == frameGenSet )
	{
		return;
	}

	sl::DLSSGOptions options = {};
	options.mode = ( multiplier > 1 ) ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
	options.numFramesToGenerate = uint32_t( Max( multiplier - 1, 1 ) );
	// in and out of menus without reallocating
	options.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
	const sl::Result result = pDLSSGSetOptions( mainViewport, options );
	if( result != sl::Result::eOk )
	{
		common->Warning( "DLSS Frame Generation: setting the mode failed (%s)", ResultName( result ) );
	}
	frameGenSet = multiplier;
}

void ResetState()
{
	slActive = false;
	dlssgRequested = false;
	dlssgLoaded = false;
	reflexSupported = false;
	pclSupported = false;
	pclMessage = 0;
	reflexModeSet = -1;
	reflexLimitSet = -1;
	frameGenSet = -1;
	frameGenMax = 1;
	frameGenSuspend = 0;
	dlssgStatus = 0;
	presentedSum = 0;
	presentedCount = 0;
	presentedAverage = 0.0f;
	taggedFrame = ~0u;
	presentHasInputs = false;
	lastPresentStart = ~0u;
	pReflexSleep = nullptr;
	pReflexSetOptions = nullptr;
	pReflexGetState = nullptr;
	pPCLSetMarker = nullptr;
	pPCLGetState = nullptr;
	pDLSSGSetOptions = nullptr;
	pDLSSGGetState = nullptr;
}

void CopyMatrix( sl::float4x4& out, const float in[16] )
{
	for( int r = 0; r < 4; r++ )
	{
		out[r] = sl::float4( in[r * 4 + 0], in[r * 4 + 1], in[r * 4 + 2], in[r * 4 + 3] );
	}
}

bool InvertMatrix( sl::float4x4& out, const sl::float4x4& in )
{
	// idMat4 has the same row-major float layout
	idMat4 m;
	memcpy( m.ToFloatPtr(), &in[0].x, sizeof( float ) * 16 );
	if( !m.InverseSelf() )
	{
		return false;
	}
	memcpy( &out[0].x, m.ToFloatPtr(), sizeof( float ) * 16 );
	return true;
}

ID3D12Resource* NativeResource( nvrhi::ITexture* texture )
{
	return static_cast<ID3D12Resource*>( texture->getNativeObject( nvrhi::ObjectTypes::D3D12_Resource ).pointer );
}

} // namespace

/*
====================
SL_Init

Loads Streamline before the D3D12 device and swap chain are created, when Reflex or frame
generation is wanted. Without the DLLs, or with DLLs NVIDIA did not sign, both stay off.
====================
*/
bool SL_Init()
{
	if( slActive )
	{
		return true;
	}
	ResetState();

	if( r_reflex.GetInteger() <= 0 && r_frameGen.GetInteger() <= 0 )
	{
		return false;
	}

	// the DLLs next to the executable, by full path
	idStr exeFolder = Sys_EXEPath();
	exeFolder.StripFilename();
	wchar_t folder[MAX_PATH];
	MultiByteToWideChar( CP_UTF8, 0, exeFolder.c_str(), -1, folder, MAX_PATH );
	std::wstring interposer = std::wstring( folder ) + L"\\sl.interposer.dll";

	if( GetFileAttributesW( interposer.c_str() ) == INVALID_FILE_ATTRIBUTES )
	{
		common->Printf( "Streamline: no sl.interposer.dll next to the executable, so Reflex and frame generation are off\n" );
		return false;
	}
	if( !SL_VerifySignature( interposer.c_str() ) )
	{
		common->Warning( "Streamline: sl.interposer.dll is not signed by NVIDIA, so it is not loaded; Reflex and frame generation are off" );
		return false;
	}

	if( slModule == NULL )
	{
		slModule = LoadLibraryW( interposer.c_str() );
	}
	if( slModule == NULL )
	{
		common->Warning( "Streamline: could not load sl.interposer.dll" );
		return false;
	}

	if( !GetCoreFunction( pInit, "slInit" ) || !GetCoreFunction( pShutdown, "slShutdown" ) ||
			!GetCoreFunction( pIsFeatureSupported, "slIsFeatureSupported" ) || !GetCoreFunction( pSetFeatureLoaded, "slSetFeatureLoaded" ) ||
			!GetCoreFunction( pSetTagForFrame, "slSetTagForFrame" ) || !GetCoreFunction( pSetConstants, "slSetConstants" ) ||
			!GetCoreFunction( pGetFeatureFunction, "slGetFeatureFunction" ) || !GetCoreFunction( pGetNewFrameToken, "slGetNewFrameToken" ) ||
			!GetCoreFunction( pSetD3DDevice, "slSetD3DDevice" ) || !GetCoreFunction( pUpgradeInterface, "slUpgradeInterface" ) ||
			!GetCoreFunction( pGetNativeInterface, "slGetNativeInterface" ) )
	{
		return false;
	}

	dlssgRequested = r_frameGen.GetInteger() >= 2;

	sl::Feature features[3] = { sl::kFeatureReflex, sl::kFeaturePCL, sl::kFeatureDLSS_G };
	const wchar_t* pluginPaths[1] = { folder };

	sl::Preferences pref = {};
	pref.showConsole = r_slLog.GetInteger() >= 3;
	pref.logLevel = ( r_slLog.GetInteger() >= 2 ) ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
	pref.pathsToPlugins = pluginPaths;
	pref.numPathsToPlugins = 1;
	pref.pathToLogsAndData = nullptr;
	pref.logMessageCallback = SL_LogCallback;
	// no over the air updates: only the DLLs that were put next to the executable are used
	pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
	pref.featuresToLoad = features;
	pref.numFeaturesToLoad = dlssgRequested ? 3 : 2;
	pref.engine = sl::EngineType::eCustom;
	pref.engineVersion = "RBDOOM-3-BFG";
	pref.projectId = "8f6d0c53-7d1a-4c2e-9a43-3b5c4e2f1d70";
	pref.renderAPI = sl::RenderAPI::eD3D12;

	const sl::Result result = pInit( pref, sl::kSDKVersion );
	FlushLog();
	if( result != sl::Result::eOk )
	{
		common->Warning( "Streamline: slInit failed (%s), so Reflex and frame generation are off", ResultName( result ) );
		return false;
	}

	slActive = true;
	common->Printf( "Streamline: loaded (Reflex%s)\n", dlssgRequested ? ", DLSS Frame Generation" : "" );
	return true;
}

void SL_Shutdown()
{
	if( !slActive )
	{
		return;
	}
	pShutdown();
	FlushLog();
	ResetState();
	// sl.interposer.dll stays loaded: the proxies it made may still be released after this
}

bool SL_IsActive()
{
	return slActive;
}

bool SL_FrameGenLoaded()
{
	return slActive && dlssgLoaded;
}

bool SL_FrameGenRequested()
{
	return slActive && dlssgRequested;
}

bool SL_UpgradeInterface( void** iface )
{
	return slActive && pUpgradeInterface( iface ) == sl::Result::eOk;
}

bool SL_GetNativeInterface( void* proxy, void** native )
{
	return slActive && pGetNativeInterface( proxy, native ) == sl::Result::eOk;
}

/*
====================
SL_SetDevice

The device the features run on. Checks what this GPU supports; frame generation must be decided
here, before the swap chain is created.
====================
*/
void SL_SetDevice( ID3D12Device* device )
{
	if( !slActive )
	{
		return;
	}

	sl::Result result = pSetD3DDevice( device );
	if( result != sl::Result::eOk )
	{
		common->Warning( "Streamline: slSetD3DDevice failed (%s)", ResultName( result ) );
	}

	LUID luid = device->GetAdapterLuid();
	sl::AdapterInfo adapter = {};
	adapter.deviceLUID = reinterpret_cast<uint8_t*>( &luid );
	adapter.deviceLUIDSizeInBytes = sizeof( LUID );

	result = pIsFeatureSupported( sl::kFeatureReflex, adapter );
	reflexSupported = ( result == sl::Result::eOk );
	if( !reflexSupported )
	{
		common->Printf( "Reflex: unavailable (%s)\n", ResultName( result ) );
	}
	pclSupported = ( pIsFeatureSupported( sl::kFeaturePCL, adapter ) == sl::Result::eOk );

	if( dlssgRequested )
	{
		result = pIsFeatureSupported( sl::kFeatureDLSS_G, adapter );
		dlssgLoaded = ( result == sl::Result::eOk );
		if( !dlssgLoaded )
		{
			common->Printf( "DLSS Frame Generation: unavailable (%s)\n", ResultName( result ) );
			pSetFeatureLoaded( sl::kFeatureDLSS_G, false );
		}
	}

	if( reflexSupported )
	{
		GetFeatureFunction( pReflexSleep, sl::kFeatureReflex, "slReflexSleep" );
		GetFeatureFunction( pReflexSetOptions, sl::kFeatureReflex, "slReflexSetOptions" );
		GetFeatureFunction( pReflexGetState, sl::kFeatureReflex, "slReflexGetState" );
	}
	if( pclSupported )
	{
		GetFeatureFunction( pPCLSetMarker, sl::kFeaturePCL, "slPCLSetMarker" );
		GetFeatureFunction( pPCLGetState, sl::kFeaturePCL, "slPCLGetState" );
		sl::PCLState state = {};
		if( pPCLGetState && pPCLGetState( state ) == sl::Result::eOk )
		{
			pclMessage = state.statsWindowMessage;
		}
	}
	if( dlssgLoaded )
	{
		GetFeatureFunction( pDLSSGSetOptions, sl::kFeatureDLSS_G, "slDLSSGSetOptions" );
		GetFeatureFunction( pDLSSGGetState, sl::kFeatureDLSS_G, "slDLSSGGetState" );
		dlssgLoaded = ( pDLSSGSetOptions != nullptr && pDLSSGGetState != nullptr );
	}

	// Reflex options must be set at least once, even with Reflex off
	UpdateReflexOptions();
	FlushLog();
}

void SL_BeforeSwapChainChange()
{
	SL_PauseFrameGen( 3 );
}

// a screenshot presents the same game frame again with no simulation in between, which frame
// generation (and the Reflex markers it checks) would take for a broken frame sequence
void SL_PauseFrameGen( int presents )
{
	if( !slActive )
	{
		return;
	}
	SetFrameGen( 1 );
	frameGenSuspend = Max( frameGenSuspend, presents );
}

/*
====================
Frame markers
====================
*/
void SL_SimulationStart()
{
	if( !slActive )
	{
		return;
	}
	FlushLog();
	UpdateReflexOptions();

	simFrame++;
	if( reflexSupported && pReflexSleep )
	{
		sl::FrameToken* token = Token( simFrame );
		if( token )
		{
			pReflexSleep( *token );
		}
	}
	Marker( sl::PCLMarker::eSimulationStart, simFrame );
}

void SL_SimulationEnd()
{
	if( !slActive )
	{
		return;
	}
	Marker( sl::PCLMarker::eSimulationEnd, simFrame );
	lastSimEnded = simFrame;
}

void SL_CommandsTaken( bool smp )
{
	renderFrame = smp ? lastSimEnded : simFrame;
}

void SL_RenderStart()
{
	if( !slActive )
	{
		return;
	}
	Marker( sl::PCLMarker::eRenderSubmitStart, renderFrame );
}

void SL_RenderEnd()
{
	if( !slActive )
	{
		return;
	}
	Marker( sl::PCLMarker::eRenderSubmitEnd, renderFrame );
	presentFrame = renderFrame;
	presentHasInputs = ( taggedFrame == renderFrame );
}

/*
====================
SL_SetViewInputs

The camera and the images frame generation works from, for the frame being rendered. Depth and
motion vectors are reused before the present (the GUI pass clears depth), so Streamline copies
them now; the hudless image is the engine's own copy and stays as it is until the present.
====================
*/
void SL_SetViewInputs( nvrhi::ICommandList* commandList, const slViewInputs_t& in )
{
	if( !slActive || !dlssgLoaded || in.depth == nullptr || in.motionVectors == nullptr || in.hudless == nullptr || in.renderWidth <= 0 || in.renderHeight <= 0 )
	{
		return;
	}

	// once per frame: a screenshot renders the same frame again
	if( taggedFrame == renderFrame )
	{
		return;
	}

	sl::FrameToken* token = Token( renderFrame );
	if( token == nullptr )
	{
		return;
	}

	sl::Constants consts = {};
	CopyMatrix( consts.cameraViewToClip, in.viewToClip );
	InvertMatrix( consts.clipToCameraView, consts.cameraViewToClip );
	CopyMatrix( consts.clipToPrevClip, in.clipToPrevClip );
	InvertMatrix( consts.prevClipToClip, consts.clipToPrevClip );
	consts.jitterOffset = sl::float2( in.jitterX, in.jitterY );
	consts.mvecScale = sl::float2( 1.0f / float( in.renderWidth ), 1.0f / float( in.renderHeight ) );
	consts.cameraPinholeOffset = sl::float2( 0.0f, 0.0f );
	consts.cameraPos = sl::float3( in.cameraPos[0], in.cameraPos[1], in.cameraPos[2] );
	consts.cameraUp = sl::float3( in.cameraUp[0], in.cameraUp[1], in.cameraUp[2] );
	consts.cameraRight = sl::float3( in.cameraRight[0], in.cameraRight[1], in.cameraRight[2] );
	consts.cameraFwd = sl::float3( in.cameraForward[0], in.cameraForward[1], in.cameraForward[2] );
	consts.cameraNear = in.zNear;
	consts.cameraFar = in.zFar;
	consts.cameraFOV = in.fovY;
	consts.cameraAspectRatio = in.aspect;
	consts.depthInverted = sl::Boolean::eFalse;
	consts.cameraMotionIncluded = sl::Boolean::eTrue;
	consts.motionVectors3D = sl::Boolean::eFalse;
	consts.reset = in.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	consts.orthographicProjection = sl::Boolean::eFalse;
	consts.motionVectorsDilated = sl::Boolean::eFalse;
	consts.motionVectorsJittered = sl::Boolean::eFalse;

	if( pSetConstants( consts, *token, mainViewport ) != sl::Result::eOk )
	{
		return;
	}

	// Streamline wants the states the images are in
	commandList->setTextureState( in.depth, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	commandList->setTextureState( in.motionVectors, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	commandList->setTextureState( in.hudless, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource );
	commandList->commitBarriers();

	const uint32_t shaderResource = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	sl::Resource depth( sl::ResourceType::eTex2d, NativeResource( in.depth ), shaderResource );
	sl::Resource motion( sl::ResourceType::eTex2d, NativeResource( in.motionVectors ), shaderResource );
	sl::Resource hudless( sl::ResourceType::eTex2d, NativeResource( in.hudless ), shaderResource );

	sl::Extent renderArea;
	renderArea.left = uint32_t( in.renderX );
	renderArea.top = uint32_t( in.renderY );
	renderArea.width = uint32_t( in.renderWidth );
	renderArea.height = uint32_t( in.renderHeight );

	sl::ResourceTag tags[3] =
	{
		sl::ResourceTag( &depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &renderArea ),
		sl::ResourceTag( &motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &renderArea ),
		sl::ResourceTag( &hudless, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eValidUntilPresent, nullptr ),
	};

	void* nativeCommandList = commandList->getNativeObject( nvrhi::ObjectTypes::D3D12_GraphicsCommandList ).pointer;
	if( pSetTagForFrame( *token, mainViewport, tags, 3, nativeCommandList ) == sl::Result::eOk )
	{
		taggedFrame = renderFrame;
	}

	// Streamline recorded its copies into the command list
	commandList->clearState();
}

/*
====================
SL_PresentStart

Frame generation runs on the present: on for a game frame whose inputs were given, off for
menus, loading screens and anything else without a 3D view.
====================
*/
void SL_PresentStart()
{
	if( !slActive )
	{
		return;
	}

	if( dlssgLoaded )
	{
		int multiplier = 1;
		if( r_frameGen.GetInteger() >= 2 && presentHasInputs && frameGenSuspend == 0 )
		{
			multiplier = Min( r_frameGen.GetInteger(), frameGenMax );
		}
		if( frameGenSuspend > 0 )
		{
			frameGenSuspend--;
		}
		SetFrameGen( multiplier );
	}

	if( presentFrame != lastPresentStart )
	{
		Marker( sl::PCLMarker::ePresentStart, presentFrame );
	}
}

void SL_PresentEnd()
{
	if( !slActive )
	{
		return;
	}

	if( presentFrame != lastPresentStart )
	{
		Marker( sl::PCLMarker::ePresentEnd, presentFrame );
		lastPresentStart = presentFrame;
	}

	if( dlssgLoaded && pDLSSGGetState )
	{
		sl::DLSSGState state = {};
		if( pDLSSGGetState( mainViewport, state, nullptr ) == sl::Result::eOk )
		{
			frameGenMax = Max( 2, int( state.numFramesToGenerateMax ) + 1 );
			presentedSum += state.numFramesActuallyPresented;
			if( ++presentedCount >= 120 )
			{
				presentedAverage = float( presentedSum ) / float( presentedCount );
				presentedSum = 0;
				presentedCount = 0;
			}
			const uint32_t status = uint32_t( state.status );
			if( status != dlssgStatus )
			{
				if( status != 0 )
				{
					common->Warning( "DLSS Frame Generation: status 0x%x (1 resolution too low, 2 Reflex not active, 4 HDR format, 8 camera constants, 16 back buffer index)", status );
				}
				dlssgStatus = status;
			}
		}
	}
}

bool SL_IsPCLatencyPing( unsigned int msg )
{
	return slActive && pclMessage != 0 && msg == pclMessage;
}

void SL_PCLatencyPing()
{
	// the input this ping stands for is read by the next simulated frame
	Marker( sl::PCLMarker::ePCLatencyPing, simFrame + 1 );
}

int SL_FrameGenMultiplier()
{
	return ( slActive && dlssgLoaded && frameGenSet > 1 ) ? frameGenSet : 1;
}

CONSOLE_COMMAND( slStatus, "prints the state of NVIDIA Streamline, Reflex and DLSS Frame Generation", 0 )
{
	if( !slActive )
	{
		common->Printf( "Streamline is not loaded (r_reflex %d, r_frameGen %d at startup)\n", r_reflex.GetInteger(), r_frameGen.GetInteger() );
		return;
	}
	common->Printf( "Streamline: loaded\n" );
	common->Printf( "Reflex: %s, mode set %d (r_reflex %d), frame %u\n", reflexSupported ? "supported" : "unavailable", reflexModeSet, r_reflex.GetInteger(), simFrame );
	if( reflexSupported && pReflexGetState )
	{
		sl::ReflexState state = {};
		if( pReflexGetState( state ) == sl::Result::eOk )
		{
			common->Printf( "Reflex: low latency available %d\n", state.lowLatencyAvailable ? 1 : 0 );
		}
	}
	common->Printf( "PC latency markers: %s\n", pclSupported ? "on" : "unavailable" );
	if( !dlssgRequested )
	{
		common->Printf( "DLSS Frame Generation: not loaded (r_frameGen was off at startup)\n" );
		return;
	}
	common->Printf( "DLSS Frame Generation: %s, set to %dx (r_frameGen %d, up to %dx), status 0x%x, last tagged frame %u, presenting %u\n",
					dlssgLoaded ? "loaded" : "unavailable", SL_FrameGenMultiplier(), r_frameGen.GetInteger(), frameGenMax, dlssgStatus, taggedFrame, presentFrame );
	common->Printf( "DLSS Frame Generation: %.2f frames shown per rendered frame over the last 120\n", presentedAverage );
}
