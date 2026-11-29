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

// Parallax height derivation: the lowest and highest height, for the normalisation.

#include "parallax_derive.inc.hlsl"

Texture2D<float>		t_Height	: register( t0 );
RWByteAddressBuffer		u_Range		: register( u0 );	// ordered uint min, max

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const int2 p = int2( threadId.xy );
	const bool inside = all( p < g_Derive.size );

	uint value = inside ? OrderedUint( t_Height[ p ] ) : 0u;
	uint lowest = WaveActiveMin( inside ? value : 0xffffffffu );
	uint highest = WaveActiveMax( value );

	if( WaveIsFirstLane() )
	{
		uint previous;
		u_Range.InterlockedMin( 0, lowest, previous );
		u_Range.InterlockedMax( 4, highest, previous );
	}
}
