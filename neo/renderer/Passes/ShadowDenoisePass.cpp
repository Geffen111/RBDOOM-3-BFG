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
#include "ShadowDenoisePass.h"

idCVar r_rtShadowsDenoise( "r_rtShadowsDenoise", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NEW, "denoise soft ray traced shadows (r_rtShadowsLightRadius > 0) with a temporal and spatial filter that runs on any GPU; off while DLSS Ray Reconstruction denoises the image itself" );
idCVar r_rtShadowsDenoiseWithRR( "r_rtShadowsDenoiseWithRR", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "denoise the soft shadows even under DLSS Ray Reconstruction" );
idCVar r_rtShadowsDenoiseHistory( "r_rtShadowsDenoiseHistory", "0.1", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "weight of each frame's new shadow samples against the accumulated history: lower is smoother but slower to follow changes", 0.02f, 1.0f );
idCVar r_rtShadowsDenoiseClamp( "r_rtShadowsDenoiseClamp", "1.5", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "the history is clamped to the new samples' mean plus or minus this many standard deviations, so moving shadows do not trail", 0.25f, 8.0f );
idCVar r_rtShadowsDenoisePasses( "r_rtShadowsDenoisePasses", "3", CVAR_RENDERER | CVAR_INTEGER | CVAR_NEW, "a-trous blur passes after the temporal accumulation (step 1, 2, 4...)", 0, 4 );
idCVar r_rtShadowsDenoiseSlots( "r_rtShadowsDenoiseSlots", "12", CVAR_RENDERER | CVAR_INTEGER | CVAR_NEW, "how many lights keep a shadow history; lights beyond get the blur alone", 1, 64 );

void ShadowDenoisePass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	nvrhi::BufferDesc desc;
	desc.byteSize = sizeof( ShadowDenoiseConstants );
	desc.debugName = "ShadowDenoiseConstants";
	desc.isConstantBuffer = true;
	desc.isVolatile = true;
	desc.maxVersions = 1024;
	constantBuffer = device->createBuffer( desc );
}

bool ShadowDenoisePass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "shadow denoiser: no compute shader %s", name );
		return false;
	}

	cs.bindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { cs.bindingLayout };
	pipelineDesc.CS = cs.shader;
	cs.pipeline = device->createComputePipeline( pipelineDesc );
	if( !cs.pipeline )
	{
		common->Warning( "shadow denoiser: could not create the pipeline for %s", name );
	}
	return cs.pipeline != nullptr;
}

bool ShadowDenoisePass::InitPipelines()
{
	if( temporal.pipeline && atrous.pipeline )
	{
		return true;
	}
	if( pipelinesFailed )
	{
		return false;
	}

	nvrhi::BindingLayoutDesc temporalLayout;
	temporalLayout.visibility = nvrhi::ShaderType::Compute;
	temporalLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),		// raw mask
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),		// scene depth
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),		// history
		nvrhi::BindingLayoutItem::Texture_SRV( 3 ),		// last frame's scene depth
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc atrousLayout;
	atrousLayout.visibility = nvrhi::ShaderType::Compute;
	atrousLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	if( !CreateShader( temporal, "builtin/rt/shadow_temporal", temporalLayout ) || !CreateShader( atrous, "builtin/rt/shadow_atrous", atrousLayout ) )
	{
		pipelinesFailed = true;
		return false;
	}
	return true;
}

nvrhi::TextureHandle ShadowDenoisePass::CreateTarget( const char* name, nvrhi::Format format )
{
	nvrhi::TextureDesc desc;
	desc.width = textureWidth;
	desc.height = textureHeight;
	desc.format = format;
	desc.isUAV = true;
	desc.initialState = nvrhi::ResourceStates::ShaderResource;
	desc.keepInitialState = true;
	desc.debugName = name;
	return device->createTexture( desc );
}

bool ShadowDenoisePass::BeginView( nvrhi::ICommandList* commandList, const viewDef_t* _viewDef, nvrhi::ITexture* _depth )
{
	viewDef = nullptr;
	if( _depth == nullptr || !InitPipelines() )
	{
		return false;
	}

	// the targets match the depth texture, so last frame's depth is a plain copy of it
	const int texWidth = int( _depth->getDesc().width );
	const int texHeight = int( _depth->getDesc().height );
	if( !prevDepth || texWidth != textureWidth || texHeight != textureHeight || prevDepth->getDesc().format != _depth->getDesc().format )
	{
		textureWidth = texWidth;
		textureHeight = texHeight;
		targets[0] = CreateTarget( "ShadowDenoise0", nvrhi::Format::R16_FLOAT );
		targets[1] = CreateTarget( "ShadowDenoise1", nvrhi::Format::R16_FLOAT );
		// a plain copy target of the depth's format (its own description carries render target and
		// mip chain flags that a copy target must not have)
		nvrhi::TextureDesc depthDesc;
		depthDesc.width = textureWidth;
		depthDesc.height = textureHeight;
		depthDesc.format = _depth->getDesc().format;
		depthDesc.initialState = nvrhi::ResourceStates::ShaderResource;
		depthDesc.keepInitialState = true;
		depthDesc.debugName = "ShadowDenoisePrevDepth";
		prevDepth = device->createTexture( depthDesc );
		slots.Clear();
		prevValid = false;
	}
	if( !prevDepth || !targets[0] || !targets[1] )
	{
		return false;
	}

	const int numSlots = r_rtShadowsDenoiseSlots.GetInteger();
	if( slots.Num() != numSlots )
	{
		slots.SetNum( numSlots );
		for( HistorySlot& slot : slots )
		{
			if( !slot.texture )
			{
				slot.texture = CreateTarget( "ShadowDenoiseHistory", nvrhi::Format::R16_FLOAT );
			}
			slot.lightKey = -1;
			if( !slot.texture )
			{
				slots.Clear();
				return false;
			}
		}
	}

	viewDef = _viewDef;
	depth = _depth;
	width = Min( textureWidth, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	height = Min( textureHeight, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	frame = tr.frameCount;

	const idVec3 origin = viewDef->renderView.vieworg;
	const idVec3 forward = viewDef->renderView.viewaxis[0];
	const idVec3 right = -viewDef->renderView.viewaxis[1];
	const idVec3 up = viewDef->renderView.viewaxis[2];
	const float tanX = idMath::Tan( viewDef->renderView.fov_x * idMath::PI / 360.0f );
	const float tanY = idMath::Tan( viewDef->renderView.fov_y * idMath::PI / 360.0f );
	extern idCVar r_znear;
	const float zNear = ( viewDef->renderView.cramZNear ) ? ( r_znear.GetFloat() * 0.25f ) : r_znear.GetFloat();

	viewConstants.viewOrigin = idVec4( origin.x, origin.y, origin.z, zNear );
	viewConstants.viewForward = idVec4( forward.x, forward.y, forward.z, 0.0f );
	viewConstants.viewRight = idVec4( right.x * tanX, right.y * tanX, right.z * tanX, 0.0f );
	viewConstants.viewUp = idVec4( up.x * tanY, up.y * tanY, up.z * tanY, 0.0f );
	viewConstants.renderSize = idVec4( float( width ), float( height ), 1.0f / width, 1.0f / height );

	// the history is only good for the frame right after the one it was made in
	const bool historyUsable = prevValid && prevFrame == frame - 1;
	viewConstants.prevOrigin = prevOrigin;
	viewConstants.prevOrigin.w = historyUsable ? 1.0f : 0.0f;
	viewConstants.prevForward = prevForward;
	viewConstants.prevRight = prevRight;
	viewConstants.prevUp = prevUp;
	viewConstants.params = idVec4( r_rtShadowsDenoiseHistory.GetFloat(), r_rtShadowsDenoiseClamp.GetFloat(), 1.0f, 0.03f );
	return true;
}

nvrhi::ITexture* ShadowDenoisePass::Denoise( nvrhi::ICommandList* commandList, int lightKey, nvrhi::ITexture* mask )
{
	if( viewDef == nullptr || mask == nullptr )
	{
		return nullptr;
	}

	// this light's history: its own slot, else the one unused for longest (fresh, so no history)
	HistorySlot* slot = nullptr;
	bool fresh = false;
	for( HistorySlot& s : slots )
	{
		if( s.lightKey == lightKey )
		{
			slot = &s;
			break;
		}
	}
	if( slot != nullptr && slot->lastFrame == frame )
	{
		slot = nullptr;		// drawn twice this frame (a second view): no history
	}
	if( slot == nullptr )
	{
		for( HistorySlot& s : slots )
		{
			if( s.lastFrame < frame && ( slot == nullptr || s.lastFrame < slot->lastFrame ) )
			{
				slot = &s;
			}
		}
		fresh = true;
	}
	const bool historyValid = slot != nullptr && !fresh && slot->lastFrame == frame - 1 && viewConstants.prevOrigin.w > 0.0f;

	ShadowDenoiseConstants constants = viewConstants;
	constants.prevOrigin.w = historyValid ? 1.0f : 0.0f;
	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	const uint32_t groupsX = ( width + 7 ) / 8;
	const uint32_t groupsY = ( height + 7 ) / 8;

	// 1. temporal accumulation into targets[0]
	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, mask ),
			nvrhi::BindingSetItem::Texture_SRV( 1, depth, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) ),
			nvrhi::BindingSetItem::Texture_SRV( 2, slot != nullptr ? slot->texture.Get() : commonPasses->m_WhiteTexture.Get() ),
			nvrhi::BindingSetItem::Texture_SRV( 3, prevDepth ),
			nvrhi::BindingSetItem::Texture_UAV( 0, targets[0] )
		};
		nvrhi::ComputeState state;
		state.pipeline = temporal.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, temporal.bindingLayout ) };
		commandList->setComputeState( state );
		commandList->dispatch( groupsX, groupsY, 1 );
	}

	// the accumulated (not yet blurred) result is next frame's history
	if( slot != nullptr )
	{
		nvrhi::TextureSlice whole;
		commandList->copyTexture( slot->texture, whole, targets[0], whole );
		slot->lightKey = lightKey;
		slot->lastFrame = frame;
	}

	// 2. a-trous passes, ping-ponging between the targets
	int current = 0;
	const int passes = r_rtShadowsDenoisePasses.GetInteger();
	for( int pass = 0; pass < passes; pass++ )
	{
		constants.params.z = float( 1 << pass );
		commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 0, targets[ current ] ),
			nvrhi::BindingSetItem::Texture_SRV( 1, depth, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) ),
			nvrhi::BindingSetItem::Texture_UAV( 0, targets[ current ^ 1 ] )
		};
		nvrhi::ComputeState state;
		state.pipeline = atrous.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, atrous.bindingLayout ) };
		commandList->setComputeState( state );
		commandList->dispatch( groupsX, groupsY, 1 );
		current ^= 1;
	}

	return targets[ current ];
}

void ShadowDenoisePass::EndView( nvrhi::ICommandList* commandList )
{
	if( viewDef == nullptr )
	{
		return;
	}

	nvrhi::TextureSlice whole;
	commandList->copyTexture( prevDepth, whole, depth, whole );

	prevValid = true;
	prevFrame = frame;
	prevOrigin = viewConstants.viewOrigin;
	prevForward = viewConstants.viewForward;
	prevForward.w = viewConstants.viewOrigin.w;
	prevRight = viewConstants.viewRight;
	prevUp = viewConstants.viewUp;
	viewDef = nullptr;
}
