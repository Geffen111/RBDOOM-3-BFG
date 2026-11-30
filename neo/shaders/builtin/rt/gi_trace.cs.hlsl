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

// Ray traced light grid refresh, step 1: the rays of this frame's probes in one area.
//
// Each probe sends params.y rays over the whole sphere (GIRayDirection). A hit stores its position,
// normal and albedo for the light passes, with a start of what its material gives off plus what the
// area's light grid already lends it (the previous bounces, params.w), so light keeps bouncing
// from update to update. A ray that hits the back of a surface means the probe sits in or behind a
// wall: it adds nothing. Alpha tested surfaces let rays through their holes.

#include "gi_common.inc.hlsl"

#define RT_GEOMETRY_TABLE_REGISTER		t3
#define RT_MATERIAL_TABLE_REGISTER		t4
#define RT_MATERIAL_SAMPLER_REGISTER	s0
#include "rt_tables.inc.hlsl"

StructuredBuffer<RTGIProbeJob>		t_Jobs			: register( t0 );
Texture2D<float4>					t_Atlas			: register( t1 );	// the area's light grid as it stands
RaytracingAccelerationStructure		t_Scene			: register( t2 );
SamplerState						s_LinearClamp	: register( s1 );

RWTexture2D<float4>					u_HitPosition	: register( u0 );	// world xyz, w = hit distance, -1 for a miss
RWTexture2D<float4>					u_HitNormal		: register( u1 );
RWTexture2D<float4>					u_HitAlbedo		: register( u2 );	// rgb, a = GI_HIT_*
RWTexture2D<float4>					u_Radiance		: register( u3 );	// light leaving the hit towards the probe

void Store( uint2 slot, float4 position, float3 normal, float3 albedo, float flag, float3 radiance )
{
	u_HitPosition[ slot ] = position;
	u_HitNormal[ slot ] = float4( normal, 0.0 );
	u_HitAlbedo[ slot ] = float4( albedo, flag );
	u_Radiance[ slot ] = float4( radiance, 0.0 );
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	uint rayIndex = threadId.x;
	uint numRays = uint( g_GI.params.y );
	if( rayIndex >= numRays || float( threadId.y ) >= g_GI.jobs.y )
	{
		return;
	}

	uint jobIndex = uint( g_GI.jobs.x ) + threadId.y;
	uint2 slot = uint2( rayIndex, jobIndex );
	RTGIProbeJob job = t_Jobs[ jobIndex ];

	float3 R = GIRayDirection( rayIndex, numRays );

	RayDesc ray;
	ray.Origin = job.position.xyz;
	ray.Direction = R;
	ray.TMin = 1.0;
	ray.TMax = g_GI.params.z;

	RayQuery < RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
	query.TraceRayInline( t_Scene, RAY_FLAG_NONE, 0xFF, ray );
	while( query.Proceed() )
	{
		if( query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE )
		{
			RTGeometry candidate = t_Geometries[ query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex() ];
			if( RTAlphaTest( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics() ) )
			{
				query.CommitNonOpaqueTriangleHit();
			}
		}
	}

	if( query.CommittedStatus() != COMMITTED_TRIANGLE_HIT )
	{
		Store( slot, float4( 0.0, 0.0, 0.0, -1.0 ), 0.0, 0.0, GI_HIT_MISS, 0.0 );
		return;
	}

	float hitDistance = query.CommittedRayT();
	float3 hitPosition = ray.Origin + R * hitDistance;

	RTGeometry geometry = t_Geometries[ query.CommittedInstanceContributionToHitGroupIndex() + query.CommittedGeometryIndex() ];
	RTMaterial material = t_Materials[ geometry.material ];
	RTSurface surface = RTLoadSurface( geometry, query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics() );

	float3x4 objectToWorld = query.CommittedObjectToWorld3x4();
	float3 normal = normalize( mul( ( float3x3 ) objectToWorld, surface.normal ) );
	float3 geometricNormal = normalize( mul( ( float3x3 ) objectToWorld, surface.geometricNormal ) );

	// the back of a one sided surface: the probe is inside or behind the wall it hit. The vertex
	// normal tells the sides apart; the triangle's own normal follows Doom 3's clockwise winding,
	// which points it into the surface
	bool twoSided = ( material.flags & RT_MATERIAL_TWO_SIDED ) != 0;
	if( dot( normal, R ) > 0.0 && !twoSided )
	{
		Store( slot, float4( hitPosition, hitDistance ), 0.0, 0.0, GI_HIT_NONE, 0.0 );
		return;
	}

	// face the ray
	if( dot( geometricNormal, R ) > 0.0 )
	{
		geometricNormal = -geometricNormal;
	}
	if( dot( normal, geometricNormal ) < 0.0 )
	{
		normal = -normal;
	}

	// a wide cone: a probe's rays each stand for a large patch, so the textures' small mips will do
	float coneWidth = hitDistance * 2.0 * rsqrt( float( numRays ) );
	float cosine = max( dot( normal, -R ), 0.05 );

	float3 albedo = material.diffuseColor.rgb;
	if( any( albedo > 0.0 ) )
	{
		float2 texcoord = RTStageTexcoord( surface.texcoord, material.diffuseS, material.diffuseT );
		float lod = RTTextureLod( material.diffuseTexture, surface.texelArea, coneWidth, cosine );
		albedo *= RTDecodeColor( RTSampleTexture( material.diffuseTexture, texcoord, lod ), ( material.flags & RT_MATERIAL_DIFFUSE_YCOCG ) != 0 );
	}

	float3 emissive = 0.0;
	if( material.flags & RT_MATERIAL_EMISSIVE )
	{
		float2 texcoord = RTStageTexcoord( surface.texcoord, material.emissiveS, material.emissiveT );
		float lod = RTTextureLod( material.emissiveTexture, surface.texelArea, coneWidth, cosine );
		emissive = material.emissiveColor.rgb * RTDecodeColor( RTSampleTexture( material.emissiveTexture, texcoord, lod ), ( material.flags & RT_MATERIAL_EMISSIVE_YCOCG ) != 0 );
	}

	// the light that reached the hit by earlier bounces, from the grid as it stands
	float3 bounced = 0.0;
	if( g_GI.gridOrigin.w > 0.0 && any( albedo > 0.0 ) )
	{
		bounced = albedo * GISampleGrid( t_Atlas, s_LinearClamp, hitPosition + normal * 2.0, normal ) * g_GI.params.w;
	}

	Store( slot, float4( hitPosition, hitDistance ), normal, albedo, GI_HIT_LIGHT, emissive + bounced );
}
