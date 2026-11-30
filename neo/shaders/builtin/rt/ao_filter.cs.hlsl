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

// Ray traced ambient occlusion, step 2: a depth and normal aware blur of the traced occlusion into
// the ambient occlusion target the ambient pass reads (the one SSAO writes otherwise), with
// r_rtaoPower applied after it. Neighbours on another surface (a depth jump or a different normal)
// do not count, so the blur keeps edges.

#include "ao_common.inc.hlsl"

Texture2D<float>					t_Occlusion			: register( t0 );	// from the trace
Texture2D<float>					t_Depth				: register( t1 );
Texture2D<float4>					t_NormalRoughness	: register( t2 );

RWTexture2D<float>					u_AmbientOcclusion	: register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	int2 pixel = int2( threadId.xy );
	if( any( float2( pixel ) >= g_AO.renderSize.xy ) )
	{
		return;
	}

	float centre = t_Occlusion[ pixel ];
	const int radius = int( g_AO.params.z );
	float depth = t_Depth[ pixel ];
	float3 normal = t_NormalRoughness[ pixel ].xyz;

	float result = centre;
	if( radius > 0 && depth < 1.0 && depth >= AO_DEPTH_HACK_LIMIT && dot( normal, normal ) >= 0.25 )
	{
		normal = normalize( normal );
		float distance = AOViewDistance( depth );
		float tolerance = distance * g_AO.params2.x;

		float sum = 0.0;
		float weights = 0.0;
		int2 size = int2( g_AO.renderSize.xy );
		for( int y = -radius; y <= radius; y++ )
		{
			for( int x = -radius; x <= radius; x++ )
			{
				int2 p = clamp( pixel + int2( x, y ), int2( 0, 0 ), size - 1 );
				float d = t_Depth[ p ];
				float3 n = t_NormalRoughness[ p ].xyz;
				if( d >= 1.0 || d < AO_DEPTH_HACK_LIMIT || dot( n, n ) < 0.25 )
				{
					continue;
				}
				float depthWeight = saturate( 1.0 - abs( AOViewDistance( d ) - distance ) / tolerance );
				float normalWeight = pow( saturate( dot( normalize( n ), normal ) ), 8.0 );
				// a soft tent, so the far taps count less
				float spatial = ( float( radius + 1 ) - abs( float( x ) ) ) * ( float( radius + 1 ) - abs( float( y ) ) );
				float w = depthWeight * normalWeight * spatial;
				sum += t_Occlusion[ p ] * w;
				weights += w;
			}
		}
		result = ( weights > 1e-4 ) ? sum / weights : centre;
	}

	u_AmbientOcclusion[ pixel ] = pow( saturate( result ), g_AO.viewRight.w );
}
