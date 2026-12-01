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

// Ray traced reflections: what the trace, light and composite passes share. Matches
// RTReflectionConstants in RTReflectionsPass.h.

#include "global_inc.hlsl"

struct RTReflectionConstants
{
	float4	viewOrigin;			// xyz, w = r_rtReflectionsMaxRoughness
	float4	viewForward;		// xyz, w = zNear
	float4	viewRight;			// xyz scaled by tan( fov_x / 2 ), w = 1 to sample the lobe, 0 for mirror rays only
	float4	viewUp;				// xyz scaled by tan( fov_y / 2 ), w = probe radiance scale for misses
	float4	renderSize;			// width, height, 1 / width, 1 / height
	float4	params;				// x = frame, y = screen reuse, z = r_rtReflectionsIntensity, w = r_rtReflectionsDebug
	float4	params2;			// x = ray length, y = shadow rays at hits, z = irradiance probe scale at hits, w = cone spread per unit
	float4	lightProjectionS;
	float4	lightProjectionT;
	float4	lightProjectionQ;
	float4	lightFalloffS;
	float4	lightColor;			// rgb, w = 1 for an ambient light (no N.L, no shadow)
	float4	lightOrigin;		// xyz, w = trace a shadow ray
	float4	params3;			// x = see glass and glows (r_rtReflectionsGlass)
};

ConstantBuffer<RTReflectionConstants> g_Reflect : register( b0 );

// hit buffer flags, in the albedo target's alpha
#define HIT_NONE		0.0		// no ray from this pixel
#define HIT_MISS		1.0		// the ray left the scene
#define HIT_LIGHT		2.0		// a hit for the light passes to shade
#define HIT_DONE		3.0		// a hit shaded already (the lit scene seen on screen)

// world position of a pixel centre at a depth buffer value; RBDOOM's infinite far plane projection
// stores window z = 0.999 - zNear / distance along the view direction
float3 ReflectWorldPosition( float2 pixel, float depth )
{
	float2 ndc = ( pixel + 0.5 ) * g_Reflect.renderSize.zw * 2.0 - 1.0;
	float3 ray = g_Reflect.viewForward.xyz + g_Reflect.viewRight.xyz * ndc.x - g_Reflect.viewUp.xyz * ndc.y;
	float distance = g_Reflect.viewForward.w / max( 0.999 - depth, 1e-6 );
	return g_Reflect.viewOrigin.xyz + ray * distance;
}

// the pixel a world position projects to, false if behind the eye
bool ReflectScreenPosition( float3 position, out float2 screen )
{
	float3 offset = position - g_Reflect.viewOrigin.xyz;
	float distance = dot( offset, g_Reflect.viewForward.xyz );
	screen = 0.0;
	if( distance <= g_Reflect.viewForward.w )
	{
		return false;
	}
	float2 ndc;
	ndc.x = dot( offset, g_Reflect.viewRight.xyz ) / ( dot( g_Reflect.viewRight.xyz, g_Reflect.viewRight.xyz ) * distance );
	ndc.y = -dot( offset, g_Reflect.viewUp.xyz ) / ( dot( g_Reflect.viewUp.xyz, g_Reflect.viewUp.xyz ) * distance );
	screen = ( ndc * 0.5 + 0.5 ) * g_Reflect.renderSize.xy;
	return true;
}

uint PcgHash( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}

float2 ReflectNoise( uint2 pixel, uint frame, uint salt )
{
	uint seed = PcgHash( pixel.x + PcgHash( pixel.y + PcgHash( frame * 3u + salt ) ) );
	uint second = PcgHash( seed );
	return float2( seed >> 8, second >> 8 ) * ( 1.0 / 16777216.0 );
}
