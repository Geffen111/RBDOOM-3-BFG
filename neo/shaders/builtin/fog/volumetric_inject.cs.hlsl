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

// Volumetric fog: adds one light's in-scattering to the froxels its volume covers.
// The light is evaluated like the interaction shaders do it: projection and falloff textures,
// and the light's shadow map in the atlas (plus a shadow ray where the ray traced scene holds the casters).

#include "volumetric_common.inc.hlsl"

Texture2D				t_LightFalloff		: register( t0 );
Texture2D				t_LightProjection	: register( t1 );
Texture2D				t_ShadowAtlas		: register( t2 );
#if USE_RAYTRACED_SHADOWS
RaytracingAccelerationStructure t_RayTracedScene : register( t3 );

// fork: the scene's hit tables, to alpha test grates and fences
#define RT_GEOMETRY_TABLE_REGISTER		t4
#define RT_MATERIAL_TABLE_REGISTER		t5
#define RT_MATERIAL_SAMPLER_REGISTER	s2
#define RT_TABLES_ALPHA_TEST_ONLY		1
#include "../rt/rt_tables.inc.hlsl"
#endif

SamplerState			s_Light		: register( s0 );
SamplerComparisonState	s_Shadow	: register( s1 );

VK_IMAGE_FORMAT( "rgba16f" ) RWTexture3D<float4> u_Scattering : register( u0 );

float ShadowMapVisibility( float3 worldPosition, float viewDistance )
{
	int shadowIndex = 0;

	if( g_Fog.lightOffset.w == 1 )
	{
		// point light: the cube side the direction falls into, as interactionSM.ps.hlsl
		float3 toLight = g_Fog.lightOrigin.xyz - worldPosition;

		float axis[6];
		axis[0] = -toLight.x;
		axis[1] =  toLight.x;
		axis[2] = -toLight.y;
		axis[3] =  toLight.y;
		axis[4] = -toLight.z;
		axis[5] =  toLight.z;

		for( int i = 1; i < 6; i++ )
		{
			if( axis[i] > axis[shadowIndex] )
			{
				shadowIndex = i;
			}
		}
	}
	else if( g_Fog.lightOffset.w == 2 )
	{
		shadowIndex = 4;
		for( int ci = 0; ci < 4; ci++ )
		{
			if( viewDistance < g_Fog.cascadeDistances[ci] )
			{
				shadowIndex = ci;
				break;
			}
		}
	}

	float4 position = float4( worldPosition, 1.0 );

	float4 shadowTexcoord;
	shadowTexcoord.x = dot( position, g_Fog.shadowMatrices[ shadowIndex * 4 + 0 ] );
	shadowTexcoord.y = dot( position, g_Fog.shadowMatrices[ shadowIndex * 4 + 1 ] );
	shadowTexcoord.z = dot( position, g_Fog.shadowMatrices[ shadowIndex * 4 + 2 ] );
	shadowTexcoord.w = dot( position, g_Fog.shadowMatrices[ shadowIndex * 4 + 3 ] );

	if( shadowTexcoord.w <= 0.0 )
	{
		return 1.0;
	}

	shadowTexcoord.xyz /= shadowTexcoord.w;

	if( any( shadowTexcoord.xy < 0.0 ) || any( shadowTexcoord.xy > 1.0 ) )
	{
		return 1.0;
	}

	float receiver = shadowTexcoord.z * g_Fog.lightOrigin.w;
	float2 atlasTexcoord = shadowTexcoord.xy * g_Fog.shadowParams.x + g_Fog.shadowAtlasOffsets[ shadowIndex ].xy;

	return t_ShadowAtlas.SampleCmpLevelZero( s_Shadow, atlasTexcoord, receiver );
}

#if USE_RAYTRACED_SHADOWS
float RayTracedVisibility( float3 worldPosition )
{
	float3 toLight = g_Fog.lightOrigin.xyz - worldPosition;
	float distance = length( toLight );
	if( distance < 2.0 )
	{
		return 1.0;
	}

	RayDesc ray;
	ray.Origin = worldPosition;
	ray.Direction = toLight / distance;
	ray.TMin = 0.0;
	ray.TMax = distance - 1.0;	// off the light's own fixture

	// noselfshadow casters are non-opaque in the scene; in the air they shadow like any other.
	// Alpha tested ones shadow where their texture is solid, so light shafts come through grates.
	RayQuery < RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
	query.TraceRayInline( t_RayTracedScene, RAY_FLAG_NONE, 0x01, ray );	// RT_MASK_SHADOW: not the reflection-only instances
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
#endif

// Henyey-Greenstein, scaled so that isotropic scattering is 1
float Phase( float cosTheta, float g )
{
	float g2 = g * g;
	return ( 1.0 - g2 ) / pow( max( 1.0 + g2 - 2.0 * g * cosTheta, 1e-4 ), 1.5 );
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( int3( threadId ) >= g_Fog.lightExtent.xyz ) )
	{
		return;
	}

	int3 froxel = int3( threadId ) + g_Fog.lightOffset.xyz;

	// a different depth inside the slice every frame and froxel; the history blend averages them
	float slice = froxel.z + frac( g_Fog.fogParams.z + VolumetricNoise( float2( froxel.xy ) + froxel.z * 7.0, 0.0 ) );

	float viewDistance = VolumetricSliceDistance( slice );
	float3 worldPosition = g_Fog.viewOrigin.xyz + VolumetricViewRay( float2( froxel.xy ) + 0.5 ) * viewDistance;
	float4 position = float4( worldPosition, 1.0 );

	float q = dot( position, g_Fog.lightProjectionQ );
	if( q <= 0.0 )
	{
		return;
	}

	float2 projectionTexcoord = float2( dot( position, g_Fog.lightProjectionS ), dot( position, g_Fog.lightProjectionT ) ) / q;
	float falloffTexcoord = dot( position, g_Fog.lightFalloffS );

	if( any( projectionTexcoord < 0.0 ) || any( projectionTexcoord > 1.0 ) || falloffTexcoord < 0.0 || falloffTexcoord > 1.0 )
	{
		return;
	}

	float3 light = t_LightProjection.SampleLevel( s_Light, projectionTexcoord, 0 ).rgb;
	light *= t_LightFalloff.SampleLevel( s_Light, float2( falloffTexcoord, 0.5 ), 0 ).rgb;
	light *= g_Fog.lightColor.rgb;

	if( max( light.r, max( light.g, light.b ) ) <= 0.0 )
	{
		return;
	}

	float visibility = 1.0;
	if( g_Fog.lightColor.w > 0.0 )
	{
		visibility = ShadowMapVisibility( worldPosition, viewDistance );
	}

#if USE_RAYTRACED_SHADOWS
	if( g_Fog.shadowParams.y > 0.0 && visibility > 0.0 )
	{
		visibility *= RayTracedVisibility( worldPosition );
	}
#endif

	if( visibility <= 0.0 )
	{
		return;
	}

	float3 fromLight = normalize( worldPosition - g_Fog.lightOrigin.xyz );
	float3 toEye = normalize( g_Fog.viewOrigin.xyz - worldPosition );
	float phase = Phase( dot( fromLight, toEye ), g_Fog.fogParams.y );

	float4 scattering = u_Scattering[ froxel ];
	scattering.rgb += light * ( visibility * phase );
	u_Scattering[ froxel ] = scattering;
}
