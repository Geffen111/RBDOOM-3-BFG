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

// Parallax height derivation: removes the broad bulges and tilts from a derived height map.
//
// A normal map whose slopes do not add up around the tiled texture (most of Doom 3's, as they were
// baked per panel) integrates to heights with large, smooth bowls and ramps under the real relief.
// Parallax mapping turns those into displacements that grow across the surface, so straight seams
// bend. A coarse grid level's solution (r_parallaxDeriveHighPass halvings down) is that broad shape;
// subtracting its bilinear upsample keeps only the relief finer than that grid.

#include "parallax_derive.inc.hlsl"

Texture2D<float>		t_Height	: register( t0 );	// the full size solution
Texture2D<float>		t_Coarse	: register( t1 );	// the coarse level's solution, sourceSize texels
SamplerState			s_Wrap		: register( s0 );	// unused, the solve pass's layout

VK_IMAGE_FORMAT( "r32f" ) RWTexture2D<float> u_Height : register( u0 );

float CoarseHeight( int2 p )
{
	return t_Coarse[ WrapTexel( p, g_Derive.sourceSize ) ];
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const int2 p = int2( threadId.xy );
	if( any( p >= g_Derive.size ) )
	{
		return;
	}

	// bilinear, wrapping, as the solve pass upsamples a level
	float2 src = ( float2( p ) + 0.5 ) * float2( g_Derive.sourceSize ) / float2( g_Derive.size ) - 0.5;
	int2 i0 = int2( floor( src ) );
	float2 f = src - float2( i0 );

	float top = lerp( CoarseHeight( i0 ), CoarseHeight( i0 + int2( 1, 0 ) ), f.x );
	float bottom = lerp( CoarseHeight( i0 + int2( 0, 1 ) ), CoarseHeight( i0 + int2( 1, 1 ) ), f.x );

	u_Height[ p ] = t_Height[ p ] - lerp( top, bottom, f.y );
}
