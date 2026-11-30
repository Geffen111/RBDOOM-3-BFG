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

// Ray traced light grid refresh (RTGIPass): what the copy, trace, light and integrate passes share.
// Matches RTGIConstants and RTGIProbeJob in RTGIPass.h.
//
// The light grid of an area is an atlas of probes, each a 16 x 16 tile holding the irradiance it
// receives as an octahedral map (14 x 14 inside a one texel border), laid out as
// builtin/lighting/ambient_lightgrid_IBL reads it: tile ( x + z * boundsX, y ) for grid point
// ( x, y, z ), and texel t of a tile at octahedral coordinate ( t - 0.5 ) / 14 in 0 .. 1.

#include "global_inc.hlsl"

struct RTGIConstants
{
	float4	params;				// x = frame, y = rays per probe, z = ray length, w = how much of the grid's own light a hit passes on (bounces)
	float4	jobs;				// x = first job, y = job count, z = hysteresis (how much of the old irradiance stays), w = intensity
	float4	gridOrigin;			// xyz: the area's light grid; w = 1 to sample the grid at hits
	float4	gridSize;			// xyz, w = r_rtgiDebug
	float4	gridBounds;			// xyz
	float4	atlasSize;			// width, height, 1 / width, 1 / height
	float4	rotation0;			// this frame's random rotation of the ray pattern, rows
	float4	rotation1;
	float4	rotation2;
	float4	lightProjectionS;
	float4	lightProjectionT;
	float4	lightProjectionQ;
	float4	lightFalloffS;
	float4	lightColor;			// rgb, w = 1 for an ambient light (no N.L, no shadow)
	float4	lightOrigin;		// xyz, w = trace a shadow ray
};

ConstantBuffer<RTGIConstants> g_GI : register( b0 );

struct RTGIProbeJob
{
	float4	position;			// world xyz of the probe
	uint4	tile;				// x, y = the tile's top left texel in the atlas
};

// hit buffer flags, in the albedo target's alpha (the reflection passes' values)
#define GI_HIT_NONE		0.0		// no ray, or the ray hit the back of a surface (the probe is in a wall)
#define GI_HIT_MISS		1.0		// the ray left the scene
#define GI_HIT_LIGHT	2.0		// a hit for the light passes to shade

#define GI_PROBE_SIZE		16
#define GI_PROBE_INSIDE		14

// ray i of n: a spherical Fibonacci point, turned by this frame's rotation so the probes see a new
// set of directions every update
float3 GIRayDirection( uint i, uint n )
{
	const float goldenAngle = 2.39996323;
	float z = 1.0 - ( 2.0 * float( i ) + 1.0 ) / float( n );
	float r = sqrt( saturate( 1.0 - z * z ) );
	float phi = goldenAngle * float( i );
	float3 d = float3( r * cos( phi ), r * sin( phi ), z );
	return normalize( float3( dot( g_GI.rotation0.xyz, d ), dot( g_GI.rotation1.xyz, d ), dot( g_GI.rotation2.xyz, d ) ) );
}

// the direction a texel of a probe tile stands for; border texels take the direction across the
// octahedron's fold, so filtering over the border blends with the right neighbour
float3 GITexelDirection( uint2 texel )
{
	float2 oct = ( ( float2( texel ) + 0.5 - 1.0 ) / float( GI_PROBE_INSIDE ) ) * 2.0 - 1.0;
	if( abs( oct.x ) > 1.0 )
	{
		oct.x = sign( oct.x ) * ( 2.0 - abs( oct.x ) );
		oct.y = -oct.y;
	}
	if( abs( oct.y ) > 1.0 )
	{
		oct.y = sign( oct.y ) * ( 2.0 - abs( oct.y ) );
		oct.x = -oct.x;
	}
	return octDecode( oct );
}

// the grid's irradiance at a point, as builtin/lighting/ambient_lightgrid_IBL samples it: the eight
// surrounding probes' octahedral maps in the normal's direction, trilinearly weighted, leaving out
// probes inside walls (black)
float3 GISampleGrid( Texture2D<float4> atlas, SamplerState linearClamp, float3 position, float3 normal )
{
	int3 bounds = int3( g_GI.gridBounds.xyz );
	float2 oct01 = ( octEncode( normal ) + 1.0 ) * 0.5;

	int3 base;
	float3 frac;
	float3 local = position - g_GI.gridOrigin.xyz;
	for( int j = 0; j < 3; j++ )
	{
		float v = max( 0.0, local[j] / g_GI.gridSize[j] );
		base[j] = int( floor( v ) );
		frac[j] = v - base[j];
		base[j] = clamp( base[j], 0, bounds[j] - 1 );
	}

	float3 irradiance = 0.0;
	float total = 0.0;
	for( int i = 0; i < 8; i++ )
	{
		int3 corner = base;
		float factor = 1.0;
		for( int k = 0; k < 3; k++ )
		{
			if( ( i >> k ) & 1 )
			{
				factor *= frac[k];
				corner[k] = min( corner[k] + 1, bounds[k] - 1 );
			}
			else
			{
				factor *= 1.0 - frac[k];
			}
		}

		float2 tile = float2( corner.x + corner.z * bounds.x, corner.y ) * GI_PROBE_SIZE;
		float2 texel = tile + 1.0 + oct01 * GI_PROBE_INSIDE;
		float3 color = atlas.SampleLevel( linearClamp, texel * g_GI.atlasSize.zw, 0 ).rgb;
		if( color.r + color.g + color.b < 0.0001 )
		{
			continue;
		}
		irradiance += color * factor;
		total += factor;
	}

	return ( total > 0.0001 ) ? irradiance / total : 0.0;
}
