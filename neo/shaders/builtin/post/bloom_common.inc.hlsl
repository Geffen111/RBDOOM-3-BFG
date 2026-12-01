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

// Bloom pyramid, shared by the down- and upsample passes (BloomPass in TonemapPass.cpp).

#include "vulkan.hlsli"

struct BloomConstants
{
	float4	source;		// xy = 1 / source texture size, zw = 0
	float4	sourceUV;	// xy = uv scale, zw = uv offset: destination uv -> source texture uv
	float4	dest;		// xy = destination size, zw = 1 / destination size
	float4	params;		// x = 1: Karis average (first downsample), y = firefly clamp; upsample: x = tent radius in source texels
};

cbuffer c_Bloom : register( b0 )
{
	BloomConstants g_Bloom;
};

Texture2D<float4>		t_Source	: register( t0 );
Texture2D<float4>		t_Add		: register( t1 );	// upsample: the downsampled level this one adds to
SamplerState			s_Linear	: register( s0 );
RWTexture2D<float4>		u_Dest		: register( u0 );

float3 BloomSample( float2 uv )
{
	float3 c = t_Source.SampleLevel( s_Linear, uv, 0 ).rgb;
	// NaN, negative and runaway values would spread over the whole pyramid
	c = select( c == c, c, 0.0 );
	return clamp( c, 0.0, g_Bloom.params.y );
}

float BloomLuma( float3 c )
{
	return dot( c, float3( 0.2126, 0.7152, 0.0722 ) );
}
