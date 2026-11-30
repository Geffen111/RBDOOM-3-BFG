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

// Ray traced ambient occlusion, step 1: a few short cosine distributed rays per pixel.
//
// Each ray that hits something within r_rtaoRadius occludes by how close the hit is, so a corner
// darkens most where the surfaces meet. The pattern changes every frame; the filter pass, TAA and
// Ray Reconstruction average it. Alpha tested surfaces are tested against their texture, so grates
// only occlude where they are solid.

#include "ao_common.inc.hlsl"

#define RT_GEOMETRY_TABLE_REGISTER		t3
#define RT_MATERIAL_TABLE_REGISTER		t4
#define RT_MATERIAL_SAMPLER_REGISTER	s0
#define RT_TABLES_ALPHA_TEST_ONLY
#include "rt_tables.inc.hlsl"

Texture2D<float>					t_Depth				: register( t0 );
Texture2D<float4>					t_NormalRoughness	: register( t1 );	// world normal, linear roughness
RaytracingAccelerationStructure		t_Scene				: register( t2 );

RWTexture2D<float>					u_Occlusion			: register( u0 );	// 1 = open, 0 = fully occluded

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	uint2 pixel = threadId.xy;
	if( any( float2( pixel ) >= g_AO.renderSize.xy ) )
	{
		return;
	}

	float depth = t_Depth[ pixel ];
	float3 guideNormal = t_NormalRoughness[ pixel ].xyz;

	// sky, unlit and translucent pixels have no normal; the weapon's depth is not where it is
	if( depth >= 1.0 || depth < AO_DEPTH_HACK_LIMIT || dot( guideNormal, guideNormal ) < 0.25 )
	{
		u_Occlusion[ pixel ] = 1.0;
		return;
	}

	float3 P = AOWorldPosition( float2( pixel ), depth );
	float3 toEye = g_AO.viewOrigin.xyz - P;
	float eyeDistance = length( toEye );
	float3 V = toEye / max( eyeDistance, 1e-4 );
	float3 N = normalize( guideNormal );

	// the surface's real plane, from the depth of the neighbours on the side nearest in depth (so an
	// edge does not bend it): the rays leave from just above it, since the normal mapped guide normal
	// can point into the geometry
	float3 surfacePlane;
	{
		float2 size = g_AO.renderSize.xy;
		float2 right = min( float2( pixel ) + float2( 1.0, 0.0 ), size - 1.0 );
		float2 left = max( float2( pixel ) - float2( 1.0, 0.0 ), 0.0 );
		float2 down = min( float2( pixel ) + float2( 0.0, 1.0 ), size - 1.0 );
		float2 upper = max( float2( pixel ) - float2( 0.0, 1.0 ), 0.0 );
		float3 pr = AOWorldPosition( right, t_Depth[ uint2( right ) ] );
		float3 pl = AOWorldPosition( left, t_Depth[ uint2( left ) ] );
		float3 pd = AOWorldPosition( down, t_Depth[ uint2( down ) ] );
		float3 pu = AOWorldPosition( upper, t_Depth[ uint2( upper ) ] );
		float3 dx = ( length( pr - P ) < length( P - pl ) ) ? pr - P : P - pl;
		float3 dy = ( length( pd - P ) < length( P - pu ) ) ? pd - P : P - pu;
		surfacePlane = cross( dx, dy );
		float len = length( surfacePlane );
		surfacePlane = ( len > 1e-8 ) ? surfacePlane / len : N;
		if( dot( surfacePlane, V ) < 0.0 )
		{
			surfacePlane = -surfacePlane;
		}
	}

	// the hemisphere follows the guide normal, kept on the visible side of the real surface
	if( dot( N, surfacePlane ) < 0.1 )
	{
		N = normalize( N + surfacePlane * ( 0.1 - dot( N, surfacePlane ) ) );
	}
	float3 tangent = normalize( abs( N.z ) < 0.999 ? cross( float3( 0.0, 0.0, 1.0 ), N ) : cross( float3( 1.0, 0.0, 0.0 ), N ) );
	float3 bitangent = cross( N, tangent );

	const float radius = g_AO.viewOrigin.w;
	const uint numRays = uint( g_AO.viewUp.w );
	const uint mask = uint( g_AO.params.w );

	// a per pixel and per frame rotation of the R2 low discrepancy sequence, so the few rays of one
	// pixel spread over the hemisphere and neighbouring pixels differ
	uint seed = AOHash( pixel.x + AOHash( pixel.y + AOHash( uint( g_AO.params.x ) ) ) );
	float2 rotation = float2( seed >> 8, AOHash( seed ) >> 8 ) * ( 1.0 / 16777216.0 );

	RayDesc ray;
	ray.Origin = P + surfacePlane * ( 0.25 + eyeDistance * 0.002 );
	ray.TMin = 0.0;
	ray.TMax = radius;

	float occlusion = 0.0;
	for( uint i = 0; i < numRays; i++ )
	{
		float2 u = frac( rotation + float( i ) * float2( 0.7548776662, 0.5698402910 ) );

		// cosine weighted
		float r = sqrt( u.x );
		float phi = 6.2831853 * u.y;
		float3 local = float3( r * cos( phi ), r * sin( phi ), sqrt( max( 0.0, 1.0 - u.x ) ) );
		float3 direction = local.x * tangent + local.y * bitangent + local.z * N;

		// above the real surface
		float elevation = dot( direction, surfacePlane );
		if( elevation < 0.02 )
		{
			direction = normalize( direction + surfacePlane * ( 0.02 - elevation ) );
		}
		ray.Direction = direction;

		RayQuery < RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
		query.TraceRayInline( t_Scene, RAY_FLAG_NONE, mask, ray );
		while( query.Proceed() )
		{
			if( query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE )
			{
				RTGeometry candidate = t_Geometries[ query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex() ];
				if( !( candidate.flags & RT_GEOMETRY_ALPHA_TESTED ) ||
						RTAlphaTest( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics() ) )
				{
					query.CommitNonOpaqueTriangleHit();
				}
			}
		}

		if( query.CommittedStatus() == COMMITTED_TRIANGLE_HIT )
		{
			// a close hit occludes fully, one at the end of the ray hardly at all
			float t = saturate( query.CommittedRayT() / radius );
			occlusion += 1.0 - t * t;
		}
	}

	u_Occlusion[ pixel ] = 1.0 - occlusion / float( max( numRays, 1u ) );
}
