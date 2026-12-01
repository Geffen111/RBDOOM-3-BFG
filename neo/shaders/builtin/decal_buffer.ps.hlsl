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

// Decal surface detail (see lighting/decal_detail.inc.hlsl): one blend-only decal stage drawn into the
// decal buffer, premultiplied (blend ONE, ONE_MINUS_SRC_ALPHA). The stage's texture and colour give the
// coverage the way its blend mode darkens the surface; the coverage is taken as height, raised
// for blood and sunk for everything else, and written as a gradient per screen pixel.

#include "global_inc.hlsl"
#include "renderParmSet4.inc.hlsl"

// *INDENT-OFF*
Texture2D	 t_BaseColor	: register( t0 VK_DESCRIPTOR_SET( 1 ) );
SamplerState s_Sampler		: register( s0 VK_DESCRIPTOR_SET( 2 ) );

struct PS_IN {
	float4 position		: SV_POSITION;
	float3 texcoord0	: TEXCOORD0_centroid;
	float4 color		: COLOR0;
};

struct PS_OUT {
	float4 color : SV_Target0;
};
// *INDENT-ON*

// rpAlphaTest: y = blend mode (0 darkens by the colour, 1 multiplies by it, 2 blends by alpha),
// z = height at full coverage in game units (negative sinks), w = roughness offset at full coverage
float DecalCoverage( float4 texel, float4 color )
{
	float4 c = sRGBAToLinearRGBA( texel ) * color;
	float luma = dot( c.rgb, float3( 0.2126, 0.7152, 0.0722 ) );

	if( pc.rpAlphaTest.y < 0.5 )
	{
		return saturate( luma );
	}
	else if( pc.rpAlphaTest.y < 1.5 )
	{
		return saturate( 1.0 - luma );
	}
	return saturate( c.a );
}

void main( in PS_IN fragment, out PS_OUT result )
{
	float2 uv = fragment.texcoord0.xy;

	float width, height;
	t_BaseColor.GetDimensions( width, height );
	float lod = max( t_BaseColor.CalculateLevelOfDetail( s_Sampler, uv ), 0.0 );
	float2 texel = exp2( lod ) / float2( width, height );

	float c0 = DecalCoverage( t_BaseColor.Sample( s_Sampler, uv ), fragment.color );
	float cU = DecalCoverage( t_BaseColor.Sample( s_Sampler, uv + float2( texel.x, 0.0 ) ), fragment.color );
	float cV = DecalCoverage( t_BaseColor.Sample( s_Sampler, uv + float2( 0.0, texel.y ) ), fragment.color );

	// height gradient along the decal's u and v, then per screen pixel
	float hU = ( cU - c0 ) / texel.x * pc.rpAlphaTest.z;
	float hV = ( cV - c0 ) / texel.y * pc.rpAlphaTest.z;
	float2 uvX = ddx( uv );
	float2 uvY = ddy( uv );
	float2 gradient = float2( hU * uvX.x + hV * uvX.y, hU * uvY.x + hV * uvY.y );

	result.color = float4( gradient, pc.rpAlphaTest.w * c0, c0 );
}
