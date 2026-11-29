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
#include "VolumetricFogPass.h"
#include "CommonPasses.h"

idCVar r_volumetricFog( "r_volumetricFog", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "lit volumetric fog: shadowed light shafts and haze from every light" );
idCVar r_volumetricFogDensity( "r_volumetricFogDensity", "0.05", CVAR_RENDERER | CVAR_FLOAT | CVAR_ARCHIVE, "fog extinction per 1000 game units (about 25 m)", 0.0f, 100.0f );
idCVar r_volumetricFogIntensity( "r_volumetricFogIntensity", "1.0", CVAR_RENDERER | CVAR_FLOAT | CVAR_ARCHIVE, "scales the light the fog scatters towards the camera", 0.0f, 100.0f );
idCVar r_volumetricFogAnisotropy( "r_volumetricFogAnisotropy", "0.3", CVAR_RENDERER | CVAR_FLOAT | CVAR_ARCHIVE, "Henyey-Greenstein g: 0 scatters evenly, towards 1 the fog brightens looking into a light", -0.9f, 0.9f );
idCVar r_volumetricFogFar( "r_volumetricFogFar", "4096", CVAR_RENDERER | CVAR_FLOAT, "distance the fog volume reaches; past it the fog stays as it is at its far end", 256.0f, 65536.0f );
idCVar r_volumetricFogTileSize( "r_volumetricFogTileSize", "16", CVAR_RENDERER | CVAR_INTEGER, "froxel width and height in render pixels", 4, 64 );
idCVar r_volumetricFogSlices( "r_volumetricFogSlices", "64", CVAR_RENDERER | CVAR_INTEGER, "froxel depth slices", 16, 256 );
idCVar r_volumetricFogTemporal( "r_volumetricFogTemporal", "0.9", CVAR_RENDERER | CVAR_FLOAT, "weight of last frame's fog volume, which hides the noise of the per frame sample positions", 0.0f, 0.98f );
idCVar r_volumetricFogDebug( "r_volumetricFogDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = show only the fog's in-scattered light, 2 = only its transmittance", 0, 2 );
idCVar r_volumetricFogShadows( "r_volumetricFogShadows", "1", CVAR_RENDERER | CVAR_BOOL, "shadow the fog with the lights' shadow maps, and ray traced shadows when they are on" );

static const float VOLUME_NEAR = 8.0f;					// game units; the first slice ends a little further out
static const float HISTORY_CUT_DISTANCE = 512.0f;		// a camera jump at least this far drops the history

VolumetricFogPass::VolumetricFogPass()
	: device( nullptr )
	, commonPasses( nullptr )
	, bindingCache( nullptr )
	, injectRTFailed( false )
	, volumeWidth( 0 )
	, volumeHeight( 0 )
	, volumeDepth( 0 )
	, tileSize( 16 )
	, historyIndex( 0 )
	, volumeNear( VOLUME_NEAR )
	, volumeFar( 4096.0f )
	, historyValid( false )
	, lastFrame( 0 )
	, numDispatchedLights( 0 )
	, initialized( false )
{
	memset( &constants, 0, sizeof( constants ) );
}

bool VolumetricFogPass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "VolumetricFogPass: no compute shader %s", name );
		return false;
	}

	cs.bindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { cs.bindingLayout };
	pipelineDesc.CS = cs.shader;
	cs.pipeline = device->createComputePipeline( pipelineDesc );

	return cs.pipeline != nullptr;
}

void VolumetricFogPass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	nvrhi::BufferDesc constantBufferDesc;
	constantBufferDesc.byteSize = sizeof( VolumetricFogConstants );
	constantBufferDesc.debugName = "VolumetricFogConstants";
	constantBufferDesc.isConstantBuffer = true;
	constantBufferDesc.isVolatile = true;
	constantBufferDesc.maxVersions = 1024;		// one write per light stage and frame, plus two
	constantBuffer = device->createBuffer( constantBufferDesc );

	nvrhi::BindingLayoutDesc injectLayout;
	injectLayout.visibility = nvrhi::ShaderType::Compute;
	injectLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Sampler( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc integrateLayout;
	integrateLayout.visibility = nvrhi::ShaderType::Compute;
	integrateLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 1 )
	};

	nvrhi::BindingLayoutDesc applyLayout;
	applyLayout.visibility = nvrhi::ShaderType::Compute;
	applyLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	initialized = CreateShader( inject, "builtin/fog/volumetric_inject", injectLayout ) &&
				  CreateShader( integrate, "builtin/fog/volumetric_integrate", integrateLayout ) &&
				  CreateShader( apply, "builtin/fog/volumetric_apply", applyLayout );

	if( !initialized )
	{
		common->Warning( "VolumetricFogPass: disabled, its shaders did not load" );
	}
}

void VolumetricFogPass::CreateVolumes( int width, int height, int depth )
{
	nvrhi::TextureDesc desc;
	desc.width = width;
	desc.height = height;
	desc.depth = depth;
	desc.dimension = nvrhi::TextureDimension::Texture3D;
	desc.format = nvrhi::Format::RGBA16_FLOAT;
	desc.isUAV = true;
	desc.initialState = nvrhi::ResourceStates::ShaderResource;
	desc.keepInitialState = true;

	desc.debugName = "VolumetricFogScattering";
	scatteringVolume = device->createTexture( desc );

	desc.debugName = "VolumetricFogHistory0";
	historyVolumes[0] = device->createTexture( desc );

	desc.debugName = "VolumetricFogHistory1";
	historyVolumes[1] = device->createTexture( desc );

	desc.debugName = "VolumetricFogIntegrated";
	integratedVolume = device->createTexture( desc );

	volumeWidth = width;
	volumeHeight = height;
	volumeDepth = depth;
	historyValid = false;
}

float VolumetricFogPass::DistanceToSlice( float distance ) const
{
	// the inverse of VolumetricSliceDistance in volumetric_common.inc.hlsl
	return idMath::Log( Max( distance, volumeNear ) / volumeNear ) / idMath::Log( volumeFar / volumeNear ) * volumeDepth;
}

bool VolumetricFogPass::BeginView( nvrhi::ICommandList* commandList, const viewDef_t* viewDef )
{
	numDispatchedLights = 0;

	if( !initialized )
	{
		return false;
	}

	const int renderWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int renderHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if( renderWidth <= 0 || renderHeight <= 0 )
	{
		return false;
	}

	tileSize = idMath::ClampInt( 4, 64, r_volumetricFogTileSize.GetInteger() );
	const int width = ( renderWidth + tileSize - 1 ) / tileSize;
	const int height = ( renderHeight + tileSize - 1 ) / tileSize;
	const int depth = idMath::ClampInt( 16, 256, r_volumetricFogSlices.GetInteger() );

	if( width != volumeWidth || height != volumeHeight || depth != volumeDepth || !scatteringVolume )
	{
		CreateVolumes( width, height, depth );
	}

	volumeNear = VOLUME_NEAR;
	volumeFar = Max( r_volumetricFogFar.GetFloat(), volumeNear * 4.0f );

	const idVec3 origin = viewDef->renderView.vieworg;
	const idVec3 forward = viewDef->renderView.viewaxis[0];
	const idVec3 right = -viewDef->renderView.viewaxis[1];
	const idVec3 up = viewDef->renderView.viewaxis[2];
	const float tanX = idMath::Tan( viewDef->renderView.fov_x * idMath::PI / 360.0f );
	const float tanY = idMath::Tan( viewDef->renderView.fov_y * idMath::PI / 360.0f );

	extern idCVar r_znear;
	const float zNear = ( viewDef->renderView.cramZNear ) ? ( r_znear.GetFloat() * 0.25f ) : r_znear.GetFloat();

	const bool useHistory = historyValid && ( origin - lastOrigin ).LengthSqr() < Square( HISTORY_CUT_DISTANCE );

	constants.viewOrigin = idVec4( origin.x, origin.y, origin.z, zNear );
	constants.viewForward = idVec4( forward.x, forward.y, forward.z, volumeNear );
	constants.viewRight = idVec4( right.x * tanX, right.y * tanX, right.z * tanX, volumeFar );
	constants.viewUp = idVec4( up.x * tanY, up.y * tanY, up.z * tanY, idMath::Log( volumeFar / volumeNear ) );

	constants.prevOrigin = idVec4( lastOrigin.x, lastOrigin.y, lastOrigin.z, useHistory ? 1.0f : 0.0f );
	constants.prevForward = idVec4( lastForward.x, lastForward.y, lastForward.z, 0.0f );
	constants.prevRight = idVec4( lastRight.x, lastRight.y, lastRight.z, 0.0f );
	constants.prevUp = idVec4( lastUp.x, lastUp.y, lastUp.z, 0.0f );

	constants.volumeSize = idVec4( width, height, depth, 1.0f / depth );
	constants.renderSize = idVec4( renderWidth, renderHeight, 1.0f / renderWidth, 1.0f / renderHeight );

	lastFrame++;
	const float density = r_volumetricFogDensity.GetFloat();
	const float sliceJitter = idMath::Frac( lastFrame * 0.618033988749895f );
	constants.fogParams = idVec4( density, r_volumetricFogAnisotropy.GetFloat(), sliceJitter, useHistory ? r_volumetricFogTemporal.GetFloat() : 0.0f );
	constants.frameParams = idVec4( float( lastFrame & 1023 ), r_volumetricFogIntensity.GetFloat(), float( tileSize ), float( r_volumetricFogDebug.GetInteger() ) );

	// next frame reprojects into this camera
	lastOrigin = origin;
	lastForward = forward;
	lastRight = right * ( 1.0f / tanX );
	lastUp = up * ( 1.0f / tanY );

	commandList->clearTextureFloat( scatteringVolume, nvrhi::AllSubresources, nvrhi::Color( 0.0f, 0.0f, 0.0f, density ) );

	return true;
}

void VolumetricFogPass::AddLight( nvrhi::ICommandList* commandList, const VolumetricFogLight& light, nvrhi::ITexture* shadowAtlas, nvrhi::rt::IAccelStruct* rayTracedScene )
{
	if( !initialized || light.maxDistance < 0.0f || light.minDistance > volumeFar || light.scissorRect.IsEmpty() )
	{
		return;
	}

	const int renderHeight = int( constants.renderSize.y );

	// the scissor rect is y up, the volume y down
	const int x0 = Max( 0, light.scissorRect.x1 / tileSize );
	const int x1 = Min( volumeWidth - 1, light.scissorRect.x2 / tileSize );
	const int y0 = Max( 0, ( renderHeight - 1 - light.scissorRect.y2 ) / tileSize );
	const int y1 = Min( volumeHeight - 1, ( renderHeight - 1 - light.scissorRect.y1 ) / tileSize );
	const int z0 = idMath::ClampInt( 0, volumeDepth - 1, int( DistanceToSlice( light.minDistance ) ) );
	const int z1 = idMath::ClampInt( 0, volumeDepth - 1, int( DistanceToSlice( light.maxDistance ) ) );

	if( x1 < x0 || y1 < y0 || z1 < z0 )
	{
		return;
	}

	constants.lightOffset[0] = x0;
	constants.lightOffset[1] = y0;
	constants.lightOffset[2] = z0;
	constants.lightOffset[3] = int( light.type );
	constants.lightExtent[0] = x1 - x0 + 1;
	constants.lightExtent[1] = y1 - y0 + 1;
	constants.lightExtent[2] = z1 - z0 + 1;
	constants.lightExtent[3] = 0;

	constants.lightProjectionS = light.projection[0].ToVec4();
	constants.lightProjectionT = light.projection[1].ToVec4();
	constants.lightProjectionQ = light.projection[2].ToVec4();
	constants.lightFalloffS = light.projection[3].ToVec4();

	const bool shadowMapped = light.shadowMapped && shadowAtlas != nullptr;
	constants.lightColor = idVec4( light.color.x, light.color.y, light.color.z, shadowMapped ? 1.0f : 0.0f );
	constants.lightOrigin = idVec4( light.origin.x, light.origin.y, light.origin.z, light.shadowBiasScale );

	// the ray traced variant needs shader model 6.5: load it the first time it is asked for
	bool rayTraced = light.rayTraced && rayTracedScene != nullptr && !injectRTFailed;
	if( rayTraced && !injectRT.pipeline )
	{
		nvrhi::BindingLayoutDesc layout;
		layout.visibility = nvrhi::ShaderType::Compute;
		layout.bindings =
		{
			nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
			nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
			nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
			nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
			nvrhi::BindingLayoutItem::RayTracingAccelStruct( 3 ),
			nvrhi::BindingLayoutItem::Sampler( 0 ),
			nvrhi::BindingLayoutItem::Sampler( 1 ),
			nvrhi::BindingLayoutItem::Texture_UAV( 0 )
		};

		if( !CreateShader( injectRT, "builtin/fog/volumetric_injectRT", layout ) )
		{
			injectRTFailed = true;
			rayTraced = false;
		}
	}

	constants.shadowParams = idVec4( light.shadowTileScale, rayTraced ? 1.0f : 0.0f, 0.0f, 0.0f );
	constants.cascadeDistances = light.cascadeDistances;

	for( int i = 0; i < 6; i++ )
	{
		constants.shadowAtlasOffsets[i] = light.shadowAtlasOffsets[i];
		memcpy( &constants.shadowMatrices[i * 4], light.shadowMatrices[i][0], sizeof( float ) * 16 );
	}

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, light.falloffImage ),
		nvrhi::BindingSetItem::Texture_SRV( 1, light.projectionImage ),
		nvrhi::BindingSetItem::Texture_SRV( 2, shadowMapped ? shadowAtlas : commonPasses->m_WhiteTexture.Get() ),
	};
	if( rayTraced )
	{
		bindings.bindings.push_back( nvrhi::BindingSetItem::RayTracingAccelStruct( 3, rayTracedScene ) );
	}
	bindings.bindings.push_back( nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearBorderSampler ) );
	bindings.bindings.push_back( nvrhi::BindingSetItem::Sampler( 1, commonPasses->m_LinearClampCompareSampler ) );
	bindings.bindings.push_back( nvrhi::BindingSetItem::Texture_UAV( 0, scatteringVolume ) );

	const ComputeShader& cs = rayTraced ? injectRT : inject;

	nvrhi::ComputeState state;
	state.pipeline = cs.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, cs.bindingLayout ) };

	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );
	commandList->setComputeState( state );
	commandList->dispatch( ( constants.lightExtent[0] + 7 ) / 8, ( constants.lightExtent[1] + 7 ) / 8, constants.lightExtent[2] );

	numDispatchedLights++;
}

void VolumetricFogPass::Finish( nvrhi::ICommandList* commandList, nvrhi::ITexture* depth, nvrhi::ITexture* color )
{
	if( !initialized )
	{
		return;
	}

	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	// temporal blend and front to back integration, one thread per froxel column
	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, scatteringVolume ),
			nvrhi::BindingSetItem::Texture_SRV( 1, historyVolumes[ historyIndex ^ 1 ] ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, historyVolumes[ historyIndex ] ),
			nvrhi::BindingSetItem::Texture_UAV( 1, integratedVolume )
		};

		nvrhi::ComputeState state;
		state.pipeline = integrate.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, integrate.bindingLayout ) };

		commandList->setComputeState( state );
		commandList->dispatch( ( volumeWidth + 7 ) / 8, ( volumeHeight + 7 ) / 8, 1 );
	}

	// fog the scene colour
	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, depth ),
			nvrhi::BindingSetItem::Texture_SRV( 1, integratedVolume ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, color )
		};

		nvrhi::ComputeState state;
		state.pipeline = apply.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, apply.bindingLayout ) };

		commandList->setComputeState( state );
		commandList->dispatch( ( int( constants.renderSize.x ) + 7 ) / 8, ( int( constants.renderSize.y ) + 7 ) / 8, 1 );
	}

	historyIndex ^= 1;
	historyValid = true;
}
