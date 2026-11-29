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

// Parallax height derivation: the height map the lighting shaders read, r = height normalised to
// 0 .. 1 (white = highest), g = the full height range in bump map texture units.

#include "parallax_derive.inc.hlsl"

Texture2D<float>		t_Height	: register( t0 );
ByteAddressBuffer		t_Range		: register( t1 );

VK_IMAGE_FORMAT( "rg16f" ) RWTexture2D<float2> u_Final : register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const int2 p = int2( threadId.xy );
	if( any( p >= g_Derive.size ) )
	{
		return;
	}

	float lowest = FromOrderedUint( t_Range.Load( 0 ) );
	float highest = FromOrderedUint( t_Range.Load( 4 ) );
	float range = highest - lowest;

	float h = ( range > 1e-7 ) ? saturate( ( t_Height[ p ] - lowest ) / range ) : 0.5;
	u_Final[ p ] = float2( h, range );
}
