/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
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

#pragma pack_matrix(row_major)

#include "vulkan.hlsli"
#include "tonemapping_cb.h"

// *INDENT-OFF*
#if SOURCE_ARRAY
Texture2DArray t_Source : register(t0);
#else
Texture2D t_Source : register(t0);
#endif
Buffer<uint> t_Exposure : register(t1);

Texture2D t_ColorLUT : register(t2);
Texture2D t_Bloom : register(t3);	// fork: the bloom pyramid's top level
SamplerState s_ColorLUTSampler : register(s0);

#if USE_PUSH_CONSTANTS
VK_PUSH_CONSTANT ConstantBuffer<ToneMappingConstants> g_ToneMapping : register( b0 );
#else
cbuffer c_ToneMapping : register( b0 )
{
    ToneMappingConstants g_ToneMapping;
};
#endif
// *INDENT-ON*

float3 ACESFilm( float3 x )
{
	float a = 2.51;
	float b = 0.03;
	float c = 2.43;
	float d = 0.59;
	float e = 0.14;
	return saturate( ( x * ( a * x + b ) ) / ( x * ( c * x + d ) + e ) );
}

float Luminance( float3 color )
{
	return 0.2126 * color.r + 0.7152 * color.g + 0.0722 * color.b;
}

// fork: ACESFilm without the final clamp, for HDR output (it levels off at 2.51 / 2.43)
float3 ACESFilmHDR( float3 x )
{
	float a = 2.51;
	float b = 0.03;
	float c = 2.43;
	float d = 0.59;
	float e = 0.14;
	x = max( x, 0.0 );
	return ( x * ( a * x + b ) ) / ( x * ( c * x + d ) + e );
}

// fork: the luminance ConvertToLDR scales a colour by, after exposure and before its curve
float ScaledLuminance( float3 color )
{
	float adaptedLuminance = asfloat( t_Exposure[0] );
	if( adaptedLuminance <= 0 )
	{
		adaptedLuminance = g_ToneMapping.minAdaptedLuminance;
	}
	return g_ToneMapping.exposureScale * Luminance( color ) / adaptedLuminance;
}

// fork: AgX, Troy Sobotka's display transform, in the minimal form Benjamin Wrensch published (a
// sixth order fit of the default contrast curve, as also used by three.js). Input is linear
// BT.709, output linear display light.
float3 AgXContrast( float3 x )
{
	float3 x2 = x * x;
	float3 x4 = x2 * x2;
	return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 AgX( float3 color )
{
	const float minEV = -12.47393;
	const float maxEV = 4.026069;
	// inset: each row sums to 1, so greys stay grey
	float3 v = float3(
				   dot( color, float3( 0.842479062253094, 0.0784335999999992, 0.0792237451477643 ) ),
				   dot( color, float3( 0.0423282422610123, 0.878468636469772, 0.0791661274605434 ) ),
				   dot( color, float3( 0.0423756549057051, 0.0784336, 0.879142973793104 ) ) );
	v = clamp( log2( max( v, 1e-10 ) ), minEV, maxEV );
	v = ( v - minEV ) / ( maxEV - minEV );
	v = AgXContrast( v );
	// outset
	v = float3(
			dot( v, float3( 1.19687900512017, -0.0980208811401368, -0.0990297440797205 ) ),
			dot( v, float3( -0.0528968517574562, 1.15190312990417, -0.0989611768448433 ) ),
			dot( v, float3( -0.0529716355144438, -0.0980434501171241, 1.15107367264116 ) ) );
	return pow( max( v, 0.0 ), 2.2 );
}

float AgXGrey( float s )
{
	const float minEV = -12.47393;
	const float maxEV = 4.026069;
	float v = ( clamp( log2( max( s, 1e-10 ) ), minEV, maxEV ) - minEV ) / ( maxEV - minEV );
	return pow( max( AgXContrast( v.xxx ).x, 0.0 ), 2.2 );
}

// fork: Khronos PBR Neutral (Khronos 3D Commerce, 2024): identity below about 0.76, then a soft
// shoulder that also desaturates towards white so bright colours keep their hue
float3 PBRNeutral( float3 color )
{
	const float startCompression = 0.8 - 0.04;
	const float desaturation = 0.15;

	float x = min( color.r, min( color.g, color.b ) );
	float offset = ( x < 0.08 ) ? x - 6.25 * x * x : 0.04;
	color -= offset;

	float peak = max( color.r, max( color.g, color.b ) );
	if( peak < startCompression )
	{
		return color;
	}

	const float d = 1.0 - startCompression;
	float newPeak = 1.0 - d * d / ( peak + d - startCompression );
	color *= newPeak / peak;

	float g = 1.0 - 1.0 / ( desaturation * ( peak - newPeak ) + 1.0 );
	return lerp( color, newPeak.xxx, g );
}

float PBRNeutralGrey( float s )
{
	return PBRNeutral( s.xxx ).x;
}

// fork: the SDR curve of a grey of scaled luminance s (ConvertToLDR, then ACESFilm), and the HDR
// curve: the same up to the knee, then a shoulder with the same slope that levels off at the peak
float SDRCurve( float s )
{
	if( g_ToneMapping.postParams.x == 1 )
	{
		return AgXGrey( s * g_ToneMapping.postParams.w );
	}
	if( g_ToneMapping.postParams.x == 2 )
	{
		return PBRNeutralGrey( s * g_ToneMapping.postParams.w );
	}
	float mapped = ( s * ( 1 + s * g_ToneMapping.whitePointInvSquared ) ) / ( 1 + s );
	return ACESFilmHDR( mapped.xxx ).x;
}

float HDRCurve( float s, float sdr )
{
	const float kneeIn = g_ToneMapping.hdrParams.y;
	const float kneeOut = g_ToneMapping.hdrParams.z;
	const float peak = g_ToneMapping.hdrParams.w;
	const float slope = g_ToneMapping.hdrParams2.x;
	if( s <= kneeIn )
	{
		return sdr;
	}
	float room = peak - kneeOut;
	return kneeOut + room * ( 1.0 - exp( -slope * ( s - kneeIn ) / room ) );
}

float3 ConvertToLDR( float3 color )
{
	float srcLuminance = Luminance( color );

	if( srcLuminance <= 0 )
	{
		return 0;
	}

	float adaptedLuminance = asfloat( t_Exposure[0] );
	if( adaptedLuminance <= 0 )
	{
		adaptedLuminance = g_ToneMapping.minAdaptedLuminance;
	}

	float scaledLuminance = g_ToneMapping.exposureScale * srcLuminance / adaptedLuminance;
	float mappedLuminance = ( scaledLuminance * ( 1 + scaledLuminance * g_ToneMapping.whitePointInvSquared ) ) / ( 1 + scaledLuminance );

	return color * ( mappedLuminance / srcLuminance );
}

float3 ApplyColorLUT( float3 color )
{
	const float size = g_ToneMapping.colorLUTTextureSize.y;

	color = saturate( color );

	float r = color.r * ( size - 1 ) + 0.5;
	float g = color.g * ( size - 1 ) + 0.5;

	float b = color.b * ( size - 1 );

	float2 uv1 = float2( ( floor( b ) + 0 ) * size + r, g ) * g_ToneMapping.colorLUTTextureSizeInv.xy;
	float2 uv2 = float2( ( floor( b ) + 1 ) * size + r, g ) * g_ToneMapping.colorLUTTextureSizeInv.xy;

	float3 c1 = t_ColorLUT.SampleLevel( s_ColorLUTSampler, uv1, 0 ).rgb;
	float3 c2 = t_ColorLUT.SampleLevel( s_ColorLUTSampler, uv2, 0 ).rgb;

	return lerp( c1, c2, frac( b ) );
}


void main(
	in float4 pos : SV_Position,
	in float2 uv : UV,
	out float4 o_rgba : SV_Target )
{
#if SOURCE_ARRAY
	float4 HdrColor = t_Source[uint3( pos.xy, g_ToneMapping.sourceSlice )];
#else
	float4 HdrColor = t_Source[pos.xy];
#endif

	// fork: bloom, blended in before exposure, so it is part of the scene light the curve maps
	if( g_ToneMapping.postParams.y > 0 )
	{
		float2 bloomUV = ( pos.xy - float2( g_ToneMapping.viewOrigin ) ) / float2( g_ToneMapping.viewSize );
		float3 bloom = t_Bloom.SampleLevel( s_ColorLUTSampler, bloomUV, 0 ).rgb * g_ToneMapping.postParams.z;
		HdrColor.rgb = lerp( max( HdrColor.rgb, 0.0 ), bloom, g_ToneMapping.postParams.y );
	}

	o_rgba.a = HdrColor.a;

	if( g_ToneMapping.postParams.x != 0 && g_ToneMapping.colorLUTTextureSize.x <= 0 )
	{
		// fork: AgX or PBR Neutral on the exposed colour, without the Reinhard step
		float adaptedLuminance = asfloat( t_Exposure[0] );
		if( adaptedLuminance <= 0 )
		{
			adaptedLuminance = g_ToneMapping.minAdaptedLuminance;
		}
		float3 exposed = max( HdrColor.rgb, 0.0 ) * ( g_ToneMapping.exposureScale * g_ToneMapping.postParams.w / adaptedLuminance );
		o_rgba.rgb = ( g_ToneMapping.postParams.x == 1 ) ? AgX( exposed ) : PBRNeutral( exposed );
	}
	else
	{
		o_rgba.rgb = ConvertToLDR( HdrColor.rgb );

		if( g_ToneMapping.colorLUTTextureSize.x > 0 )
		{
			o_rgba.rgb = ApplyColorLUT( o_rgba.rgb );
		}
		else if( g_ToneMapping.hdrParams.x > 0 )
		{
			o_rgba.rgb = ACESFilmHDR( o_rgba.rgb );
		}
		else
		{
			// Tonemapping curve is applied after exposure.
			o_rgba.rgb = ACESFilm( o_rgba.rgb );
		}
	}

	// fork: HDR output. Past the knee, scale the SDR result by how much brighter the HDR curve is
	// than the SDR one at this pixel's luminance, so highlights go on up to the display's peak while
	// the rest keeps the SDR look; then from scene paper white to GUI paper white units
	if( g_ToneMapping.hdrParams.x > 0 )
	{
		float s = ScaledLuminance( HdrColor.rgb );
		float sdr = SDRCurve( s );
		float hdr = HDRCurve( s, sdr );
		o_rgba.rgb *= ( ( sdr > 1e-5 ) ? hdr / sdr : 1.0 ) * g_ToneMapping.hdrParams2.y;
		o_rgba.rgb = max( o_rgba.rgb, 0.0 );
	}

	// Gamma correction since we are not rendering to an sRGB render target.
	const float hdrGamma = 2.2;
	float gamma = 1.0 / hdrGamma;
	o_rgba.r = pow( o_rgba.r, gamma );
	o_rgba.g = pow( o_rgba.g, gamma );
	o_rgba.b = pow( o_rgba.b, gamma );
}
