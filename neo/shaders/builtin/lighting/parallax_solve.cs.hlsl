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

// Parallax height derivation: one coarse-to-fine step, either upsampling the coarser level as the
// starting guess or relaxing the current level with one Jacobi iteration.

#include "parallax_derive.inc.hlsl"

Texture2D				t_Normal	: register( t0 );	// the material's bump map (DXT5, x in alpha, y in green)
Texture2D<float>		t_Source	: register( t1 );	// heights: the coarser level, or this level's last iteration
SamplerState			s_Wrap		: register( s0 );

VK_IMAGE_FORMAT( "r32f" ) RWTexture2D<float> u_Height : register( u0 );

// dh/du and dh/dv at a texel of this level, decoded like the interaction shaders decode the normal
float2 Slope( int2 p )
{
	p = WrapTexel( p, g_Derive.size );
	float2 uv = ( float2( p ) + 0.5 ) / float2( g_Derive.size );
	float4 bump = t_Normal.SampleLevel( s_Wrap, uv, g_Derive.normalLod );

	float3 n;
	n.xy = bump.wy - 0.5;
	n.z = sqrt( max( 0.25 - dot( n.xy, n.xy ), 1e-4 ) );

	float2 slope = -n.xy / n.z;
	if( g_Derive.flipY != 0 )
	{
		slope.y = -slope.y;
	}
	return clamp( slope, -g_Derive.slopeLimit, g_Derive.slopeLimit );
}

float SourceHeight( int2 p )
{
	return t_Source[ WrapTexel( p, g_Derive.sourceSize ) ];
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const int2 p = int2( threadId.xy );
	if( any( p >= g_Derive.size ) )
	{
		return;
	}

	float h;

	if( g_Derive.mode == 0 )
	{
		// bilinear, wrapping, from the coarser level
		float2 src = ( float2( p ) + 0.5 ) * float2( g_Derive.sourceSize ) / float2( g_Derive.size ) - 0.5;
		int2 i0 = int2( floor( src ) );
		float2 f = src - float2( i0 );

		float top = lerp( SourceHeight( i0 ), SourceHeight( i0 + int2( 1, 0 ) ), f.x );
		float bottom = lerp( SourceHeight( i0 + int2( 0, 1 ) ), SourceHeight( i0 + int2( 1, 1 ) ), f.x );
		h = lerp( top, bottom, f.y );
	}
	else
	{
		const float w = float( g_Derive.size.x );
		const float hgt = float( g_Derive.size.y );

		float divergence = ( Slope( p + int2( 1, 0 ) ).x - Slope( p - int2( 1, 0 ) ).x ) * w * 0.5 +
						   ( Slope( p + int2( 0, 1 ) ).y - Slope( p - int2( 0, 1 ) ).y ) * hgt * 0.5;

		float horizontal = SourceHeight( p - int2( 1, 0 ) ) + SourceHeight( p + int2( 1, 0 ) );
		float vertical = SourceHeight( p - int2( 0, 1 ) ) + SourceHeight( p + int2( 0, 1 ) );

		h = ( w * w * horizontal + hgt * hgt * vertical - divergence ) / ( 2.0 * w * w + 2.0 * hgt * hgt );
	}

	u_Height[ p ] = h;
}
