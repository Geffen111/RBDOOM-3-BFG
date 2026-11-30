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

// Ray traced light grid refresh, step 3: one thread group per probe of an area turns its rays'
// light into the irradiance of each texel of its tile (border included), the cosine weighted
// average of the rays round the texel's direction, and blends it into the atlas with what was there
// (jobs.z of the old stays). That is the irradiance over pi a white surface facing that way gets,
// as the bake stores it. A probe whose rays mostly hit the backs of surfaces sits in a wall: it is
// stored black, which the ambient shader skips as the bake's probes in walls.

#include "gi_common.inc.hlsl"

#define GI_MAX_RAYS		256

StructuredBuffer<RTGIProbeJob>		t_Jobs			: register( t0 );
Texture2D<float4>					t_Radiance		: register( t1 );
Texture2D<float4>					t_HitAlbedo		: register( t2 );	// a = GI_HIT_*

RWTexture2D<float4>					u_Atlas			: register( u0 );

groupshared float4	s_Rays[ GI_MAX_RAYS ];		// rgb = radiance, a = 1 for a ray that counts
groupshared uint	s_Backfaces;
groupshared uint	s_Misses;

[numthreads( GI_PROBE_SIZE, GI_PROBE_SIZE, 1 )]
void main( uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID, uint groupIndex : SV_GroupIndex )
{
	uint jobIndex = uint( g_GI.jobs.x ) + groupId.x;
	uint numRays = min( uint( g_GI.params.y ), GI_MAX_RAYS );

	if( groupIndex == 0 )
	{
		s_Backfaces = 0;
		s_Misses = 0;
	}
	GroupMemoryBarrierWithGroupSync();

	for( uint r = groupIndex; r < numRays; r += GI_PROBE_SIZE * GI_PROBE_SIZE )
	{
		uint2 slot = uint2( r, jobIndex );
		float flag = t_HitAlbedo[ slot ].a;
		bool backface = ( flag == GI_HIT_NONE );
		if( backface )
		{
			InterlockedAdd( s_Backfaces, 1 );
		}
		if( flag == GI_HIT_MISS )
		{
			InterlockedAdd( s_Misses, 1 );
		}
		s_Rays[ r ] = float4( t_Radiance[ slot ].rgb, backface ? 0.0 : 1.0 );
	}
	GroupMemoryBarrierWithGroupSync();

	RTGIProbeJob job = t_Jobs[ jobIndex ];
	uint2 texel = job.tile.xy + threadId.xy;

	bool inWall = float( s_Backfaces ) > 0.25 * float( numRays );
	float3 irradiance = 0.0;
	if( !inWall )
	{
		float3 direction = GITexelDirection( threadId.xy );
		float3 sum = 0.0;
		float weight = 0.0;
		for( uint i = 0; i < numRays; i++ )
		{
			float w = max( 0.0, dot( direction, GIRayDirection( i, numRays ) ) ) * s_Rays[ i ].a;
			sum += s_Rays[ i ].rgb * w;
			weight += w;
		}
		irradiance = ( weight > 0.0 ) ? sum / weight * g_GI.jobs.w : 0.0;
	}

	float3 result = 0.0;
	if( !inWall )
	{
		float3 previous = u_Atlas[ texel ].rgb;
		// a probe that was in a wall (black) takes the new light at once
		float keep = ( previous.r + previous.g + previous.b < 0.0001 ) ? 0.0 : g_GI.jobs.z;
		// and a lit one never reads as one in a wall, even in the dark
		result = max( lerp( irradiance, previous, keep ), 1e-4 );
	}
	// r_rtgiDebug 1: what the probe's rays found, red = backs of surfaces, green = hits, blue = misses
	if( g_GI.gridSize.w == 1.0 )
	{
		float backs = float( s_Backfaces ) / float( numRays );
		float misses = float( s_Misses ) / float( numRays );
		result = float3( backs, 1.0 - backs - misses, misses ) * 0.25 + 0.001;
	}
	// r_rtgiDebug 2: the new irradiance alone, not blended with the old
	else if( g_GI.gridSize.w == 2.0 )
	{
		result = max( irradiance, 1e-4 );
	}
	u_Atlas[ texel ] = float4( result, 1.0 );
}
