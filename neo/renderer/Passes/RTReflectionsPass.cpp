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
#include "renderer/BindingCache.h"
#include "CommonPasses.h"
#include "RayTracingScene.h"
#include "RTReflectionsPass.h"

idCVar r_rtReflections( "r_rtReflections", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NEW, "ray traced reflections on glossy surfaces (DX12, DXR 1.1 GPU); glossy ones need DLSS Ray Reconstruction, without it only mirror rays on surfaces up to roughness 0.3" );
idCVar r_rtReflectionsMaxRoughness( "r_rtReflectionsMaxRoughness", "0.5", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NEW, "surfaces rougher than this keep the probe reflections; the ray traced ones fade out over the last fifth", 0.01f, 1.0f );
idCVar r_rtReflectionsMaxRoughnessNoRR( "r_rtReflectionsMaxRoughnessNoRR", "0.3", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NEW, "without Ray Reconstruction the rays only take the mirror direction, so they stop at this smaller roughness", 0.01f, 1.0f );
idCVar r_rtReflectionsIntensity( "r_rtReflectionsIntensity", "1", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "scales the ray traced reflections", 0.0f, 4.0f );
idCVar r_rtReflectionsScreenReuse( "r_rtReflectionsScreenReuse", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "a reflection hit the lit scene shows on screen takes its colour instead of being lit again" );
idCVar r_rtReflectionsShadows( "r_rtReflectionsShadows", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "trace shadow rays from the reflection hits to the lights" );
idCVar r_rtReflectionsAmbient( "r_rtReflectionsAmbient", "1", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "scales the probe ambient light off screen reflection hits get; 1 = as the lit scene gets it", 0.0f, 4.0f );
idCVar r_rtReflectionsRRHitDistance( "r_rtReflectionsRRHitDistance", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "give DLSS Ray Reconstruction the reflection rays' hit distance, so it can reproject reflections as the camera moves" );
idCVar r_rtReflectionsDistance( "r_rtReflectionsDistance", "4096", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "how far a reflection ray looks, in game units", 64.0f, 65536.0f );
idCVar r_rtReflectionsGlass( "r_rtReflectionsGlass", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "reflection rays pass through glass and glows, which tint and add to what they reflect" );
idCVar r_rtReflectionsDebug( "r_rtReflectionsDebug", "0", CVAR_RENDERER | CVAR_INTEGER | CVAR_NEW, "1 = what the rays hit (albedo off screen, the scene blue tinted where reused, misses magenta), 2 = the reflected light, 3 = what is added to the scene, 4 = hit distance, reuse and misses, 5 = whether the normal faces the eye", 0, 5 );

void RTReflectionsPass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	nvrhi::BufferDesc desc;
	desc.byteSize = sizeof( RTReflectionConstants );
	desc.debugName = "RTReflectionConstants";
	desc.isConstantBuffer = true;
	desc.isVolatile = true;
	desc.maxVersions = 1024;	// one write per light stage and frame, plus two
	constantBuffer = device->createBuffer( desc );

	memset( &constants, 0, sizeof( constants ) );
}

bool RTReflectionsPass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "RT reflections: no compute shader %s", name );
		return false;
	}

	cs.bindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { cs.bindingLayout };
	if( bindless )
	{
		pipelineDesc.bindingLayouts.push_back( bindless );
	}
	pipelineDesc.CS = cs.shader;
	cs.pipeline = device->createComputePipeline( pipelineDesc );
	if( !cs.pipeline )
	{
		common->Warning( "RT reflections: could not create the pipeline for %s", name );
	}
	return cs.pipeline != nullptr;
}

bool RTReflectionsPass::InitPipelines( nvrhi::IBindingLayout* bindless )
{
	if( trace.pipeline && pipelineBindless == bindless )
	{
		return true;
	}
	if( pipelinesFailed )
	{
		return false;
	}

	nvrhi::BindingLayoutDesc traceLayout;
	traceLayout.visibility = nvrhi::ShaderType::Compute;
	traceLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
		nvrhi::BindingLayoutItem::RayTracingAccelStruct( 4 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 5 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 6 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 7 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 8 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Sampler( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 2 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 3 )
	};

	nvrhi::BindingLayoutDesc lightLayout;
	lightLayout.visibility = nvrhi::ShaderType::Compute;
	lightLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 4 ),
		nvrhi::BindingLayoutItem::RayTracingAccelStruct( 5 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 6 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 7 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Sampler( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc compositeLayout;
	compositeLayout.visibility = nvrhi::ShaderType::Compute;
	compositeLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 4 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 1 )		// specular hit distance for Ray Reconstruction
	};

	if( !CreateShader( trace, "builtin/rt/reflections_trace", traceLayout, bindless ) ||
			!CreateShader( light, "builtin/rt/reflections_light", lightLayout, bindless ) ||
			!CreateShader( composite, "builtin/rt/reflections_composite", compositeLayout, nullptr ) )
	{
		pipelinesFailed = true;
		return false;
	}

	pipelineBindless = bindless;
	return true;
}

void RTReflectionsPass::CreateTargets( int width, int height )
{
	if( hitPosition && targetWidth == width && targetHeight == height )
	{
		return;
	}

	auto make = [&]( nvrhi::Format format, const char* name )
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.format = format;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
		desc.keepInitialState = true;
		desc.debugName = name;
		return device->createTexture( desc );
	};

	hitPosition = make( nvrhi::Format::RGBA32_FLOAT, "RTReflectionHitPosition" );
	hitNormal = make( nvrhi::Format::RGBA16_FLOAT, "RTReflectionHitNormal" );
	hitAlbedo = make( nvrhi::Format::RGBA16_FLOAT, "RTReflectionHitAlbedo" );
	radiance = make( nvrhi::Format::RGBA16_FLOAT, "RTReflectionRadiance" );
	hitDistance = make( nvrhi::Format::R32_FLOAT, "RTReflectionHitDistance" );
	targetWidth = width;
	targetHeight = height;
}

bool RTReflectionsPass::Trace( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* _scene, nvrhi::ITexture* depth,
							   nvrhi::ITexture* normalRoughness, nvrhi::ITexture* specularAlbedo, nvrhi::ITexture* sceneColor, uint32_t frame )
{
	traced = false;
	composited = false;
	numLights = 0;
	scene = _scene;

	if( scene == nullptr || !scene->HasHitTables() || scene->GetTLAS() == nullptr || !InitPipelines( scene->GetBindlessLayout() ) )
	{
		return false;
	}

	// the view's own size: the render targets can be larger than the part this view draws into
	const int width = Min( int( depth->getDesc().width ), viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int height = Min( int( depth->getDesc().height ), viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	CreateTargets( width, height );

	specularAlbedoTexture = specularAlbedo;
	normalRoughnessTexture = normalRoughness;

	const idVec3 origin = viewDef->renderView.vieworg;
	const idVec3 forward = viewDef->renderView.viewaxis[0];
	const idVec3 right = -viewDef->renderView.viewaxis[1];
	const idVec3 up = viewDef->renderView.viewaxis[2];
	const float tanX = idMath::Tan( viewDef->renderView.fov_x * idMath::PI / 360.0f );
	const float tanY = idMath::Tan( viewDef->renderView.fov_y * idMath::PI / 360.0f );

	extern idCVar r_znear;
	const float zNear = ( viewDef->renderView.cramZNear ) ? ( r_znear.GetFloat() * 0.25f ) : r_znear.GetFloat();

	constants.viewOrigin = idVec4( origin.x, origin.y, origin.z, R_RTReflectionsMaxRoughness() );
	constants.viewForward = idVec4( forward.x, forward.y, forward.z, zNear );
	// w: sample the lobe (Ray Reconstruction averages the noise) rather than take the mirror direction
	constants.viewRight = idVec4( right.x * tanX, right.y * tanX, right.z * tanX, R_UseDLSSRayReconstruction() ? 1.0f : 0.0f );
	// the ambient pass's scale for the probes: r_lightScale, times r_forceAmbient
	extern idCVar r_forceAmbient;
	const float probeScale = r_lightScale.GetFloat() * r_forceAmbient.GetFloat();
	constants.viewUp = idVec4( up.x * tanY, up.y * tanY, up.z * tanY, probeScale );
	constants.renderSize = idVec4( float( width ), float( height ), 1.0f / width, 1.0f / height );
	constants.params = idVec4( float( frame & 0xFFFFFF ), r_rtReflectionsScreenReuse.GetBool() ? 1.0f : 0.0f, r_rtReflectionsIntensity.GetFloat(),
							   float( r_rtReflectionsDebug.GetInteger() ) );
	// the cone a pixel subtends spreads 2 tan( fov_x / 2 ) / width per unit of distance
	constants.params2 = idVec4( r_rtReflectionsDistance.GetFloat(), r_rtReflectionsShadows.GetBool() ? 1.0f : 0.0f, probeScale * r_rtReflectionsAmbient.GetFloat(), 2.0f * tanX / width );

	constants.params3 = idVec4( r_rtReflectionsGlass.GetBool() ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f );

	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	nvrhi::ITexture* black = commonPasses->m_BlackTexture.Get();
	nvrhi::ITexture* irradianceProbe = viewDef->irradianceImage ? ( nvrhi::ITexture* )viewDef->irradianceImage->GetTextureID() : nullptr;
	nvrhi::ITexture* radianceProbe = viewDef->radianceImages[0] ? ( nvrhi::ITexture* )viewDef->radianceImages[0]->GetTextureID() : nullptr;
	irradianceProbe = irradianceProbe ? irradianceProbe : black;
	radianceProbe = radianceProbe ? radianceProbe : black;

	// the skinned surfaces' vertex cache buffers, which the descriptor table reads untracked
	for( nvrhi::IBuffer* buffer : scene->GetSkinnedHitBuffers() )
	{
		commandList->setBufferState( buffer, nvrhi::ResourceStates::ShaderResource );
	}

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, depth ),
		nvrhi::BindingSetItem::Texture_SRV( 1, normalRoughness ),
		nvrhi::BindingSetItem::Texture_SRV( 2, specularAlbedo ),
		nvrhi::BindingSetItem::Texture_SRV( 3, sceneColor ),
		nvrhi::BindingSetItem::RayTracingAccelStruct( 4, scene->GetTLAS() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 5, scene->GetGeometryTable() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 6, scene->GetMaterialTable() ),
		nvrhi::BindingSetItem::Texture_SRV( 7, irradianceProbe ),
		nvrhi::BindingSetItem::Texture_SRV( 8, radianceProbe ),
		nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
		nvrhi::BindingSetItem::Sampler( 1, commonPasses->m_LinearClampSampler ),
		nvrhi::BindingSetItem::Texture_UAV( 0, hitPosition ),
		nvrhi::BindingSetItem::Texture_UAV( 1, hitNormal ),
		nvrhi::BindingSetItem::Texture_UAV( 2, hitAlbedo ),
		nvrhi::BindingSetItem::Texture_UAV( 3, radiance )
	};

	nvrhi::ComputeState state;
	state.pipeline = trace.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, trace.bindingLayout ), scene->GetDescriptorTable() };
	commandList->setComputeState( state );
	commandList->dispatch( ( width + 7 ) / 8, ( height + 7 ) / 8, 1 );

	traced = true;
	return true;
}

void RTReflectionsPass::AddLight( nvrhi::ICommandList* commandList, const RTReflectionLight& l )
{
	if( !traced || l.falloffImage == nullptr || l.projectionImage == nullptr )
	{
		return;
	}

	constants.lightProjectionS = l.projection[0].ToVec4();
	constants.lightProjectionT = l.projection[1].ToVec4();
	constants.lightProjectionQ = l.projection[2].ToVec4();
	constants.lightFalloffS = l.projection[3].ToVec4();
	constants.lightColor = idVec4( l.color.x, l.color.y, l.color.z, l.ambient ? 1.0f : 0.0f );
	constants.lightOrigin = idVec4( l.origin.x, l.origin.y, l.origin.z, ( l.shadow && !l.ambient && r_rtReflectionsShadows.GetBool() ) ? 1.0f : 0.0f );
	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, hitPosition ),
		nvrhi::BindingSetItem::Texture_SRV( 1, hitNormal ),
		nvrhi::BindingSetItem::Texture_SRV( 2, hitAlbedo ),
		nvrhi::BindingSetItem::Texture_SRV( 3, l.falloffImage ),
		nvrhi::BindingSetItem::Texture_SRV( 4, l.projectionImage ),
		nvrhi::BindingSetItem::RayTracingAccelStruct( 5, scene->GetTLAS() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 6, scene->GetGeometryTable() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 7, scene->GetMaterialTable() ),
		nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearBorderSampler ),
		nvrhi::BindingSetItem::Sampler( 1, commonPasses->m_LinearWrapSampler ),
		nvrhi::BindingSetItem::Texture_UAV( 0, radiance )
	};

	nvrhi::ComputeState state;
	state.pipeline = light.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, light.bindingLayout ), scene->GetDescriptorTable() };
	commandList->setComputeState( state );
	commandList->dispatch( ( targetWidth + 7 ) / 8, ( targetHeight + 7 ) / 8, 1 );
	numLights++;
}

void RTReflectionsPass::Composite( nvrhi::ICommandList* commandList, nvrhi::ITexture* color )
{
	if( !traced )
	{
		return;
	}
	traced = false;

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, radiance ),
		nvrhi::BindingSetItem::Texture_SRV( 1, specularAlbedoTexture ),
		nvrhi::BindingSetItem::Texture_SRV( 2, normalRoughnessTexture ),
		nvrhi::BindingSetItem::Texture_SRV( 3, hitAlbedo ),
		nvrhi::BindingSetItem::Texture_SRV( 4, hitPosition ),
		nvrhi::BindingSetItem::Texture_UAV( 0, color ),
		nvrhi::BindingSetItem::Texture_UAV( 1, hitDistance )
	};

	nvrhi::ComputeState state;
	state.pipeline = composite.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, composite.bindingLayout ) };
	commandList->setComputeState( state );
	commandList->dispatch( ( targetWidth + 7 ) / 8, ( targetHeight + 7 ) / 8, 1 );
	composited = true;
}
