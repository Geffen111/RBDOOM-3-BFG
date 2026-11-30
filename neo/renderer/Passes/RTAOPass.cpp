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
#include "RTAOPass.h"

idCVar r_rtao( "r_rtao", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NEW, "ray traced ambient occlusion in place of SSAO (DX12, DXR 1.1 GPU); darkens the ambient light only, as SSAO does" );
idCVar r_rtaoRadius( "r_rtaoRadius", "48", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NEW, "how far an ambient occlusion ray looks, in game units; hits closer than this occlude, the closer the more", 4.0f, 512.0f );
idCVar r_rtaoSamples( "r_rtaoSamples", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NEW, "ambient occlusion rays per pixel and frame", 1, 16 );
idCVar r_rtaoPower( "r_rtaoPower", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NEW, "strength of the ray traced ambient occlusion: the occlusion is raised to this power", 0.1f, 8.0f );
idCVar r_rtaoFilter( "r_rtaoFilter", "2", CVAR_RENDERER | CVAR_INTEGER | CVAR_NEW, "radius in pixels of the depth and normal aware blur of the ray traced ambient occlusion; 0 = none", 0, 6 );
idCVar r_rtaoFilterDepth( "r_rtaoFilterDepth", "0.05", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "how different in depth a neighbour may be, as a fraction of the distance, and still be blurred with", 0.001f, 1.0f );

void RTAOPass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	nvrhi::BufferDesc desc;
	desc.byteSize = sizeof( RTAOConstants );
	desc.debugName = "RTAOConstants";
	desc.isConstantBuffer = true;
	desc.isVolatile = true;
	desc.maxVersions = 64;
	constantBuffer = device->createBuffer( desc );
}

bool RTAOPass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "RT ambient occlusion: no compute shader %s", name );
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
		common->Warning( "RT ambient occlusion: could not create the pipeline for %s", name );
	}
	return cs.pipeline != nullptr;
}

bool RTAOPass::InitPipelines( nvrhi::IBindingLayout* bindless )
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
		nvrhi::BindingLayoutItem::RayTracingAccelStruct( 2 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 3 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 4 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc filterLayout;
	filterLayout.visibility = nvrhi::ShaderType::Compute;
	filterLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	if( !CreateShader( trace, "builtin/rt/ao_trace", traceLayout, bindless ) ||
			( !filter.pipeline && !CreateShader( filter, "builtin/rt/ao_filter", filterLayout, nullptr ) ) )
	{
		pipelinesFailed = true;
		return false;
	}

	pipelineBindless = bindless;
	return true;
}

bool RTAOPass::Render( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* scene, nvrhi::ITexture* depth,
					   nvrhi::ITexture* normalRoughness, nvrhi::ITexture* output, uint32_t frame )
{
	if( scene == nullptr || !scene->HasHitTables() || scene->GetTLAS() == nullptr || output == nullptr || !InitPipelines( scene->GetBindlessLayout() ) )
	{
		return false;
	}

	// the view's own size: the render targets can be larger than the part this view draws into
	const int width = Min( int( depth->getDesc().width ), viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int height = Min( int( depth->getDesc().height ), viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	if( !occlusion || targetWidth != width || targetHeight != height )
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.format = nvrhi::Format::R16_FLOAT;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
		desc.keepInitialState = true;
		desc.debugName = "RTAOOcclusion";
		occlusion = device->createTexture( desc );
		targetWidth = width;
		targetHeight = height;
	}

	const idVec3 origin = viewDef->renderView.vieworg;
	const idVec3 forward = viewDef->renderView.viewaxis[0];
	const idVec3 right = -viewDef->renderView.viewaxis[1];
	const idVec3 up = viewDef->renderView.viewaxis[2];
	const float tanX = idMath::Tan( viewDef->renderView.fov_x * idMath::PI / 360.0f );
	const float tanY = idMath::Tan( viewDef->renderView.fov_y * idMath::PI / 360.0f );

	extern idCVar r_znear;
	const float zNear = ( viewDef->renderView.cramZNear ) ? ( r_znear.GetFloat() * 0.25f ) : r_znear.GetFloat();

	RTAOConstants constants;
	constants.viewOrigin = idVec4( origin.x, origin.y, origin.z, r_rtaoRadius.GetFloat() );
	constants.viewForward = idVec4( forward.x, forward.y, forward.z, zNear );
	constants.viewRight = idVec4( right.x * tanX, right.y * tanX, right.z * tanX, r_rtaoPower.GetFloat() );
	constants.viewUp = idVec4( up.x * tanY, up.y * tanY, up.z * tanY, float( r_rtaoSamples.GetInteger() ) );
	constants.renderSize = idVec4( float( width ), float( height ), 1.0f / width, 1.0f / height );
	// every instance: the shadow casters and, when the scene has them, the surfaces kept out of shadows
	constants.params = idVec4( float( frame & 0xFFFFFF ), 0.0f, float( r_rtaoFilter.GetInteger() ), 255.0f );
	constants.params2 = idVec4( r_rtaoFilterDepth.GetFloat(), 0.0f, 0.0f, 0.0f );
	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	// the skinned surfaces' vertex cache buffers, which the descriptor table reads untracked
	for( nvrhi::IBuffer* buffer : scene->GetSkinnedHitBuffers() )
	{
		commandList->setBufferState( buffer, nvrhi::ResourceStates::ShaderResource );
	}

	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, depth ),
			nvrhi::BindingSetItem::Texture_SRV( 1, normalRoughness ),
			nvrhi::BindingSetItem::RayTracingAccelStruct( 2, scene->GetTLAS() ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 3, scene->GetGeometryTable() ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 4, scene->GetMaterialTable() ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, occlusion )
		};

		nvrhi::ComputeState state;
		state.pipeline = trace.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, trace.bindingLayout ), scene->GetDescriptorTable() };
		commandList->setComputeState( state );
		commandList->dispatch( ( width + 7 ) / 8, ( height + 7 ) / 8, 1 );
	}

	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, occlusion ),
			nvrhi::BindingSetItem::Texture_SRV( 1, depth ),
			nvrhi::BindingSetItem::Texture_SRV( 2, normalRoughness ),
			nvrhi::BindingSetItem::Texture_UAV( 0, output )
		};

		nvrhi::ComputeState state;
		state.pipeline = filter.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, filter.bindingLayout ) };
		commandList->setComputeState( state );
		commandList->dispatch( ( width + 7 ) / 8, ( height + 7 ) / 8, 1 );
	}

	return true;
}
