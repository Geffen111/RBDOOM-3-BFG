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

// Soft ray traced shadow denoiser, step 1: accumulate one light's raw shadow samples over time.
// Last frame's result for this light is reprojected with the camera, dropped where the scene there
// was at another depth, and clamped to the spread of this frame's samples around the pixel.

#include "shadow_common.inc.hlsl"

Texture2D<float>	t_Mask			: register( t0 );
Texture2D<float>	t_Depth			: register( t1 );
Texture2D<float>	t_History		: register( t2 );
Texture2D<float>	t_PrevDepth		: register( t3 );
RWTexture2D<float>	u_Output		: register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	int2 pixel = int2( threadId.xy );
	if( any( float2( pixel ) >= g_Denoise.renderSize.xy ) )
	{
		return;
	}

	float raw = t_Mask[ pixel ];
	float depth = t_Depth[ pixel ];
	if( DenoiseSkip( depth ) )
	{
		u_Output[ pixel ] = raw;
		return;
	}

	// the new samples' mean and spread around the pixel, over the same surface
	const float zNear = g_Denoise.viewOrigin.w;
	float distance = LinearDistance( depth, zNear );
	float sum = 0.0, sumSq = 0.0, count = 0.0;
	[unroll]
	for( int y = -2; y <= 2; y++ )
	{
		[unroll]
		for( int x = -2; x <= 2; x++ )
		{
			int2 p = clamp( pixel + int2( x, y ), int2( 0, 0 ), int2( g_Denoise.renderSize.xy ) - 1 );
			float d = LinearDistance( t_Depth[ p ], zNear );
			if( abs( d - distance ) < distance * 0.05 )
			{
				float v = t_Mask[ p ];
				sum += v;
				sumSq += v * v;
				count += 1.0;
			}
		}
	}
	float mean = sum / max( count, 1.0 );
	float sigma = sqrt( max( sumSq / max( count, 1.0 ) - mean * mean, 0.0 ) );

	float result = mean;
	if( g_Denoise.prevOrigin.w > 0.0 )
	{
		// where this point was on screen last frame
		float3 world = DenoiseWorldPosition( float2( pixel ), distance );
		float3 offset = world - g_Denoise.prevOrigin.xyz;
		float prevDistance = dot( offset, g_Denoise.prevForward.xyz );
		if( prevDistance > g_Denoise.prevForward.w )
		{
			float2 ndc;
			ndc.x = dot( offset, g_Denoise.prevRight.xyz ) / ( dot( g_Denoise.prevRight.xyz, g_Denoise.prevRight.xyz ) * prevDistance );
			ndc.y = -dot( offset, g_Denoise.prevUp.xyz ) / ( dot( g_Denoise.prevUp.xyz, g_Denoise.prevUp.xyz ) * prevDistance );
			float2 prevPixel = ( ndc * 0.5 + 0.5 ) * g_Denoise.renderSize.xy;
			int2 prevIndex = int2( floor( prevPixel ) );
			if( all( prevIndex >= 0 ) && all( float2( prevIndex ) < g_Denoise.renderSize.xy ) )
			{
				float seen = LinearDistance( t_PrevDepth[ prevIndex ], g_Denoise.prevForward.w );
				if( abs( seen - prevDistance ) < prevDistance * g_Denoise.params.w + 1.0 )
				{
					float history = t_History[ prevIndex ];
					float spread = g_Denoise.params.y * sigma + 0.02;
					history = clamp( history, mean - spread, mean + spread );
					result = lerp( history, raw, g_Denoise.params.x );
				}
			}
		}
	}

	u_Output[ pixel ] = saturate( result );
}
