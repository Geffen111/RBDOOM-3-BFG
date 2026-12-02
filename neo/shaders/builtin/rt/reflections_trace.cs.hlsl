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

// Ray traced reflections, step 1: one reflection ray per glossy pixel.
//
// Each pixel with a specular lobe and a roughness below r_rtReflectionsMaxRoughness traces one ray
// from its depth, along the mirror direction or, for rougher surfaces, a GGX sample of the lobe that
// changes every frame (Ray Reconstruction averages it). What the ray hits is stored for the next
// steps:
// - a hit that lands on screen where the lit scene shows the same surface takes the lit scene's
//   colour, which has every Doom 3 light effect in it already (HIT_DONE);
// - any other hit stores its position, normal and albedo for the light passes to shade, with what
//   its material gives off as a start (HIT_LIGHT).
// Alpha tested surfaces are tested against their texture, so rays pass through the holes of grates.
// Translucent surfaces (glass, glows) are layers the ray passes through: the two nearest in front of
// what it hits tint it (filter and blend stages) and add their glow (additive stages).

#include "reflections_common.inc.hlsl"

#define RT_GEOMETRY_TABLE_REGISTER		t5
#define RT_MATERIAL_TABLE_REGISTER		t6
#define RT_MATERIAL_SAMPLER_REGISTER	s0
#include "rt_tables.inc.hlsl"

Texture2D<float>					t_Depth				: register( t0 );
Texture2D<float4>					t_NormalRoughness	: register( t1 );	// world normal, linear roughness
Texture2D<float4>					t_SpecularAlbedo	: register( t2 );
Texture2D<float4>					t_SceneColor		: register( t3 );	// the lit opaque scene
RaytracingAccelerationStructure		t_Scene				: register( t4 );
Texture2D<float4>					t_Irradiance		: register( t7 );	// the view's probes, octahedral, as the ambient pass uses them
Texture2D<float4>					t_RadianceProbe		: register( t8 );
SamplerState						s_LinearClamp		: register( s1 );

RWTexture2D<float4>					u_HitPosition		: register( u0 );	// world xyz, w = hit distance
RWTexture2D<float4>					u_HitNormal			: register( u1 );	// world normal facing the ray
RWTexture2D<float4>					u_HitAlbedo			: register( u2 );	// rgb, a = HIT_*
RWTexture2D<float4>					u_Radiance			: register( u3 );	// light leaving the hit towards the pixel

// a GGX microfacet normal, sampled in proportion to its visible area (Heitz 2018), tangent space
float3 SampleGGXVNDF( float3 view, float alpha, float2 u )
{
	float3 Vh = normalize( float3( alpha * view.x, alpha * view.y, view.z ) );
	float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
	float3 T1 = lensq > 0.0 ? float3( -Vh.y, Vh.x, 0.0 ) * rsqrt( lensq ) : float3( 1.0, 0.0, 0.0 );
	float3 T2 = cross( Vh, T1 );
	float r = sqrt( u.x );
	float phi = 6.2831853 * u.y;
	float t1 = r * cos( phi );
	float t2 = r * sin( phi );
	float s = 0.5 * ( 1.0 + Vh.z );
	t2 = ( 1.0 - s ) * sqrt( max( 0.0, 1.0 - t1 * t1 ) ) + s * t2;
	float3 Nh = t1 * T1 + t2 * T2 + sqrt( max( 0.0, 1.0 - t1 * t1 - t2 * t2 ) ) * Vh;
	return normalize( float3( alpha * Nh.x, alpha * Nh.y, max( 0.0, Nh.z ) ) );
}

float2 ProbeTexcoord( float3 direction )
{
	return ( octEncode( direction ) + 1.0 ) * 0.5;
}

// a translucent layer a reflection ray passed through: what it lets through, and what it adds
struct GlassLayer
{
	float	t;
	float3	transmit;
	float3	add;
};

GlassLayer EvaluateGlass( RTGeometry geometry, uint primitive, float2 barycentrics, float t, float coneWidth, float3 direction, float3x4 objectToWorld )
{
	RTMaterial material = t_Materials[ geometry.material ];
	RTSurface surface = RTLoadSurface( geometry, primitive, barycentrics );

	GlassLayer layer;
	layer.t = t;
	layer.transmit = 1.0;
	layer.add = 0.0;

	if( material.flags & ( RT_MATERIAL_FILTER | RT_MATERIAL_BLEND ) )
	{
		float2 texcoord = RTStageTexcoord( surface.texcoord, material.diffuseS, material.diffuseT );
		float lod = RTTextureLod( material.diffuseTexture, surface.texelArea, coneWidth, 1.0 );
		float4 texel = RTSampleTexture( material.diffuseTexture, texcoord, lod );
		float3 color = material.diffuseColor.rgb * RTDecodeColor( texel, ( material.flags & RT_MATERIAL_DIFFUSE_YCOCG ) != 0 );
		if( material.flags & RT_MATERIAL_FILTER )
		{
			layer.transmit = color;
		}
		else
		{
			float alpha = saturate( texel.a * material.diffuseColor.a );
			layer.transmit = 1.0 - alpha;
			layer.add = color * alpha;
		}
	}
	if( material.flags & RT_MATERIAL_EMISSIVE )
	{
		float2 texcoord = RTStageTexcoord( surface.texcoord, material.emissiveS, material.emissiveT );
		float lod = RTTextureLod( material.emissiveTexture, surface.texelArea, coneWidth, 1.0 );
		layer.add += material.emissiveColor.rgb * RTDecodeColor( RTSampleTexture( material.emissiveTexture, texcoord, lod ), ( material.flags & RT_MATERIAL_EMISSIVE_YCOCG ) != 0 );
	}
	if( material.flags & RT_MATERIAL_GLASS_ENV )
	{
		// what the glass's cubemap stage shows: the room reflected off it, here the view's probe
		float3 normal = normalize( mul( ( float3x3 ) objectToWorld, surface.geometricNormal ) );
		if( dot( normal, direction ) > 0.0 )
		{
			normal = -normal;
		}
		float mask = 1.0;
		if( material.flags & RT_MATERIAL_GLASS_MASK )
		{
			float2 texcoord = RTStageTexcoord( surface.texcoord, material.alphaS, material.alphaT );
			mask = RTSampleTexture( material.alphaTexture, texcoord, RTTextureLod( material.alphaTexture, surface.texelArea, coneWidth, 1.0 ) ).a;
		}
		float3 env = t_RadianceProbe.SampleLevel( s_LinearClamp, ProbeTexcoord( reflect( direction, normal ) ), 0 ).rgb * g_Reflect.viewUp.w;
		layer.add += env * material.envColor * mask;
	}
	return layer;
}

// the glass layers in front of a hit at distance t, nearest first, folded into one
void FoldGlass( GlassLayer near, GlassLayer far, float t, out float3 transmit, out float3 add )
{
	transmit = 1.0;
	add = 0.0;
	if( near.t < t )
	{
		add = near.add;
		transmit = near.transmit;
		if( far.t < t )
		{
			add += transmit * far.add;
			transmit *= far.transmit;
		}
	}
}

void Store( uint2 pixel, float4 position, float3 normal, float3 albedo, float flag, float3 radiance )
{
	u_HitPosition[ pixel ] = position;
	u_HitNormal[ pixel ] = float4( normal, 0.0 );
	u_HitAlbedo[ pixel ] = float4( albedo, flag );
	u_Radiance[ pixel ] = float4( radiance, 0.0 );
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	uint2 pixel = threadId.xy;
	if( any( float2( pixel ) >= g_Reflect.renderSize.xy ) )
	{
		return;
	}

	float4 normalRoughness = t_NormalRoughness[ pixel ];
	float3 specularAlbedo = t_SpecularAlbedo[ pixel ].rgb;
	float roughness = normalRoughness.w;
	float depth = t_Depth[ pixel ];

	// sky, unlit and translucent pixels have no normal; matte ones no lobe worth a ray. The view weapon
	// and other depth hacked surfaces store a quarter of their window z, so they would reconstruct to a
	// point just in front of the eye: they keep the probe's reflection (ambient_lighting_IBL)
	if( depth >= 1.0 || depth < 0.5 || dot( normalRoughness.xyz, normalRoughness.xyz ) < 0.25 || roughness > g_Reflect.viewOrigin.w ||
			dot( specularAlbedo, photoLuma ) < 0.005 )
	{
		Store( pixel, 0.0, 0.0, 0.0, HIT_NONE, 0.0 );
		return;
	}

	float3 N = normalize( normalRoughness.xyz );
	float3 P = ReflectWorldPosition( float2( pixel ), depth );
	float3 toEye = g_Reflect.viewOrigin.xyz - P;
	float eyeDistance = length( toEye );
	float3 V = toEye / max( eyeDistance, 1e-4 );

	// debug 5: green where the guide normal faces the eye, red where it faces away
	if( g_Reflect.params.w == 5.0 )
	{
		float facing = dot( N, V );
		Store( pixel, float4( P, 1.0 ), N, facing > 0.0 ? float3( 0.0, facing, 0.0 ) : float3( -facing, 0.0, 0.0 ), HIT_LIGHT, 0.0 );
		return;
	}

	// the surface's real plane, from the depth of the neighbours on the side nearest in depth (so an
	// edge does not bend it); rays must leave above it, as a normal map often sends a mirror ray into
	// the surface itself at grazing angles
	float3 surfacePlane;
	{
		float2 size = g_Reflect.renderSize.xy;
		float2 right = min( float2( pixel ) + float2( 1.0, 0.0 ), size - 1.0 );
		float2 left = max( float2( pixel ) - float2( 1.0, 0.0 ), 0.0 );
		float2 down = min( float2( pixel ) + float2( 0.0, 1.0 ), size - 1.0 );
		float2 upper = max( float2( pixel ) - float2( 0.0, 1.0 ), 0.0 );
		float3 pr = ReflectWorldPosition( right, t_Depth[ uint2( right ) ] );
		float3 pl = ReflectWorldPosition( left, t_Depth[ uint2( left ) ] );
		float3 pd = ReflectWorldPosition( down, t_Depth[ uint2( down ) ] );
		float3 pu = ReflectWorldPosition( upper, t_Depth[ uint2( upper ) ] );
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

	// a normal map can tilt N away from the eye; keep it on the visible side
	if( dot( N, V ) < 0.0 )
	{
		N = normalize( N - V * ( dot( N, V ) * 1.01 ) );
	}

	float3 R = reflect( -V, N );
	float alpha = roughness * roughness;
	if( alpha > 0.0025 && g_Reflect.viewRight.w > 0.0 )
	{
		float3 tangent = normalize( abs( N.z ) < 0.999 ? cross( float3( 0.0, 0.0, 1.0 ), N ) : cross( float3( 1.0, 0.0, 0.0 ), N ) );
		float3 bitangent = cross( N, tangent );
		float3 viewTangent = float3( dot( V, tangent ), dot( V, bitangent ), dot( V, N ) );
		float3 H = SampleGGXVNDF( viewTangent, alpha, ReflectNoise( pixel, uint( g_Reflect.params.x ), 0u ) );
		H = H.x * tangent + H.y * bitangent + H.z * N;
		float3 sampled = reflect( -V, H );
		if( dot( sampled, N ) > 0.0 )
		{
			R = sampled;
		}
	}

	// above the real surface: lift a ray that would enter it to just over its plane
	const float minElevation = 0.02;
	float elevation = dot( R, surfacePlane );
	if( elevation < minElevation )
	{
		R = normalize( R + surfacePlane * ( minElevation - elevation ) );
	}

	RayDesc ray;
	ray.Origin = P + surfacePlane * ( 0.25 + eyeDistance * 0.002 );
	ray.Direction = R;
	ray.TMin = 0.0;
	ray.TMax = g_Reflect.params2.x;

	// the two nearest glass layers the ray passes; candidates come in any order, so both are kept
	// and only those in front of the final hit are applied
	GlassLayer glassNear, glassFar;
	glassNear.t = glassFar.t = 1e30;
	glassNear.transmit = glassFar.transmit = 1.0;
	glassNear.add = glassFar.add = 0.0;

	RayQuery < RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
	query.TraceRayInline( t_Scene, RAY_FLAG_NONE, 0xFF, ray );
	while( query.Proceed() )
	{
		if( query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE )
		{
			RTGeometry candidate = t_Geometries[ query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex() ];
			if( candidate.flags & RT_GEOMETRY_TRANSLUCENT )
			{
				float t = query.CandidateTriangleRayT();
				if( t < glassFar.t && g_Reflect.params3.x > 0.0 )
				{
					float coneWidth = ( eyeDistance + t ) * g_Reflect.params2.w + t * alpha;
					GlassLayer layer = EvaluateGlass( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(), t, coneWidth, R, query.CandidateObjectToWorld3x4() );
					if( t < glassNear.t )
					{
						glassFar = glassNear;
						glassNear = layer;
					}
					else
					{
						glassFar = layer;
					}
				}
			}
			else if( RTAlphaTest( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics() ) )
			{
				query.CommitNonOpaqueTriangleHit();
			}
		}
	}

	float3 glassTransmit, glassAdd;
	// decals lie on the surfaces they mark, so a layer just behind the hit still counts
	FoldGlass( glassNear, glassFar, query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() * 1.001 + 0.5 : 1e29, glassTransmit, glassAdd );

	if( query.CommittedStatus() != COMMITTED_TRIANGLE_HIT )
	{
		// out of the level (sky, unclosed geometry): the probe, as the ambient pass reflects it
		float3 probe = t_RadianceProbe.SampleLevel( s_LinearClamp, ProbeTexcoord( R ), roughness * 6.0 ).rgb * g_Reflect.viewUp.w;
		Store( pixel, float4( 0.0, 0.0, 0.0, -1.0 ), 0.0, 0.0, HIT_MISS, glassAdd + glassTransmit * probe );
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

	// face the ray: Doom 3 surfaces are lit on the side they are seen from
	if( dot( geometricNormal, R ) > 0.0 )
	{
		geometricNormal = -geometricNormal;
	}
	if( dot( normal, geometricNormal ) < 0.0 )
	{
		normal = -normal;
	}

	// the lit scene shows this point: take its colour
	if( g_Reflect.params.y > 0.0 )
	{
		float2 screen;
		if( ReflectScreenPosition( hitPosition, screen ) )
		{
			if( all( screen >= 0.0 ) && all( screen < g_Reflect.renderSize.xy ) )
			{
				uint2 screenPixel = uint2( screen );
				float3 seen = ReflectWorldPosition( float2( screenPixel ), t_Depth[ screenPixel ] );
				float tolerance = 2.0 + 0.01 * length( hitPosition - g_Reflect.viewOrigin.xyz );
				float3 seenNormal = t_NormalRoughness[ screenPixel ].xyz;
				bool facing = dot( seenNormal, seenNormal ) < 0.25 || dot( normalize( seenNormal ), normal ) > 0.5;
				if( length( seen - hitPosition ) < tolerance && facing )
				{
					Store( pixel, float4( hitPosition, hitDistance ), normal, 0.0, HIT_DONE, glassAdd + glassTransmit * t_SceneColor[ screenPixel ].rgb );
					return;
				}
			}
		}
	}

	// off screen: what the material looks like, and what it gives off
	float coneWidth = ( eyeDistance + hitDistance ) * g_Reflect.params2.w + hitDistance * alpha;
	float cosine = dot( normal, -R );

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

	// the ambient light the lit scene gets from the irradiance probe, so corners the lights miss are not black
	float3 ambient = albedo * t_Irradiance.SampleLevel( s_LinearClamp, ProbeTexcoord( normal ), 0 ).rgb * g_Reflect.params2.z;

	// the light passes add albedo x light, so the glass tint goes into the albedo as well
	Store( pixel, float4( hitPosition, hitDistance ), normal, albedo * glassTransmit, HIT_LIGHT, glassAdd + glassTransmit * ( emissive + ambient ) );
}
