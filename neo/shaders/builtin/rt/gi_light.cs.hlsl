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

// Ray traced light grid refresh, step 2: one dispatch per light stage, adding its light at the
// probes' ray hits, as builtin/rt/reflections_light lights reflection hits: the light's projection
// and falloff textures, its colour, Lambert, and a shadow ray through the ray traced scene.

#include "gi_common.inc.hlsl"

#define RT_GEOMETRY_TABLE_REGISTER		t6
#define RT_MATERIAL_TABLE_REGISTER		t7
#define RT_MATERIAL_SAMPLER_REGISTER	s1
#define RT_TABLES_ALPHA_TEST_ONLY
#include "rt_tables.inc.hlsl"

Texture2D<float4>					t_HitPosition		: register( t0 );
Texture2D<float4>					t_HitNormal			: register( t1 );
Texture2D<float4>					t_HitAlbedo			: register( t2 );
Texture2D<float4>					t_LightFalloff		: register( t3 );
Texture2D<float4>					t_LightProjection	: register( t4 );
RaytracingAccelerationStructure		t_Scene				: register( t5 );

SamplerState						s_Light				: register( s0 );

RWTexture2D<float4>					u_Radiance			: register( u0 );

float ShadowRay( float3 position, float3 normal, float3 lightOrigin )
{
	float3 start = position + normal * 0.5;
	float3 toLight = lightOrigin - start;
	float distance = length( toLight );
	if( distance < 2.0 )
	{
		return 1.0;
	}

	RayDesc ray;
	ray.Origin = start;
	ray.Direction = toLight / distance;
	ray.TMin = 0.5;
	ray.TMax = distance - 1.0;	// off the light's own fixture

	RayQuery < RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
	query.TraceRayInline( t_Scene, RAY_FLAG_NONE, 0xFF, ray );
	while( query.Proceed() )
	{
		RTGeometry candidate = t_Geometries[ query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex() ];
		if( RTAlphaTest( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics() ) )
		{
			query.CommitNonOpaqueTriangleHit();
		}
	}
	return ( query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ) ? 0.0 : 1.0;
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	uint2 slot = threadId.xy;
	if( float( slot.x ) >= g_GI.params.y || float( slot.y ) >= g_GI.jobs.y )
	{
		return;
	}

	float4 albedoFlag = t_HitAlbedo[ slot ];
	if( albedoFlag.a != GI_HIT_LIGHT || all( albedoFlag.rgb <= 0.0 ) )
	{
		return;
	}

	float4 position = float4( t_HitPosition[ slot ].xyz, 1.0 );

	float q = dot( position, g_GI.lightProjectionQ );
	if( q <= 0.0 )
	{
		return;
	}

	float2 projectionTexcoord = float2( dot( position, g_GI.lightProjectionS ), dot( position, g_GI.lightProjectionT ) ) / q;
	float falloffTexcoord = dot( position, g_GI.lightFalloffS );
	if( any( projectionTexcoord < 0.0 ) || any( projectionTexcoord > 1.0 ) || falloffTexcoord < 0.0 || falloffTexcoord > 1.0 )
	{
		return;
	}

	float3 light = t_LightProjection.SampleLevel( s_Light, projectionTexcoord, 0 ).rgb;
	light *= t_LightFalloff.SampleLevel( s_Light, float2( falloffTexcoord, 0.5 ), 0 ).rgb;
	light *= g_GI.lightColor.rgb;
	if( max( light.r, max( light.g, light.b ) ) <= 0.0 )
	{
		return;
	}

	float3 normal = t_HitNormal[ slot ].xyz;
	float shade = 1.0;
	if( g_GI.lightColor.w <= 0.0 )
	{
		float3 toLight = normalize( g_GI.lightOrigin.xyz - position.xyz );
		shade = saturate( dot( normal, toLight ) );
		if( shade > 0.0 && g_GI.lightOrigin.w > 0.0 )
		{
			shade *= ShadowRay( position.xyz, normal, g_GI.lightOrigin.xyz );
		}
	}

	if( shade > 0.0 )
	{
		u_Radiance[ slot ] += float4( albedoFlag.rgb * light * shade, 0.0 );
	}
}
