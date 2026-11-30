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
#include "ParallaxHeightPass.h"
#include "CommonPasses.h"

idCVar r_parallaxDeriveSize( "r_parallaxDeriveSize", "512", CVAR_RENDERER | CVAR_INTEGER, "largest side of a height map derived from a normal map", 32, 2048 );
idCVar r_parallaxDeriveIterations( "r_parallaxDeriveIterations", "48", CVAR_RENDERER | CVAR_INTEGER, "Jacobi iterations per grid level when deriving a height map", 2, 512 );
idCVar r_parallaxDerivePerFrame( "r_parallaxDerivePerFrame", "4", CVAR_RENDERER | CVAR_INTEGER, "most height maps derived in one frame (about 0.9 ms each at 512 on an RTX 5090)", 1, 4096 );
idCVar r_parallaxDeriveFlipY( "r_parallaxDeriveFlipY", "0", CVAR_RENDERER | CVAR_BOOL, "debugging: negate the normal map's y slope when deriving heights" );
idCVar r_parallaxDeriveHighPass( "r_parallaxDeriveHighPass", "2", CVAR_RENDERER | CVAR_INTEGER | CVAR_ARCHIVE, "removes the broad bulges and tilts from derived height maps that bend straight seams: keeps only relief finer than this many halvings of the height map's size (0 = keep all)", 0, 8 );
idCVar r_parallaxDeriveSlopeLimit( "r_parallaxDeriveSlopeLimit", "4", CVAR_RENDERER | CVAR_FLOAT, "steepest slope taken from a normal map when deriving heights", 0.5f, 32.0f );

struct ParallaxDeriveConstants
{
	int		size[2];
	int		sourceSize[2];
	float	normalLod;
	float	slopeLimit;
	uint32	mode;
	uint32	flipY;
};

ParallaxHeightPass::ParallaxHeightPass()
	: device( nullptr )
	, commonPasses( nullptr )
	, bindingCache( nullptr )
	, initialized( false )
	, scratchSize( 0 )
{
}

bool ParallaxHeightPass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "ParallaxHeightPass: no compute shader %s", name );
		return false;
	}

	cs.bindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { cs.bindingLayout };
	pipelineDesc.CS = cs.shader;
	cs.pipeline = device->createComputePipeline( pipelineDesc );

	return cs.pipeline != nullptr;
}

void ParallaxHeightPass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	const nvrhi::BindingLayoutItem pushConstants = nvrhi::BindingLayoutItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) );

	nvrhi::BindingLayoutDesc solveLayout;
	solveLayout.visibility = nvrhi::ShaderType::Compute;
	solveLayout.bindings = { pushConstants, nvrhi::BindingLayoutItem::Texture_SRV( 0 ), nvrhi::BindingLayoutItem::Texture_SRV( 1 ), nvrhi::BindingLayoutItem::Sampler( 0 ), nvrhi::BindingLayoutItem::Texture_UAV( 0 ) };

	nvrhi::BindingLayoutDesc rangeLayout;
	rangeLayout.visibility = nvrhi::ShaderType::Compute;
	rangeLayout.bindings = { pushConstants, nvrhi::BindingLayoutItem::Texture_SRV( 0 ), nvrhi::BindingLayoutItem::RawBuffer_UAV( 0 ) };

	nvrhi::BindingLayoutDesc finishLayout;
	finishLayout.visibility = nvrhi::ShaderType::Compute;
	finishLayout.bindings = { pushConstants, nvrhi::BindingLayoutItem::Texture_SRV( 0 ), nvrhi::BindingLayoutItem::RawBuffer_SRV( 1 ), nvrhi::BindingLayoutItem::Texture_UAV( 0 ) };

	nvrhi::BindingLayoutDesc downsampleLayout;
	downsampleLayout.visibility = nvrhi::ShaderType::Compute;
	downsampleLayout.bindings = { pushConstants, nvrhi::BindingLayoutItem::Texture_SRV( 0 ), nvrhi::BindingLayoutItem::Texture_UAV( 0 ) };

	nvrhi::BufferDesc rangeDesc;
	rangeDesc.byteSize = 8;
	rangeDesc.debugName = "ParallaxHeightRange";
	rangeDesc.canHaveUAVs = true;
	rangeDesc.canHaveRawViews = true;
	rangeDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
	rangeDesc.keepInitialState = true;
	rangeBuffer = device->createBuffer( rangeDesc );

	initialized = CreateShader( solve, "builtin/lighting/parallax_solve", solveLayout ) &&
				  CreateShader( range, "builtin/lighting/parallax_range", rangeLayout ) &&
				  CreateShader( finish, "builtin/lighting/parallax_finish", finishLayout ) &&
				  CreateShader( downsample, "builtin/lighting/parallax_downsample", downsampleLayout ) &&
				  CreateShader( highpass, "builtin/lighting/parallax_highpass", solveLayout ) &&
				  rangeBuffer != nullptr;

	if( !initialized )
	{
		common->Warning( "ParallaxHeightPass: disabled, its shaders did not load" );
	}
}

void ParallaxHeightPass::Clear()
{
	heightMaps.clear();
}

nvrhi::ITexture* ParallaxHeightPass::GetHeightMap( const idImage* bumpImage ) const
{
	auto it = heightMaps.find( bumpImage );
	if( it == heightMaps.end() || !it->second.texture )
	{
		return nullptr;
	}

	// the image was reloaded since: its height map is stale until Update derives it again
	if( it->second.bumpTexture != ( nvrhi::ITexture* )const_cast<idImage*>( bumpImage )->GetTextureHandle() )
	{
		return nullptr;
	}

	return it->second.texture;
}

void ParallaxHeightPass::Dispatch( nvrhi::ICommandList* commandList, const ComputeShader& cs, const nvrhi::BindingSetDesc& bindings, const void* constants, int width, int height )
{
	nvrhi::ComputeState state;
	state.pipeline = cs.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, cs.bindingLayout ) };

	commandList->setComputeState( state );
	commandList->setPushConstants( constants, sizeof( ParallaxDeriveConstants ) );
	commandList->dispatch( ( width + 7 ) / 8, ( height + 7 ) / 8, 1 );
}

bool ParallaxHeightPass::Derive( nvrhi::ICommandList* commandList, const idImage* bumpImage )
{
	nvrhi::ITexture* bumpTexture = ( nvrhi::ITexture* )const_cast<idImage*>( bumpImage )->GetTextureHandle();
	if( bumpTexture == nullptr )
	{
		return false;
	}

	const nvrhi::TextureDesc& bumpDesc = bumpTexture->getDesc();
	const int bumpWidth = int( bumpDesc.width );
	const int bumpHeight = int( bumpDesc.height );
	if( bumpWidth < 8 || bumpHeight < 8 )
	{
		return false;
	}

	// the finest level: the bump map's size, scaled down to fit r_parallaxDeriveSize
	const int maxSize = idMath::ClampInt( 32, 2048, r_parallaxDeriveSize.GetInteger() );
	int width = bumpWidth;
	int height = bumpHeight;
	int bumpLod = 0;
	while( width > maxSize || height > maxSize )
	{
		width = Max( 1, width / 2 );
		height = Max( 1, height / 2 );
		bumpLod++;
	}

	if( scratchSize < Max( width, height ) || !scratch[0] )
	{
		scratchSize = maxSize;

		nvrhi::TextureDesc desc;
		desc.width = scratchSize;
		desc.height = scratchSize;
		desc.format = nvrhi::Format::R32_FLOAT;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "ParallaxHeightScratch0";
		scratch[0] = device->createTexture( desc );
		desc.debugName = "ParallaxHeightScratch1";
		scratch[1] = device->createTexture( desc );
		desc.debugName = "ParallaxHeightCoarse";
		coarse = device->createTexture( desc );
	}

	// grid levels, finest first, down to a few texels
	struct level_t
	{
		int width, height, lod;
	};
	idStaticList<level_t, 16> levels;
	{
		level_t level = { width, height, bumpLod };
		levels.Append( level );
		while( ( level.width > 8 || level.height > 8 ) && levels.Num() < levels.Max() )
		{
			level.width = Max( 1, level.width / 2 );
			level.height = Max( 1, level.height / 2 );
			level.lod++;
			levels.Append( level );
		}
	}

	const int iterations = ( r_parallaxDeriveIterations.GetInteger() + 1 ) & ~1;	// even, so each level ends in the texture it started in
	const float slopeLimit = r_parallaxDeriveSlopeLimit.GetFloat();

	// high pass: the solution of the level r_parallaxDeriveHighPass halvings below the finest is the
	// broad shape to take away at the end
	int coarseLevel = -1;
	if( r_parallaxDeriveHighPass.GetInteger() > 0 && levels.Num() > 1 )
	{
		coarseLevel = Min( r_parallaxDeriveHighPass.GetInteger(), levels.Num() - 1 );
	}

	int current = 0;
	commandList->clearTextureFloat( scratch[ current ], nvrhi::AllSubresources, nvrhi::Color( 0.0f ) );

	for( int l = levels.Num() - 1; l >= 0; l-- )
	{
		const level_t& level = levels[l];

		ParallaxDeriveConstants c = {};
		c.size[0] = level.width;
		c.size[1] = level.height;
		c.normalLod = float( Min( level.lod, int( bumpDesc.mipLevels ) - 1 ) );
		c.slopeLimit = slopeLimit;
		c.flipY = r_parallaxDeriveFlipY.GetBool() ? 1 : 0;

		// start from the coarser level's solution
		if( l < levels.Num() - 1 )
		{
			c.sourceSize[0] = levels[l + 1].width;
			c.sourceSize[1] = levels[l + 1].height;
			c.mode = 0;

			nvrhi::BindingSetDesc bindings;
			bindings.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
				nvrhi::BindingSetItem::Texture_SRV( 0, bumpTexture ),
				nvrhi::BindingSetItem::Texture_SRV( 1, scratch[ current ] ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
				nvrhi::BindingSetItem::Texture_UAV( 0, scratch[ current ^ 1 ] )
			};
			Dispatch( commandList, solve, bindings, &c, level.width, level.height );
			current ^= 1;
		}

		c.sourceSize[0] = level.width;
		c.sourceSize[1] = level.height;
		c.mode = 1;

		for( int i = 0; i < iterations; i++ )
		{
			nvrhi::BindingSetDesc bindings;
			bindings.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
				nvrhi::BindingSetItem::Texture_SRV( 0, bumpTexture ),
				nvrhi::BindingSetItem::Texture_SRV( 1, scratch[ current ] ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
				nvrhi::BindingSetItem::Texture_UAV( 0, scratch[ current ^ 1 ] )
			};
			Dispatch( commandList, solve, bindings, &c, level.width, level.height );
			current ^= 1;
		}

		if( l == coarseLevel )
		{
			nvrhi::TextureSlice slice;
			slice.width = level.width;
			slice.height = level.height;
			commandList->copyTexture( coarse, slice, scratch[ current ], slice );
		}
	}

	if( coarseLevel > 0 )
	{
		ParallaxDeriveConstants c = {};
		c.size[0] = width;
		c.size[1] = height;
		c.sourceSize[0] = levels[ coarseLevel ].width;
		c.sourceSize[1] = levels[ coarseLevel ].height;

		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
			nvrhi::BindingSetItem::Texture_SRV( 0, scratch[ current ] ),
			nvrhi::BindingSetItem::Texture_SRV( 1, coarse ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, scratch[ current ^ 1 ] )
		};
		Dispatch( commandList, highpass, bindings, &c, width, height );
		current ^= 1;
	}

	// the final texture, with its mips
	int numMips = 1;
	while( ( width >> numMips ) > 0 || ( height >> numMips ) > 0 )
	{
		numMips++;
	}

	nvrhi::TextureDesc finalDesc;
	finalDesc.width = width;
	finalDesc.height = height;
	finalDesc.mipLevels = numMips;
	finalDesc.format = nvrhi::Format::RG16_FLOAT;
	finalDesc.isUAV = true;
	finalDesc.initialState = nvrhi::ResourceStates::ShaderResource;
	finalDesc.keepInitialState = true;
	finalDesc.debugName = "ParallaxDerivedHeight";
	nvrhi::TextureHandle finalTexture = device->createTexture( finalDesc );
	if( !finalTexture )
	{
		return false;
	}

	ParallaxDeriveConstants c = {};
	c.size[0] = width;
	c.size[1] = height;

	// lowest and highest height
	const uint32 rangeInit[2] = { 0xffffffffu, 0u };
	commandList->writeBuffer( rangeBuffer, rangeInit, sizeof( rangeInit ) );
	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
			nvrhi::BindingSetItem::Texture_SRV( 0, scratch[ current ] ),
			nvrhi::BindingSetItem::RawBuffer_UAV( 0, rangeBuffer )
		};
		Dispatch( commandList, range, bindings, &c, width, height );
	}

	// normalised heights and the range
	{
		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
			nvrhi::BindingSetItem::Texture_SRV( 0, scratch[ current ] ),
			nvrhi::BindingSetItem::RawBuffer_SRV( 1, rangeBuffer ),
			nvrhi::BindingSetItem::Texture_UAV( 0, finalTexture, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) )
		};
		Dispatch( commandList, finish, bindings, &c, width, height );
	}

	// mips: the smallest holds the mean height the shaders measure depth from
	for( int mip = 1; mip < numMips; mip++ )
	{
		ParallaxDeriveConstants m = {};
		m.size[0] = Max( 1, width >> mip );
		m.size[1] = Max( 1, height >> mip );
		m.sourceSize[0] = Max( 1, width >> ( mip - 1 ) );
		m.sourceSize[1] = Max( 1, height >> ( mip - 1 ) );

		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::PushConstants( 0, sizeof( ParallaxDeriveConstants ) ),
			nvrhi::BindingSetItem::Texture_SRV( 0, finalTexture, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( mip - 1, 1, 0, 1 ) ),
			nvrhi::BindingSetItem::Texture_UAV( 0, finalTexture, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( mip, 1, 0, 1 ) )
		};
		Dispatch( commandList, downsample, bindings, &m, m.size[0], m.size[1] );
	}

	HeightMap& entry = heightMaps[ bumpImage ];
	entry.texture = finalTexture;
	entry.bumpTexture = bumpTexture;
	return true;
}

void ParallaxHeightPass::Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef )
{
	if( !initialized || viewDef == NULL )
	{
		return;
	}

	// derivation settings changed: derive everything again
	if( r_parallaxDeriveFlipY.IsModified() || r_parallaxDeriveSize.IsModified() || r_parallaxDeriveIterations.IsModified() || r_parallaxDeriveSlopeLimit.IsModified() || r_parallaxDeriveHighPass.IsModified() )
	{
		r_parallaxDeriveHighPass.ClearModified();
		r_parallaxDeriveFlipY.ClearModified();
		r_parallaxDeriveSize.ClearModified();
		r_parallaxDeriveIterations.ClearModified();
		r_parallaxDeriveSlopeLimit.ClearModified();
		heightMaps.clear();
	}

	int budget = r_parallaxDerivePerFrame.GetInteger();

	auto consider = [&]( const drawSurf_t* surf )
	{
		if( budget <= 0 || surf == NULL || surf->material == NULL )
		{
			return;
		}

		const idImage* bumpImage = surf->material->GetParallaxDeriveImage();
		if( bumpImage == NULL || !bumpImage->IsLoaded() )
		{
			return;
		}

		// done already, or failed for this version of the image
		auto it = heightMaps.find( bumpImage );
		if( it != heightMaps.end() && it->second.bumpTexture == ( nvrhi::ITexture* )const_cast<idImage*>( bumpImage )->GetTextureHandle() )
		{
			return;
		}

		if( Derive( commandList, bumpImage ) )
		{
			budget--;
		}
		else
		{
			// never try again this level
			HeightMap& entry = heightMaps[ bumpImage ];
			entry.texture = nullptr;
			entry.bumpTexture = ( nvrhi::ITexture* )const_cast<idImage*>( bumpImage )->GetTextureHandle();
		}
	};

	for( int i = 0; i < viewDef->numDrawSurfs; i++ )
	{
		consider( viewDef->drawSurfs[i] );
	}

	for( const viewLight_t* vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next )
	{
		for( const drawSurf_t* list : { vLight->globalInteractions, vLight->localInteractions } )
		{
			for( const drawSurf_t* surf = list; surf != NULL; surf = surf->nextOnLight )
			{
				consider( surf );
			}
		}
	}
}
