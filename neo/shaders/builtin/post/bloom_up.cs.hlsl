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

// Bloom, upsample: a 3x3 tent filter over the next smaller level (t_Source), added to this level's
// downsample (t_Add). Run from the smallest level up, the top level holds the sum of every level's
// blur; the tonemap pass divides it by the level count and blends it in.

#include "bloom_common.inc.hlsl"

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( float2( threadId.xy ) >= g_Bloom.dest.xy ) )
	{
		return;
	}

	const float2 uv = ( float2( threadId.xy ) + 0.5 ) * g_Bloom.dest.zw;
	const float2 t = g_Bloom.source.xy * g_Bloom.params.x;

	float3 sum = BloomSample( uv ) * 4.0;
	sum += ( BloomSample( uv + t * float2( 0, -1 ) ) + BloomSample( uv + t * float2( -1, 0 ) ) +
			 BloomSample( uv + t * float2( 1, 0 ) ) + BloomSample( uv + t * float2( 0, 1 ) ) ) * 2.0;
	sum += BloomSample( uv + t * float2( -1, -1 ) ) + BloomSample( uv + t * float2( 1, -1 ) ) +
		   BloomSample( uv + t * float2( -1, 1 ) ) + BloomSample( uv + t * float2( 1, 1 ) );

	u_Dest[ threadId.xy ] = float4( sum / 16.0 + t_Add[ threadId.xy ].rgb, 1.0 );
}
