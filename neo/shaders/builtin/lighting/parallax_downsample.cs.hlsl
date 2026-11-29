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

// Parallax height derivation: the next mip of the final height map, a 2x2 average.

#include "parallax_derive.inc.hlsl"

Texture2D<float2>		t_Source	: register( t0 );

VK_IMAGE_FORMAT( "rg16f" ) RWTexture2D<float2> u_Dest : register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const int2 p = int2( threadId.xy );
	if( any( p >= g_Derive.size ) )
	{
		return;
	}

	const int2 last = g_Derive.sourceSize - 1;
	const int2 s = p * 2;

	float2 sum = t_Source[ min( s, last ) ] + t_Source[ min( s + int2( 1, 0 ), last ) ] +
				 t_Source[ min( s + int2( 0, 1 ), last ) ] + t_Source[ min( s + int2( 1, 1 ), last ) ];

	u_Dest[ p ] = sum * 0.25;
}
