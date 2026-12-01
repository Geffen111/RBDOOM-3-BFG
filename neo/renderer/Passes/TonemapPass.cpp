/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
* Copyright (C) 2022-2025 Robert Beckebans (id Tech 4x integration)
* Copyright (C) 2026 Geffen111
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#include "precompiled.h"
#pragma hdrstop

#include "renderer/RenderCommon.h"
#include "TonemapPass.h"
#include "TonemapPass_cb.h"

#include <sys/DeviceManager.h>
extern DeviceManager* deviceManager;

// fork: tone curve choice and bloom
idCVar r_tonemap( "r_tonemap", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "tone curve: 0 = Reinhard + ACES (default), 1 = AgX (softer contrast, highlights go to white), 2 = Khronos PBR Neutral (keeps colours). 1 and 2 are matched to 0's mid grey", 0, 2 );
idCVar r_bloom( "r_bloom", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "bloom strength: how much of the blurred scene pyramid is blended in before tonemapping (0 = off, 0.04 = medium)", 0.0f, 0.5f );
idCVar r_bloomLevels( "r_bloomLevels", "6", CVAR_RENDERER | CVAR_INTEGER, "number of bloom pyramid levels below half resolution (more = wider glow)", 2, 10 );

struct BloomConstants
{
	idVec4 source;
	idVec4 sourceUV;
	idVec4 dest;
	idVec4 params;
};

// the grey curves of tonemapping.ps.hlsl: scaled luminance in, linear display light out
static float TonemapGreyDefault( float s, float whitePointInvSquared )
{
	const float m = ( s * ( 1.0f + s * whitePointInvSquared ) ) / ( 1.0f + s );
	return ( m * ( 2.51f * m + 0.03f ) ) / ( m * ( 2.43f * m + 0.59f ) + 0.14f );
}

static float TonemapGreyAgX( float s )
{
	const float minEV = -12.47393f;
	const float maxEV = 4.026069f;
	const float v = ( idMath::ClampFloat( minEV, maxEV, idMath::Log( Max( s, 1e-10f ) ) / idMath::Log( 2.0f ) ) - minEV ) / ( maxEV - minEV );
	const float v2 = v * v;
	const float v4 = v2 * v2;
	const float c = 15.5f * v4 * v2 - 40.14f * v4 * v + 31.96f * v4 - 6.868f * v2 * v + 0.4298f * v2 + 0.1191f * v - 0.00232f;
	return idMath::Pow( Max( c, 0.0f ), 2.2f );
}

static float TonemapGreyNeutral( float s )
{
	// a grey stays grey, so PBR Neutral's desaturation step does nothing here
	const float startCompression = 0.8f - 0.04f;
	const float offset = ( s < 0.08f ) ? s - 6.25f * s * s : 0.04f;
	const float c = s - offset;
	if( c < startCompression )
	{
		return c;
	}
	const float d = 1.0f - startCompression;
	return 1.0f - d * d / ( c + d - startCompression );
}

static float TonemapGrey( int curve, float s, float inputScale, float whitePointInvSquared )
{
	switch( curve )
	{
		case 1:
			return TonemapGreyAgX( s * inputScale );
		case 2:
			return TonemapGreyNeutral( s * inputScale );
		default:
			return TonemapGreyDefault( s, whitePointInvSquared );
	}
}

TonemapPass::TonemapPass()
	: isLoaded( false )
	, colorLut( nullptr )
	, colorLutSize( 0 )
	, commonPasses( nullptr )
	, pcEnabledHistogram( false )
	, pcEnabledExposure( false )
	, pcEnabledTonemap( false )
{
}

void TonemapPass::Init( nvrhi::DeviceHandle _device, CommonRenderPasses* _commonPasses, const CreateParameters& _params, nvrhi::IFramebuffer* _sampleFramebuffer )
{
	assert( _params.histogramBins <= 256 );

	device = _device;
	commonPasses = _commonPasses;

	auto histogramShaderInfo = ( _params.isTextureArray ) ? renderProgManager.GetProgramInfo( BUILTIN_HISTOGRAM_TEX_ARRAY_CS ) : renderProgManager.GetProgramInfo( BUILTIN_HISTOGRAM_CS );
	auto exposureShaderInfo = renderProgManager.GetProgramInfo( BUILTIN_EXPOSURE_CS );
	auto tonemapShaderInfo = renderProgManager.GetProgramInfo( BUILTIN_TONEMAPPING );

	histogramShader = histogramShaderInfo.cs;
	exposureShader = exposureShaderInfo.cs;
	tonemapShader = tonemapShaderInfo.ps;

	// Determine if push constants can be used
	size_t pcSize = sizeof( ToneMappingConstants );
	pcEnabledHistogram = histogramShaderInfo.usesPushConstants;
	pcEnabledExposure = exposureShaderInfo.usesPushConstants;
	pcEnabledTonemap = tonemapShaderInfo.usesPushConstants;

	if( !pcEnabledHistogram || !pcEnabledExposure || !pcEnabledTonemap )
	{
		nvrhi::BufferDesc constantBufferDesc;
		constantBufferDesc.byteSize = pcSize;
		constantBufferDesc.debugName = "ToneMappingConstants";
		constantBufferDesc.isConstantBuffer = true;
		constantBufferDesc.isVolatile = true;
		constantBufferDesc.maxVersions = _params.numConstantBufferVersions;
		toneMappingCb = device->createBuffer( constantBufferDesc );
	}

	nvrhi::BufferDesc storageBufferDesc;
	storageBufferDesc.byteSize = sizeof( uint ) * _params.histogramBins;
	storageBufferDesc.format = nvrhi::Format::R32_UINT;
	storageBufferDesc.canHaveUAVs = true;
	storageBufferDesc.debugName = "HistogramBuffer";
	storageBufferDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
	storageBufferDesc.keepInitialState = true;
	storageBufferDesc.canHaveTypedViews = true;
	histogramBuffer = device->createBuffer( storageBufferDesc );

	if( _params.exposureBufferOverride )
	{
		exposureBuffer = _params.exposureBufferOverride;
	}
	else
	{
		storageBufferDesc.byteSize = sizeof( uint );
		storageBufferDesc.format = nvrhi::Format::R32_UINT;
		storageBufferDesc.debugName = "ExposureBuffer";
		exposureBuffer = device->createBuffer( storageBufferDesc );
	}

	colorLut = globalImages->blackImage;

	if( _params.colorLUT )
	{
		int w = _params.colorLUT->GetOpts().width;
		int h = _params.colorLUT->GetOpts().height;

		colorLutSize = h;

		if( w != h * h )
		{
			common->Error( "Color LUT texture size must be: width = (n*n), height = (n)" );
			colorLutSize = 0.f;
		}
		else
		{
			colorLut = _params.colorLUT;
		}
	}

	// histogram pipeline
	{
		nvrhi::BindingLayoutDesc histogramLayout;
		histogramLayout.visibility = nvrhi::ShaderType::Compute;
		if( pcEnabledHistogram )
		{
			histogramLayout.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}
		else
		{
			histogramLayout.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}

		histogramBindingLayout = device->createBindingLayout( histogramLayout );

		nvrhi::ComputePipelineDesc computePipelineDesc;
		computePipelineDesc.CS = histogramShader;
		computePipelineDesc.bindingLayouts = { histogramBindingLayout };
		histogramPipeline = device->createComputePipeline( computePipelineDesc );
	}

	// exposure pipeline
	{
		nvrhi::BindingLayoutDesc layoutDesc;
		layoutDesc.visibility = nvrhi::ShaderType::Compute;
		if( pcEnabledExposure )
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}
		else
		{
			// Use volatile constant buffer for exposure
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_UAV( 0 )
			};
		}

		nvrhi::BindingSetDesc bindingSetDesc;
		if( pcEnabledExposure )
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, pcSize ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 0, histogramBuffer ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, exposureBuffer )
			};
		}
		else
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 0, histogramBuffer ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, exposureBuffer )
			};
		}
		exposureBindingLayout = device->createBindingLayout( layoutDesc );
		exposureBindingSet = device->createBindingSet( bindingSetDesc, exposureBindingLayout );

		nvrhi::ComputePipelineDesc computePipelineDesc;
		computePipelineDesc.CS = exposureShader;
		computePipelineDesc.bindingLayouts = { exposureBindingLayout };
		exposurePipeline = device->createComputePipeline( computePipelineDesc );
	}

	{
		nvrhi::BindingLayoutDesc layoutDesc;
		layoutDesc.visibility = nvrhi::ShaderType::Pixel;
		if( pcEnabledTonemap )
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::PushConstants( 0, pcSize ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 1 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
				nvrhi::BindingLayoutItem::Sampler( 0 )
			};
		}
		else
		{
			layoutDesc.bindings =
			{
				nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
				nvrhi::BindingLayoutItem::TypedBuffer_SRV( 1 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
				nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
				nvrhi::BindingLayoutItem::Sampler( 0 )
			};
		}
		renderBindingLayout = device->createBindingLayout( layoutDesc );

		nvrhi::GraphicsPipelineDesc pipelineDesc;
		pipelineDesc.primType = nvrhi::PrimitiveType::TriangleStrip;
		pipelineDesc.VS = tonemapShaderInfo.vs;
		pipelineDesc.PS = tonemapShaderInfo.ps;
		pipelineDesc.bindingLayouts = { renderBindingLayout };

		pipelineDesc.renderState.rasterState.setCullNone();
		pipelineDesc.renderState.depthStencilState.depthTestEnable = false;
		pipelineDesc.renderState.depthStencilState.stencilEnable = false;

		renderPipeline = device->createGraphicsPipeline( pipelineDesc, _sampleFramebuffer );
	}

	isLoaded = true;
}

void TonemapPass::Render(
	nvrhi::ICommandList* commandList,
	const ToneMappingParameters& params,
	const viewDef_t* viewDef,
	nvrhi::ITexture* sourceTexture,
	nvrhi::FramebufferHandle _targetFb )
{
	// fork: the bloom pyramid's top level, or black when bloom is off this view
	nvrhi::ITexture* bloomTexture = ( bloomActive && bloomUp ) ? bloomUp.Get() : globalImages->blackImage->GetTextureHandle().Get();

	size_t renderHash = std::hash<nvrhi::ITexture*>()( sourceTexture );
	nvrhi::BindingSetHandle renderBindingSet;
	for( int i = renderBindingHash.First( renderHash ); i != -1; i = renderBindingHash.Next( i ) )
	{
		nvrhi::BindingSetHandle bindingSet = renderBindingSets[i];
		if( sourceTexture == bindingSet->getDesc()->bindings[1].resourceHandle && bloomTexture == bindingSet->getDesc()->bindings[4].resourceHandle )
		{
			renderBindingSet = bindingSet;
			break;
		}
	}

	if( !renderBindingSet )
	{
		nvrhi::BindingSetDesc bindingSetDesc;
		if( pcEnabledTonemap )
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( ToneMappingConstants ) ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 1, exposureBuffer ),
				nvrhi::BindingSetItem::Texture_SRV( 2, colorLut->GetTextureHandle() ),
				nvrhi::BindingSetItem::Texture_SRV( 3, bloomTexture, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler )
			};
		}
		else
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_SRV( 1, exposureBuffer ),
				nvrhi::BindingSetItem::Texture_SRV( 2, colorLut->GetTextureHandle() ),
				nvrhi::BindingSetItem::Texture_SRV( 3, bloomTexture, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler )
			};
		}
		renderBindingSet = device->createBindingSet( bindingSetDesc, renderBindingLayout );
		renderBindingSets.Append( renderBindingSet );
		renderBindingHash.Add( renderHash, renderBindingSets.Num() - 1 );
	}

	{
		nvrhi::GraphicsState state;
		state.pipeline = renderPipeline;
		state.framebuffer = _targetFb;
		state.bindings = { renderBindingSet };
		nvrhi::Viewport viewport{ ( float )viewDef->viewport.x1,
								  ( float )viewDef->viewport.x2 + 1,
								  ( float )viewDef->viewport.y1,
								  ( float )viewDef->viewport.y2 + 1,
								  viewDef->viewport.zmin,
								  viewDef->viewport.zmax };
		state.viewport.addViewportAndScissorRect( viewport );

		bool enableColorLUT = params.enableColorLUT && colorLutSize > 0;

		ToneMappingConstants toneMappingConstants = {};
		toneMappingConstants.exposureScale = ::exp2f( r_exposure.GetFloat() );
		toneMappingConstants.whitePointInvSquared = 1.f / powf( params.whitePoint, 2.f );
		toneMappingConstants.minAdaptedLuminance = r_hdrMinLuminance.GetFloat();
		toneMappingConstants.maxAdaptedLuminance = r_hdrMaxLuminance.GetFloat();
		toneMappingConstants.sourceSlice = 0;
		toneMappingConstants.colorLUTTextureSize = enableColorLUT ? idVec2( colorLutSize * colorLutSize, colorLutSize ) : idVec2( 0.f, 0.f );
		toneMappingConstants.colorLUTTextureSizeInv = enableColorLUT ? 1.f / toneMappingConstants.colorLUTTextureSize : idVec2( 0.f, 0.f );

		// fork: the region the view covers, for the bloom lookup
		toneMappingConstants.viewOrigin = idVec2i( viewDef->viewport.x1, viewDef->viewport.y1 );
		toneMappingConstants.viewSize = idVec2i( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ), Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );

		// fork: tone curve; AgX and PBR Neutral get an input scale that puts a mid grey (0.18) where the
		// default curve puts it, so switching changes contrast and colour rather than brightness
		const int curve = enableColorLUT ? 0 : r_tonemap.GetInteger();
		float curveInputScale = 1.0f;
		if( curve != 0 )
		{
			const float target = TonemapGreyDefault( 0.18f, toneMappingConstants.whitePointInvSquared );
			float lo = 0.01f;
			float hi = 100.0f;
			for( int i = 0; i < 40; i++ )
			{
				const float mid = idMath::Sqrt( lo * hi );
				if( TonemapGrey( curve, 0.18f, mid, 0.0f ) < target )
				{
					lo = mid;
				}
				else
				{
					hi = mid;
				}
			}
			curveInputScale = idMath::Sqrt( lo * hi );
		}
		toneMappingConstants.postParams = idVec4( float( curve ), ( bloomActive && bloomUp ) ? r_bloom.GetFloat() : 0.0f,
										  1.0f / Max( 1, bloomLevels ), curveInputScale );

		// fork: HDR output. The shader keeps the SDR curve up to the knee (r_hdrKnee of SDR white)
		// and from there follows a shoulder with the same slope that levels off at the peak
		toneMappingConstants.hdrParams.Zero();
		toneMappingConstants.hdrParams2.Zero();
		if( R_HDROutput() )
		{
			extern idCVar r_hdrPaperWhite;
			extern idCVar r_hdrUIPaperWhite;
			extern idCVar r_hdrKnee;

			const float whitePointInvSquared = toneMappingConstants.whitePointInvSquared;
			auto sdrCurve = [whitePointInvSquared, curve, curveInputScale]( float s )
			{
				// the grey curve tonemapping.ps.hlsl applies (SDRCurve there)
				return TonemapGrey( curve, s, curveInputScale, whitePointInvSquared );
			};

			const float knee = r_hdrKnee.GetFloat();
			float lo = 0.0f;
			float hi = 1.0f;
			while( sdrCurve( hi ) < knee && hi < 1.0e6f )
			{
				hi *= 2.0f;
			}
			for( int i = 0; i < 40; i++ )
			{
				const float mid = 0.5f * ( lo + hi );
				if( sdrCurve( mid ) < knee )
				{
					lo = mid;
				}
				else
				{
					hi = mid;
				}
			}
			const float kneeIn = 0.5f * ( lo + hi );
			const float h = Max( kneeIn * 1.0e-3f, 1.0e-5f );
			const float slope = ( sdrCurve( kneeIn + h ) - sdrCurve( Max( kneeIn - h, 0.0f ) ) ) / ( kneeIn + h - Max( kneeIn - h, 0.0f ) );
			const float peak = Max( R_HDRPeakNits() / r_hdrPaperWhite.GetFloat(), knee + 0.1f );

			toneMappingConstants.hdrParams = idVec4( 1.0f, kneeIn, sdrCurve( kneeIn ), peak );
			toneMappingConstants.hdrParams2 = idVec4( slope, r_hdrPaperWhite.GetFloat() / r_hdrUIPaperWhite.GetFloat(), 0.0f, 0.0f );
		}

		if( !pcEnabledTonemap )
		{
			commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		commandList->setGraphicsState( state );

		if( pcEnabledTonemap )
		{
			commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		nvrhi::DrawArguments args;
		args.instanceCount = 1;
		args.vertexCount = 4;
		commandList->draw( args );
	}
}

void TonemapPass::SimpleRender( nvrhi::ICommandList* commandList, const ToneMappingParameters& params, const viewDef_t* viewDef, nvrhi::ITexture* sourceTexture, nvrhi::FramebufferHandle _fbHandle )
{
	commandList->beginMarker( "ToneMapping" );
	ResetHistogram( commandList );
	AddFrameToHistogram( commandList, viewDef, sourceTexture );
	ComputeExposure( commandList, params );
	bloomActive = RenderBloom( commandList, viewDef, sourceTexture );
	Render( commandList, params, viewDef, sourceTexture, _fbHandle );
	bloomActive = false;
	commandList->endMarker();
}

bool TonemapPass::InitBloom()
{
	if( bloomDownPipeline && bloomUpPipeline )
	{
		return true;
	}
	if( bloomFailed )
	{
		return false;
	}

	idList<shaderMacro_t> macros;
	bloomDownShader = renderProgManager.GetShader( renderProgManager.FindShader( "builtin/post/bloom_down", SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT ) );
	bloomUpShader = renderProgManager.GetShader( renderProgManager.FindShader( "builtin/post/bloom_up", SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT ) );
	if( !bloomDownShader || !bloomUpShader )
	{
		common->Warning( "Bloom: no compute shaders builtin/post/bloom_down and bloom_up" );
		bloomFailed = true;
		return false;
	}

	nvrhi::BindingLayoutDesc layoutDesc;
	layoutDesc.visibility = nvrhi::ShaderType::Compute;
	layoutDesc.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};
	bloomBindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { bloomBindingLayout };
	pipelineDesc.CS = bloomDownShader;
	bloomDownPipeline = device->createComputePipeline( pipelineDesc );
	pipelineDesc.CS = bloomUpShader;
	bloomUpPipeline = device->createComputePipeline( pipelineDesc );

	nvrhi::BufferDesc cbDesc;
	cbDesc.byteSize = sizeof( BloomConstants );
	cbDesc.debugName = "BloomConstants";
	cbDesc.isConstantBuffer = true;
	cbDesc.isVolatile = true;
	cbDesc.maxVersions = 256;
	bloomCb = device->createBuffer( cbDesc );

	if( !bloomDownPipeline || !bloomUpPipeline || !bloomCb )
	{
		common->Warning( "Bloom: could not create the pipelines" );
		bloomFailed = true;
		return false;
	}
	return true;
}

bool TonemapPass::RenderBloom( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, nvrhi::ITexture* sourceTexture )
{
	if( r_bloom.GetFloat() <= 0.0f || sourceTexture == nullptr || !InitBloom() )
	{
		return false;
	}

	const nvrhi::TextureDesc& sourceDesc = sourceTexture->getDesc();
	const int regionX = Max( 0, int( viewDef->viewport.x1 ) );
	const int regionY = Max( 0, int( viewDef->viewport.y1 ) );
	const int regionW = Min( int( sourceDesc.width ) - regionX, int( viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const int regionH = Min( int( sourceDesc.height ) - regionY, int( viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	if( regionW < 16 || regionH < 16 )
	{
		return false;
	}

	// level 0 is half the view; stop before a level gets smaller than 2 pixels
	const int width = Max( 1, regionW / 2 );
	const int height = Max( 1, regionH / 2 );
	int levels = 1;
	while( levels < r_bloomLevels.GetInteger() && ( Min( width, height ) >> levels ) >= 2 )
	{
		levels++;
	}
	if( levels < 2 )
	{
		return false;
	}

	if( !bloomDown || width != bloomWidth || height != bloomHeight || levels != bloomLevels )
	{
		nvrhi::TextureDesc desc;
		desc.width = width;
		desc.height = height;
		desc.mipLevels = levels;
		desc.format = nvrhi::Format::RGBA16_FLOAT;
		desc.isUAV = true;
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "BloomDown";
		bloomDown = device->createTexture( desc );
		desc.debugName = "BloomUp";
		bloomUp = device->createTexture( desc );
		bloomWidth = width;
		bloomHeight = height;
		bloomLevels = levels;

		// the old textures' sets go; the command lists that used them keep them alive until they ran
		bloomSets.Clear();
		bloomSourceSets.Clear();
		renderBindingSets.Clear();
		renderBindingHash.Clear();

		nvrhi::ITexture* black = globalImages->blackImage->GetTextureHandle();
		for( int level = 1; level < levels; level++ )
		{
			nvrhi::BindingSetDesc setDesc;
			setDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, bloomCb ),
				nvrhi::BindingSetItem::Texture_SRV( 0, bloomDown, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( level - 1, 1, 0, 1 ) ),
				nvrhi::BindingSetItem::Texture_SRV( 1, black ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler ),
				nvrhi::BindingSetItem::Texture_UAV( 0, bloomDown, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( level, 1, 0, 1 ) )
			};
			bloomSets.Append( device->createBindingSet( setDesc, bloomBindingLayout ) );
		}
		for( int level = levels - 2; level >= 0; level-- )
		{
			nvrhi::ITexture* smaller = ( level == levels - 2 ) ? bloomDown.Get() : bloomUp.Get();
			nvrhi::BindingSetDesc setDesc;
			setDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, bloomCb ),
				nvrhi::BindingSetItem::Texture_SRV( 0, smaller, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( level + 1, 1, 0, 1 ) ),
				nvrhi::BindingSetItem::Texture_SRV( 1, bloomDown, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( level, 1, 0, 1 ) ),
				nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler ),
				nvrhi::BindingSetItem::Texture_UAV( 0, bloomUp, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( level, 1, 0, 1 ) )
			};
			bloomSets.Append( device->createBindingSet( setDesc, bloomBindingLayout ) );
		}
	}

	nvrhi::BindingSetHandle sourceSet;
	for( int i = 0; i < bloomSourceSets.Num(); i++ )
	{
		if( bloomSourceSets[i]->getDesc()->bindings[1].resourceHandle == sourceTexture )
		{
			sourceSet = bloomSourceSets[i];
			break;
		}
	}
	if( !sourceSet )
	{
		nvrhi::BindingSetDesc setDesc;
		setDesc.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, bloomCb ),
			nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
			nvrhi::BindingSetItem::Texture_SRV( 1, globalImages->blackImage->GetTextureHandle() ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearClampSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, bloomDown, nvrhi::Format::UNKNOWN, nvrhi::TextureSubresourceSet( 0, 1, 0, 1 ) )
		};
		sourceSet = device->createBindingSet( setDesc, bloomBindingLayout );
		bloomSourceSets.Append( sourceSet );
	}

	commandList->beginMarker( "Bloom" );

	auto dispatch = [&]( nvrhi::IComputePipeline * pipeline, nvrhi::IBindingSet * set, const BloomConstants & constants, int w, int h )
	{
		commandList->writeBuffer( bloomCb, &constants, sizeof( constants ) );
		nvrhi::ComputeState state;
		state.pipeline = pipeline;
		state.bindings = { set };
		commandList->setComputeState( state );
		commandList->dispatch( ( w + 7 ) / 8, ( h + 7 ) / 8, 1 );
	};
	auto levelWidth = [&]( int level )
	{
		return Max( 1, width >> level );
	};
	auto levelHeight = [&]( int level )
	{
		return Max( 1, height >> level );
	};

	// downsamples: the view region of the source, then each level from the one above
	for( int level = 0; level < levels; level++ )
	{
		BloomConstants c;
		const int w = levelWidth( level );
		const int h = levelHeight( level );
		if( level == 0 )
		{
			c.source = idVec4( 1.0f / sourceDesc.width, 1.0f / sourceDesc.height, 0.0f, 0.0f );
			c.sourceUV = idVec4( float( regionW ) / sourceDesc.width, float( regionH ) / sourceDesc.height, float( regionX ) / sourceDesc.width, float( regionY ) / sourceDesc.height );
			c.params = idVec4( 1.0f, 1000.0f, 0.0f, 0.0f );
		}
		else
		{
			c.source = idVec4( 1.0f / levelWidth( level - 1 ), 1.0f / levelHeight( level - 1 ), 0.0f, 0.0f );
			c.sourceUV = idVec4( 1.0f, 1.0f, 0.0f, 0.0f );
			c.params = idVec4( 0.0f, 65000.0f, 0.0f, 0.0f );
		}
		c.dest = idVec4( float( w ), float( h ), 1.0f / w, 1.0f / h );
		dispatch( bloomDownPipeline, ( level == 0 ) ? sourceSet.Get() : bloomSets[level - 1].Get(), c, w, h );
	}

	// upsamples, smallest first
	for( int i = 0, level = levels - 2; level >= 0; i++, level-- )
	{
		BloomConstants c;
		const int w = levelWidth( level );
		const int h = levelHeight( level );
		c.source = idVec4( 1.0f / levelWidth( level + 1 ), 1.0f / levelHeight( level + 1 ), 0.0f, 0.0f );
		c.sourceUV = idVec4( 1.0f, 1.0f, 0.0f, 0.0f );
		c.dest = idVec4( float( w ), float( h ), 1.0f / w, 1.0f / h );
		c.params = idVec4( 1.0f, 65000.0f, 0.0f, 0.0f );
		dispatch( bloomUpPipeline, bloomSets[levels - 1 + i].Get(), c, w, h );
	}

	commandList->endMarker();
	return true;
}

void TonemapPass::ResetExposure( nvrhi::ICommandList* commandList, float initialExposure )
{
	uint32_t uintValue = *( uint32_t* )&initialExposure;
	commandList->clearBufferUInt( exposureBuffer, uintValue );
}

void TonemapPass::ResetHistogram( nvrhi::ICommandList* commandList )
{
	commandList->clearBufferUInt( histogramBuffer, 0 );
}

void TonemapPass::AddFrameToHistogram( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, nvrhi::ITexture* sourceTexture )
{
	size_t renderHash = std::hash<nvrhi::ITexture*>()( sourceTexture );
	nvrhi::BindingSetHandle bindingSet;
	for( int i = histogramBindingHash.First( renderHash ); i != -1; i = histogramBindingHash.Next( i ) )
	{
		nvrhi::BindingSetHandle foundSet = histogramBindingSets[i];
		if( sourceTexture == foundSet->getDesc()->bindings[1].resourceHandle )
		{
			bindingSet = foundSet;
			break;
		}
	}

	if( !bindingSet )
	{
		nvrhi::BindingSetDesc bindingSetDesc;
		if( pcEnabledHistogram )
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( ToneMappingConstants ) ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, histogramBuffer )
			};
		}
		else
		{
			bindingSetDesc.bindings =
			{
				nvrhi::BindingSetItem::ConstantBuffer( 0, toneMappingCb ),
				nvrhi::BindingSetItem::Texture_SRV( 0, sourceTexture ),
				nvrhi::BindingSetItem::TypedBuffer_UAV( 0, histogramBuffer )
			};
		}

		bindingSet = device->createBindingSet( bindingSetDesc, histogramBindingLayout );
		histogramBindingSets.Append( bindingSet );
		histogramBindingHash.Add( renderHash, histogramBindingSets.Num() - 1 );
	}

	nvrhi::ViewportState viewportState;
	nvrhi::Viewport viewport{ ( float )viewDef->viewport.x1,
							  ( float )viewDef->viewport.x2,
							  ( float )viewDef->viewport.y1,
							  ( float )viewDef->viewport.y2,
							  viewDef->viewport.zmin,
							  viewDef->viewport.zmax };
	viewportState.addViewportAndScissorRect( viewport );

	for( uint viewportIndex = 0; viewportIndex < viewportState.scissorRects.size(); viewportIndex++ )
	{
		ToneMappingConstants toneMappingConstants = {};
		toneMappingConstants.logLuminanceScale = 1.0f / ( r_hdrMinLuminance.GetFloat() - r_hdrMaxLuminance.GetFloat() );
		toneMappingConstants.logLuminanceBias = -r_hdrMinLuminance.GetFloat() * toneMappingConstants.logLuminanceScale;

		nvrhi::Rect& scissor = viewportState.scissorRects[viewportIndex];
		toneMappingConstants.viewOrigin = idVec2i( scissor.minX, scissor.minY );
		toneMappingConstants.viewSize = idVec2i( scissor.maxX - scissor.minX, scissor.maxY - scissor.minY );
		toneMappingConstants.sourceSlice = 0;

		if( !pcEnabledHistogram )
		{
			commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		nvrhi::ComputeState state;
		state.pipeline = histogramPipeline;
		state.bindings = { bindingSet };
		commandList->setComputeState( state );

		if( pcEnabledHistogram )
		{
			commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
		}

		idVec2i numGroups = ( toneMappingConstants.viewSize + idVec2i( 15, 15 ) ) / idVec2i( 16, 16 );
		commandList->dispatch( numGroups.x, numGroups.y, 1 );
	}
}

static const float maxLuminance = 4.0f;
static const float minLuminance = -10.0f;

void TonemapPass::ComputeExposure( nvrhi::ICommandList* commandList, const ToneMappingParameters& params )
{
	ToneMappingConstants toneMappingConstants = {};
	toneMappingConstants.logLuminanceScale = maxLuminance - minLuminance;
	toneMappingConstants.logLuminanceBias = minLuminance;
	toneMappingConstants.histogramLowPercentile = Min( 0.99f, Max( 0.f, params.histogramLowPercentile ) );
	toneMappingConstants.histogramHighPercentile = Min( 1.f, Max( toneMappingConstants.histogramLowPercentile, params.histogramHighPercentile ) );
	toneMappingConstants.eyeAdaptationSpeedUp = r_hdrAdaptionRate.GetFloat();
	toneMappingConstants.eyeAdaptationSpeedDown = r_hdrAdaptionRate.GetFloat() / 2.f;
	toneMappingConstants.minAdaptedLuminance = r_hdrMinLuminance.GetFloat();
	toneMappingConstants.maxAdaptedLuminance = r_hdrMaxLuminance.GetFloat();
	toneMappingConstants.frameTime = Sys_Milliseconds() / 1000.0f;

	if( !pcEnabledExposure )
	{
		commandList->writeBuffer( toneMappingCb, &toneMappingConstants, sizeof( toneMappingConstants ) );
	}

	nvrhi::ComputeState state;
	state.pipeline = exposurePipeline;
	state.bindings = { exposureBindingSet };
	commandList->setComputeState( state );

	if( pcEnabledExposure )
	{
		commandList->setPushConstants( &toneMappingConstants, sizeof( toneMappingConstants ) );
	}

	commandList->dispatch( 1 );
}