/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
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

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#include "global_inc.hlsl"
#include "renderParmSet1.inc.hlsl"


// *INDENT-OFF*
Texture2D t_MotionVectors : register( t0 VK_DESCRIPTOR_SET( 1 ) );
SamplerState samp0 : register( s0 VK_DESCRIPTOR_SET( 2 ) );

struct PS_IN
{
	float4 position : SV_Position;
	float2 texcoord0 : TEXCOORD0_centroid;
};

struct PS_OUT
{
	float4 color : SV_Target0;
};
// *INDENT-ON*

float3 HueToRGB( float h )
{
	float r = abs( h * 6.0 - 3.0 ) - 1.0;
	float g = 2.0 - abs( h * 6.0 - 2.0 );
	float b = 2.0 - abs( h * 6.0 - 4.0 );
	return saturate( float3( r, g, b ) );
}

// r_showMotionVectors: black = no motion, hue = direction, brightness = speed
// rpOverbright.x = motion length in pixels that maps to full brightness
void main( PS_IN fragment, out PS_OUT result )
{
	float2 mv = t_MotionVectors.Load( int3( int2( fragment.position.xy ), 0 ) ).xy;

	float len = length( mv );
	float fullScale = max( pc.rpOverbright.x, 0.001 );
	float brightness = saturate( sqrt( len / fullScale ) );

	float hue = atan2( mv.y, mv.x ) / ( 2.0 * 3.14159265 ) + 0.5;

	result.color = float4( HueToRGB( hue ) * brightness, 1.0 );
}
