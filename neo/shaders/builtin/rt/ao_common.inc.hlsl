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

// Ray traced ambient occlusion: what the trace and filter passes share. Matches RTAOConstants in
// RTAOPass.h.

#include "global_inc.hlsl"

struct RTAOConstants
{
	float4	viewOrigin;			// xyz, w = ray length (r_rtaoRadius)
	float4	viewForward;		// xyz, w = zNear
	float4	viewRight;			// xyz scaled by tan( fov_x / 2 ), w = r_rtaoPower
	float4	viewUp;				// xyz scaled by tan( fov_y / 2 ), w = rays per pixel
	float4	renderSize;			// width, height, 1 / width, 1 / height
	float4	params;				// x = frame, y = r_rtaoDebug, z = filter radius in pixels, w = instance mask
	float4	params2;			// x = filter depth tolerance (fraction of distance), yzw unused
};

ConstantBuffer<RTAOConstants> g_AO : register( b0 );

// the weapon and other depth hacked surfaces store a quarter of their window z, so they reconstruct
// to within a few units of the eye; real surfaces never come that close (the player's clip box keeps
// walls 16 units away)
#define AO_DEPTH_HACK_LIMIT		0.5

// world position of a pixel centre at a depth buffer value; RBDOOM's infinite far plane projection
// stores window z = 0.999 - zNear / distance along the view direction
float3 AOWorldPosition( float2 pixel, float depth )
{
	float2 ndc = ( pixel + 0.5 ) * g_AO.renderSize.zw * 2.0 - 1.0;
	float3 ray = g_AO.viewForward.xyz + g_AO.viewRight.xyz * ndc.x - g_AO.viewUp.xyz * ndc.y;
	float distance = g_AO.viewForward.w / max( 0.999 - depth, 1e-6 );
	return g_AO.viewOrigin.xyz + ray * distance;
}

// distance along the view direction
float AOViewDistance( float depth )
{
	return g_AO.viewForward.w / max( 0.999 - depth, 1e-6 );
}

uint AOHash( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}
