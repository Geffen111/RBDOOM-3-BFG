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

// Bloom, downsample: the 13 tap filter from Jimenez, "Next Generation Post Processing in Call of
// Duty: Advanced Warfare" (SIGGRAPH 2014): five overlapping 2x2 box averages, the centre one weighted
// 0.5 and the four corner ones 0.125. The first level weights each box by 1 / (1 + luma) (Karis
// average) so single bright pixels don't flicker into large blobs.

#include "bloom_common.inc.hlsl"

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( float2( threadId.xy ) >= g_Bloom.dest.xy ) )
	{
		return;
	}

	const float2 uv = ( float2( threadId.xy ) + 0.5 ) * g_Bloom.dest.zw * g_Bloom.sourceUV.xy + g_Bloom.sourceUV.zw;
	const float2 t = g_Bloom.source.xy;

	float3 a = BloomSample( uv + t * float2( -2, -2 ) );
	float3 b = BloomSample( uv + t * float2( 0, -2 ) );
	float3 c = BloomSample( uv + t * float2( 2, -2 ) );
	float3 d = BloomSample( uv + t * float2( -2, 0 ) );
	float3 e = BloomSample( uv );
	float3 f = BloomSample( uv + t * float2( 2, 0 ) );
	float3 g = BloomSample( uv + t * float2( -2, 2 ) );
	float3 h = BloomSample( uv + t * float2( 0, 2 ) );
	float3 i = BloomSample( uv + t * float2( 2, 2 ) );
	float3 j = BloomSample( uv + t * float2( -1, -1 ) );
	float3 k = BloomSample( uv + t * float2( 1, -1 ) );
	float3 l = BloomSample( uv + t * float2( -1, 1 ) );
	float3 m = BloomSample( uv + t * float2( 1, 1 ) );

	float3 box[5];
	box[0] = ( j + k + l + m ) * 0.25;
	box[1] = ( a + b + d + e ) * 0.25;
	box[2] = ( b + c + e + f ) * 0.25;
	box[3] = ( d + e + g + h ) * 0.25;
	box[4] = ( e + f + h + i ) * 0.25;

	const float weight[5] = { 0.5, 0.125, 0.125, 0.125, 0.125 };
	float3 sum = 0.0;
	float weights = 0.0;
	[unroll]
	for( int n = 0; n < 5; n++ )
	{
		float w = weight[n];
		if( g_Bloom.params.x > 0.0 )
		{
			w /= 1.0 + BloomLuma( box[n] );
		}
		sum += box[n] * w;
		weights += w;
	}

	u_Dest[ threadId.xy ] = float4( sum / weights, 1.0 );
}
