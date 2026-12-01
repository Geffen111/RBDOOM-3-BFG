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

// Soft ray traced shadow denoiser, step 2: an a-trous blur (5x5 B-spline taps spaced by the step)
// that keeps to the pixel's surface: a neighbour counts as much as its depth fits the plane through
// the pixel, estimated from the depth gradient, so shadows do not bleed across edges.

#include "shadow_common.inc.hlsl"

Texture2D<float>	t_Input		: register( t0 );
Texture2D<float>	t_Depth		: register( t1 );
RWTexture2D<float>	u_Output	: register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	int2 pixel = int2( threadId.xy );
	if( any( float2( pixel ) >= g_Denoise.renderSize.xy ) )
	{
		return;
	}

	float center = t_Input[ pixel ];
	float depth = t_Depth[ pixel ];
	if( DenoiseSkip( depth ) )
	{
		u_Output[ pixel ] = center;
		return;
	}

	const float zNear = g_Denoise.viewOrigin.w;
	const int2 maxPixel = int2( g_Denoise.renderSize.xy ) - 1;
	float distance = LinearDistance( depth, zNear );

	// the depth gradient, from the neighbour nearer in depth on each axis
	float dl = LinearDistance( t_Depth[ clamp( pixel - int2( 1, 0 ), 0, maxPixel ) ], zNear );
	float dr = LinearDistance( t_Depth[ clamp( pixel + int2( 1, 0 ), 0, maxPixel ) ], zNear );
	float du = LinearDistance( t_Depth[ clamp( pixel - int2( 0, 1 ), 0, maxPixel ) ], zNear );
	float dd = LinearDistance( t_Depth[ clamp( pixel + int2( 0, 1 ), 0, maxPixel ) ], zNear );
	float gx = ( abs( dr - distance ) < abs( distance - dl ) ) ? dr - distance : distance - dl;
	float gy = ( abs( dd - distance ) < abs( distance - du ) ) ? dd - distance : distance - du;

	const int step = int( g_Denoise.params.z );
	const float kernel[3] = { 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
	float sum = 0.0;
	float weightSum = 0.0;
	[unroll]
	for( int y = -2; y <= 2; y++ )
	{
		[unroll]
		for( int x = -2; x <= 2; x++ )
		{
			int2 p = pixel + int2( x, y ) * step;
			if( any( p < 0 ) || any( p > maxPixel ) )
			{
				continue;
			}
			float d = LinearDistance( t_Depth[ p ], zNear );
			float expected = distance + gx * float( x * step ) + gy * float( y * step );
			float planeWeight = exp( -abs( d - expected ) / ( distance * 0.01 + 0.5 ) );
			float w = kernel[ abs( x ) ] * kernel[ abs( y ) ] * planeWeight;
			sum += t_Input[ p ] * w;
			weightSum += w;
		}
	}

	u_Output[ pixel ] = sum / max( weightSum, 1e-6 );
}
