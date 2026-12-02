/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
Copyright (C) 2013-2024 Robert Beckebans
Copyright (C) 2020 Panos Karabelas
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
#include "renderParmSet11.inc.hlsl"
#include "BRDF.inc.hlsl"
#include "wetness.inc.hlsl"


// *INDENT-OFF*
Texture2D				t_Normal			: register( t0 VK_DESCRIPTOR_SET( 1 ) );
Texture2D				t_Specular			: register( t1 VK_DESCRIPTOR_SET( 1 ) );
Texture2D				t_BaseColor			: register( t2 VK_DESCRIPTOR_SET( 1 ) );
Texture2D				t_Height			: register( t13 VK_DESCRIPTOR_SET( 1 ) );	// fork: parallax occlusion height map

#include "parallax.inc.hlsl"
#include "detail_normal.inc.hlsl"
#include "decal_detail.inc.hlsl"

Texture2D				t_LightFalloff		: register( t3 VK_DESCRIPTOR_SET( 2 ) );
Texture2D				t_LightProjection	: register( t4 VK_DESCRIPTOR_SET( 2 ) );
#if USE_SHADOW_ATLAS
Texture2D				t_ShadowAtlas		: register( t5 VK_DESCRIPTOR_SET( 2 ) );
#else
Texture2DArray<float>	t_ShadowMapArray	: register( t5 VK_DESCRIPTOR_SET( 2 ) );
#endif
Texture2D				t_Jitter			: register( t6 VK_DESCRIPTOR_SET( 2 ) );
Texture2D<float>		t_ContactDepth		: register( t15 VK_DESCRIPTOR_SET( 2 ) );	// fork: scene depth, for contact shadows
Texture2D<float>		t_ShadowMask		: register( t16 VK_DESCRIPTOR_SET( 2 ) );	// fork: the light's denoised ray traced shadow

SamplerState			s_Material : register( s0 VK_DESCRIPTOR_SET( 3 ) ); // for the normal/specular/basecolor
SamplerState 			s_Lighting : register( s1 VK_DESCRIPTOR_SET( 3 ) ); // for sampling the jitter
SamplerComparisonState  s_Shadow   : register( s2 VK_DESCRIPTOR_SET( 3 ) ); // for the depth shadow map sampler with a compare function
SamplerState 			s_Jitter   : register( s3 VK_DESCRIPTOR_SET( 3 ) ); // for sampling the jitter

#if defined( USE_RAYTRACED_SHADOWS )
// static and rigid shadow casters; the shadow atlas only holds the casters left out of it
RaytracingAccelerationStructure t_RayTracedScene : register( t7 VK_DESCRIPTOR_SET( 2 ) );

// fork: the scene's hit tables, to alpha test grates and fences (DX12 only, as the scene is)
#define RT_GEOMETRY_TABLE_REGISTER		t8
#define RT_MATERIAL_TABLE_REGISTER		t9
#define RT_MATERIAL_SAMPLER				s_Material
#include "../rt/rt_tables.inc.hlsl"
#endif

struct PS_IN
{
	float4 position		: SV_Position;
	float4 texcoord0	: TEXCOORD0_centroid;
	float4 texcoord1	: TEXCOORD1_centroid;
	float4 texcoord2	: TEXCOORD2_centroid;
	float4 texcoord3	: TEXCOORD3_centroid;
	float4 texcoord4	: TEXCOORD4_centroid;
	float4 texcoord5	: TEXCOORD5_centroid;
	float4 texcoord6	: TEXCOORD6_centroid;
	float4 texcoord7	: TEXCOORD7_centroid;
	float4 texcoord8	: TEXCOORD8_centroid;
	float4 texcoord9	: TEXCOORD9_centroid;
	float4 color		: COLOR0;
};

#if defined( USE_RAYTRACED_SHADOWS )
float InterleavedGradientNoise( float2 pixel, float frame )
{
	pixel += frame * 5.588238;
	return frac( 52.9829189 * frac( dot( pixel, float2( 0.06711056, 0.00583715 ) ) ) );
}

// PCG hash (Jarzynski and Olano, "Hash Functions for GPU Rendering", JCGT 2020)
uint PcgHash( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}

// independent white noise per pixel, frame and light, as DLSS Ray Reconstruction requires:
// a screen space pattern like interleaved gradient noise correlates neighbouring pixels
float2 WhiteNoise2( float2 pixel, uint frame, float3 lightPosition )
{
	uint seed = PcgHash( asuint( lightPosition.x ) ^ PcgHash( asuint( lightPosition.y ) ^ PcgHash( asuint( lightPosition.z ) ) ) );
	seed = PcgHash( seed ^ PcgHash( frame ) );
	seed = PcgHash( seed ^ PcgHash( uint( pixel.x ) + PcgHash( uint( pixel.y ) ) ) );
	uint second = PcgHash( seed );
	return float2( seed >> 8, second >> 8 ) * ( 1.0 / 16777216.0 );
}

// 1 = lit, 0 = a ray traced caster lies between the surface and the light.
// frame >= 0 is the TAA frame and picks interleaved gradient noise, which TAA averages well;
// frame < 0 is -1 - frame index under DLSS Ray Reconstruction and picks white noise.
float RayTracedShadow( float3 worldPosition, float3 lightPosition, float lightRadius, float2 pixel, float frame, uint receiverEntity )
{
	if( lightRadius < 0.0 )
	{
		return 1.0;		// r_rtShadowsSkipRays
	}

	float3 toLight = lightPosition - worldPosition;

	if( lightRadius > 0.0 )
	{
		// aim at a random point of a disk around the light for a soft penumbra; TAA, DLSS or DLSS-RR average the noise
		float3 axis = normalize( toLight );
		float3 tangent = normalize( abs( axis.z ) < 0.99 ? cross( axis, float3( 0.0, 0.0, 1.0 ) ) : cross( axis, float3( 1.0, 0.0, 0.0 ) ) );
		float3 bitangent = cross( axis, tangent );
		float2 xi;
		if( frame < 0.0 )
		{
			xi = WhiteNoise2( pixel, uint( -1.0 - frame ), lightPosition );
		}
		else
		{
			xi = float2( InterleavedGradientNoise( pixel, frame ), InterleavedGradientNoise( pixel.yx + 17.0, frame ) );
		}
		float radius = lightRadius * sqrt( xi.x );
		float angle = 6.2831853 * xi.y;
		toLight += ( tangent * cos( angle ) + bitangent * sin( angle ) ) * radius;
	}

	float distance = length( toLight );
	if( distance < 2.0 )
	{
		return 1.0;
	}

	RayDesc ray;
	ray.Origin = worldPosition;
	ray.Direction = toLight / distance;
	ray.TMin = 1.0;				// game units, keeps the ray off the surface it starts on
	ray.TMax = distance - 1.0;	// and off the light's own fixture

	RayQuery < RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES > query;
	query.TraceRayInline( t_RayTracedScene, RAY_FLAG_NONE, 0x01, ray );	// RT_MASK_SHADOW: not the reflection-only instances
	while( query.Proceed() )
	{
		// non-opaque candidates: alpha tested geometry, which shadows where its texture is solid, and
		// noselfshadow casters, which shadow everything except their own entity
		// (skinned noselfshadow geometry carries no flag: every non-alpha tested candidate is filtered)
		RTGeometry candidate = t_Geometries[ query.CandidateInstanceContributionToHitGroupIndex() + query.CandidateGeometryIndex() ];
		const bool alphaTested = ( candidate.flags & RT_GEOMETRY_ALPHA_TESTED ) != 0;
		const bool selfFiltered = !alphaTested || ( candidate.flags & RT_GEOMETRY_NO_SELF_SHADOW ) != 0;
		if( ( !alphaTested || RTAlphaTest( candidate, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics() ) ) &&
				( !selfFiltered || query.CandidateInstanceID() != receiverEntity ) )
		{
			query.CommitNonOpaqueTriangleHit();
		}
	}

	return ( query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ) ? 0.0 : 1.0;
}
#endif

struct PS_OUT
{
	float4 color : SV_Target0;
};
// *INDENT-ON*

// fork: contact shadows. Shadow maps are biased off their casters and ray traced shadows start a game
// unit above the surface, so small things (cables, debris, feet, the gaps under props) float. March a
// few steps from the surface towards the light through the scene depth; a step that lands behind a
// surface no thicker than the given thickness is in its shadow. In model space, projected with the
// draw's own matrices; pc.rpContactShadows: x = length (0 = off), y = thickness, z = zNear, w = steps.
float ContactShadow( float3 modelPosition, float2 pixel, float fragmentDepth )
{
	if( pc.rpContactShadows.x <= 0.0 || fragmentDepth < 0.5 )	// off, or the view weapon's compressed depth
	{
		return 1.0;
	}

	uint width, height;
	t_ContactDepth.GetDimensions( width, height );
	const float2 size = float2( width, height );
	const float zNear = pc.rpContactShadows.z;
	const int steps = int( pc.rpContactShadows.w );

	float3 toLight = pc.rpLocalLightOrigin.xyz - modelPosition;
	float3 direction = toLight * rsqrt( max( dot( toLight, toLight ), 1e-6 ) );
	const float length = min( pc.rpContactShadows.x, sqrt( dot( toLight, toLight ) ) * 0.5 );

	// a per pixel offset along the ray, so the steps' banding turns into noise that TAA averages
	float jitter = frac( 52.9829189 * frac( dot( pixel, float2( 0.06711056, 0.00583715 ) ) ) );

	[loop]
	for( int i = 1; i <= steps; i++ )
	{
		float t = ( float( i ) - jitter ) / float( steps ) * length;
		float4 p = float4( modelPosition + direction * t, 1.0 );
		float4 clip = float4( dot4( p, pc.rpMVPmatrixX ), dot4( p, pc.rpMVPmatrixY ), dot4( p, pc.rpMVPmatrixZ ), dot4( p, pc.rpMVPmatrixW ) );
		if( clip.w <= zNear )
		{
			break;
		}
		float2 ndc = clip.xy / clip.w;
		float2 screen = float2( ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5 ) * size;
		if( any( screen < 0.0 ) || any( screen >= size ) )
		{
			break;
		}
		float sceneDepth = t_ContactDepth.Load( int3( screen, 0 ) );
		if( sceneDepth >= 1.0 )
		{
			continue;
		}
		float sceneDistance = zNear / max( 0.999 - sceneDepth, 1e-6 );
		float behind = clip.w - sceneDistance;
		// a margin that grows with distance, so the receiver's own depth (and its normal map) never shadows it
		float bias = 0.25 + clip.w * 0.002;
		if( behind > bias && behind < pc.rpContactShadows.y + clip.w * 0.004 )
		{
			return 0.0;
		}
	}
	return 1.0;
}

float BlueNoise( float2 n, float x )
{
	float2 uv = n.xy * pc.rpJitterTexOffset.xy;

	float noise = t_Jitter.Sample( s_Jitter, uv ).r;

	noise = frac( noise + c_goldenRatioConjugate * pc.rpJitterTexOffset.w * x );

	//noise = RemapNoiseTriErp( noise );
	//noise = noise * 2.0 - 0.5;

	return noise;
}

float2 VogelDiskSample( float sampleIndex, float samplesCount, float phi )
{
	float goldenAngle = 2.4f;

	float r = sqrt( sampleIndex + 0.5f ) / sqrt( samplesCount );
	float theta = sampleIndex * goldenAngle + phi;

	float sine = sin( theta );
	float cosine = cos( theta );

	return float2( r * cosine, r * sine );
}

void main( PS_IN fragment, out PS_OUT result )
{
#if defined( USE_RAYTRACED_SHADOWS )
	// fork: the shadow denoiser's mask pass (rpShadowAtlasOffsets[2].z = 1): the raw ray traced
	// visibility alone, which ShadowDenoisePass then filters
	if( pc.rpShadowAtlasOffsets[2].z > 0.5 && pc.rpShadowAtlasOffsets[2].z < 1.5 )
	{
		float3 maskPosition = pc.rpGlobalLightOrigin.xyz - fragment.texcoord8.xyz;
		float visibility = RayTracedShadow( maskPosition, pc.rpGlobalLightOrigin.xyz, pc.rpShadowAtlasOffsets[0].z, fragment.position.xy,
											pc.rpShadowAtlasOffsets[0].w, uint( pc.rpShadowAtlasOffsets[1].z ) );
		result.color = float4( visibility, visibility, visibility, 1.0 );
		return;
	}
#endif

	float2 baseUV = fragment.texcoord4.xy;
	float2 bumpUV = fragment.texcoord1.xy;
	float2 specUV = fragment.texcoord5.xy;

	// PSX affine texture mapping
	if( pc.rpPSXDistortions.z > 0.0 )
	{
		baseUV /= fragment.texcoord1.z;
		bumpUV /= fragment.texcoord1.z;
		specUV /= fragment.texcoord1.z;
	}

	// parallax occlusion mapping
	if( pc.rpParallax.x > 0.0 && pc.rpPSXDistortions.z <= 0.0 )
	{
		float2 parallaxOffset = ParallaxOcclusionOffset( t_Height, s_Material, bumpUV, fragment.texcoord6.xyz, pc.rpParallax, pc.rpBumpMatrixS, pc.rpBumpMatrixT );
		bumpUV += parallaxOffset;
		baseUV += ParallaxTransferOffset( parallaxOffset, pc.rpBumpMatrixS, pc.rpBumpMatrixT, pc.rpDiffuseMatrixS, pc.rpDiffuseMatrixT );
		specUV += ParallaxTransferOffset( parallaxOffset, pc.rpBumpMatrixS, pc.rpBumpMatrixT, pc.rpSpecularMatrixS, pc.rpSpecularMatrixT );
	}

	float4 bumpMap =		t_Normal.Sample( s_Material, bumpUV );
	float4 lightFalloff =	idtex2Dproj( s_Lighting, t_LightFalloff, fragment.texcoord2 );
	float4 lightProj =		idtex2Dproj( s_Lighting, t_LightProjection, fragment.texcoord3 );
	float4 YCoCG =			t_BaseColor.Sample( s_Material, baseUV );
	float4 specMapSRGB =	t_Specular.Sample( s_Material, specUV );
	float4 specMap =		sRGBAToLinearRGBA( specMapSRGB );

	float3 lightVector = normalize( fragment.texcoord0.xyz );
	float3 viewVector = normalize( fragment.texcoord6.xyz );
	float3 diffuseMap = sRGBToLinearRGB( DecodeDiffuseMap( YCoCG, pc.rpSpecularAA.y ) );

	float3 localNormal;
	// RB begin
#if USE_NORMAL_FMT_RGB8
	localNormal.xy = bumpMap.rg - 0.5;
#else
	localNormal.xy = bumpMap.wy - 0.5;
#endif
	// RB end
	localNormal.z = sqrt( abs( dot( localNormal.xy, localNormal.xy ) - 0.25 ) );
	localNormal = normalize( localNormal );
	localNormal = ApplyDetailNormal( s_Material, bumpUV, localNormal, pc.rpSpecularAA );	// fork: detail normals
	float4 decalDetail = LoadDecalDetail( fragment.position.xy );	// fork: decal surface detail
	localNormal = ApplyDecalNormal( localNormal, decalDetail, fragment.texcoord1.xy, fragment.texcoord7.xyz );

	// fork: wetness (wetness.inc.hlsl): where the surface is wet, and standing water's flat surface
	float3 wetUp = float3( fragment.texcoord4.zw, fragment.texcoord5.z );
	WetSurface wet = WetnessMask( pc.rpWetness, wetUp.z * rsqrt( max( dot( wetUp, wetUp ), 1e-8 ) ), pc.rpGlobalLightOrigin.xyz - fragment.texcoord8.xyz,
								  dot( diffuseMap, float3( 0.2126, 0.7152, 0.0722 ) ) );
	localNormal = WetShadingNormal( wet, localNormal );

	// traditional very dark Lambert light model used in Doom 3
	float ldotN = saturate( dot3( localNormal, lightVector ) );

#if defined(USE_HALF_LAMBERT)
	// RB: http://developer.valvesoftware.com/wiki/Half_Lambert
	float halfLdotN = dot3( localNormal, lightVector ) * 0.5 + 0.5;
	halfLdotN *= halfLdotN;

	// tweak to not loose so many details
	float lambert = lerp( ldotN, halfLdotN, 0.5 );
#else
	float lambert = ldotN;
#endif


	//
	// shadow mapping
	//
	int shadowIndex = 0;

#if LIGHT_POINT
	float3 toLightGlobal = normalize( fragment.texcoord8.xyz );

	float axis[6];
	axis[0] = -toLightGlobal.x;
	axis[1] =  toLightGlobal.x;
	axis[2] = -toLightGlobal.y;
	axis[3] =  toLightGlobal.y;
	axis[4] = -toLightGlobal.z;
	axis[5] =  toLightGlobal.z;

	for( int i = 0; i < 6; i++ )
	{
		if( axis[i] > axis[shadowIndex] )
		{
			shadowIndex = i;
		}
	}

#endif // #if defined( LIGHT_POINT )

#if LIGHT_PARALLEL

	float viewZ = -fragment.texcoord9.z;

	shadowIndex = 4;
	for( int ci = 0; ci < 4; ci++ )
	{
		if( viewZ < pc.rpCascadeDistances[ci] )
		{
			shadowIndex = ci;
			break;
		}
	}
#endif

#if 0
	if( shadowIndex == 0 )
	{
		result.color = float4( 1.0, 0.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 1 )
	{
		result.color = float4( 0.0, 1.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 2 )
	{
		result.color = float4( 0.0, 0.0, 1.0, 1.0 );
	}
	else if( shadowIndex == 3 )
	{
		result.color = float4( 1.0, 1.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 4 )
	{
		result.color = float4( 1.0, 0.0, 1.0, 1.0 );
	}
	else if( shadowIndex == 5 )
	{
		result.color = float4( 0.0, 1.0, 1.0, 1.0 );
	}

	//result.color.xyz *= lightColor;
	return;
#endif

	// pc.rpShadowMatrices contain model -> world -> shadow transformation for evaluation
	float4 shadowMatrixX = pc.rpShadowMatrices[ int ( shadowIndex * 4 + 0 ) ];
	float4 shadowMatrixY = pc.rpShadowMatrices[ int ( shadowIndex * 4 + 1 ) ];
	float4 shadowMatrixZ = pc.rpShadowMatrices[ int ( shadowIndex * 4 + 2 ) ];
	float4 shadowMatrixW = pc.rpShadowMatrices[ int ( shadowIndex * 4 + 3 ) ];

	float4 modelPosition = float4( fragment.texcoord7.xyz, 1.0 );

	float4 shadowTexcoord;
	shadowTexcoord.x = dot4( modelPosition, shadowMatrixX );
	shadowTexcoord.y = dot4( modelPosition, shadowMatrixY );
	shadowTexcoord.z = dot4( modelPosition, shadowMatrixZ );
	shadowTexcoord.w = dot4( modelPosition, shadowMatrixW );

	//float bias = 0.005 * tan( acos( ldotN ) );
	//bias = clamp( bias, 0, 0.01 );
	float bias = 0.001;

	shadowTexcoord.xyz /= shadowTexcoord.w;

	// receiver / occluder terminology like in ESM
	float receiver = shadowTexcoord.z * pc.rpScreenCorrectionFactor.w;
	//shadowTexcoord.z = shadowTexcoord.z * 0.999991;
	//shadowTexcoord.z = shadowTexcoord.z - bias;
	shadowTexcoord.w = float( shadowIndex );

	// multiple taps

#if 0
	float4 base = shadowTexcoord;

	base.xy += pc.rpJitterTexScale.xy * -0.5;

	float shadow = 0.0;

	//float stepSize = 1.0 / 16.0;
	float numSamples = 16;
	float stepSize = 1.0 / numSamples;

	float2 jitterTC = ( fragment.position.xy * pc.rpScreenCorrectionFactor.xy ) + pc.rpJitterTexOffset.ww;
	for( float n = 0.0; n < numSamples; n += 1.0 )
	{
		float4 jitter = base + t_Jitter.Sample( samp1, jitterTC.xy ) * pc.rpJitterTexScale;
		jitter.zw = shadowTexcoord.zw;

		shadow += t_Jitter.Sample( samp1, jitter.xy / jitter.z ).r;
		jitterTC.x += stepSize;
	}

	shadow *= stepSize;


#elif 0

	// Poisson Disk with White Noise used for years int RBDOOM-3-BFG

	const float2 poissonDisk[12] =
	{
		float2( 0.6111618, 0.1050905 ),
		float2( 0.1088336, 0.1127091 ),
		float2( 0.3030421, -0.6292974 ),
		float2( 0.4090526, 0.6716492 ),
		float2( -0.1608387, -0.3867823 ),
		float2( 0.7685862, -0.6118501 ),
		float2( -0.1935026, -0.856501 ),
		float2( -0.4028573, 0.07754025 ),
		float2( -0.6411021, -0.4748057 ),
		float2( -0.1314865, 0.8404058 ),
		float2( -0.7005203, 0.4596822 ),
		float2( -0.9713828, -0.06329931 )
	};

	float shadow = 0.0;

	// RB: casting a float to int and using it as index can really kill the performance ...
	float numSamples = 12.0; //int(pc.rpScreenCorrectionFactor.w);
	float stepSize = 1.0 / numSamples;

	float4 jitterTC = ( fragment.position * pc.rpScreenCorrectionFactor ) + pc.rpJitterTexOffset;
	float4 random = t_Jitter.Sample( s_Jitter, jitterTC.xy ) * PI;
	//float4 random = fragment.position;

	float2 rot;
	rot.x = cos( random.x );
	rot.y = sin( random.x );

	float shadowTexelSize = pc.rpScreenCorrectionFactor.z * pc.rpJitterTexScale.x;
	for( int i = 0; i < 12; i++ )
	{
		float2 jitter = poissonDisk[i];
		float2 jitterRotated;
		jitterRotated.x = jitter.x * rot.x - jitter.y * rot.y;
		jitterRotated.y = jitter.x * rot.y + jitter.y * rot.x;

		float4 shadowTexcoordJittered = float4( shadowTexcoord.xy + jitterRotated * shadowTexelSize, shadowTexcoord.z, shadowTexcoord.w );

		shadow += idtex2Dproj( samp1, t_ShadowMapArray, shadowTexcoordJittered.xywz ).r;
	}

	shadow *= stepSize;

#elif 1

#if 0

	// Poisson Disk with animated Blue Noise or Interleaved Gradient Noise

	const float2 poissonDisk[12] =
	{
		float2( 0.6111618, 0.1050905 ),
		float2( 0.1088336, 0.1127091 ),
		float2( 0.3030421, -0.6292974 ),
		float2( 0.4090526, 0.6716492 ),
		float2( -0.1608387, -0.3867823 ),
		float2( 0.7685862, -0.6118501 ),
		float2( -0.1935026, -0.856501 ),
		float2( -0.4028573, 0.07754025 ),
		float2( -0.6411021, -0.4748057 ),
		float2( -0.1314865, 0.8404058 ),
		float2( -0.7005203, 0.4596822 ),
		float2( -0.9713828, -0.06329931 )
	};

	float shadow = 0.0;

	// RB: casting a float to int and using it as index can really kill the performance ...
	float numSamples = 12.0;
	float stepSize = 1.0 / numSamples;

	float random = BlueNoise( fragment.position.xy, 1.0 );
	//float random = InterleavedGradientNoiseAnim( fragment.position.xy, pc.rpJitterTexOffset.w );

	random *= PI;

	float2 rot;
	rot.x = cos( random );
	rot.y = sin( random );

	float shadowTexelSize = pc.rpScreenCorrectionFactor.z * pc.rpJitterTexScale.x;
	for( int si = 0; si < 12; si++ )
	{
		float2 jitter = poissonDisk[si];
		float2 jitterRotated;
		jitterRotated.x = jitter.x * rot.x - jitter.y * rot.y;
		jitterRotated.y = jitter.x * rot.y + jitter.y * rot.x;

		// [0 .. 1] -> rectangle in atlas transform
		float2 shadowTexcoordAtlas = shadowTexcoord.xy * pc.rpJitterTexScale.y + pc.rpShadowAtlasOffsets[ shadowIndex ].xy;

		float2 shadowTexcoordJittered = shadowTexcoordAtlas.xy + jitterRotated * shadowTexelSize;

		shadow += t_ShadowAtlas.SampleCmpLevelZero( s_Shadow, shadowTexcoordJittered.xy, receiver );
	}

	shadow *= stepSize;


#else

	// Vogel Disk Sampling
	// https://twitter.com/panoskarabelas1/status/1222663889659355140

	// this approach is more dynamic and can be controlled by r_shadowMapSamples

	float shadow = 0.0;

	float numSamples = pc.rpJitterTexScale.w;
	float stepSize = 1.0 / numSamples;

	float vogelPhi = BlueNoise( fragment.position.xy, 1.0 );
	//float vogelPhi = InterleavedGradientNoiseAnim( fragment.position.xy, pc.rpJitterTexOffset.w );

#if defined( USE_RAYTRACED_SHADOWS )
	// fork: rpShadowAtlasOffsets[3].z = 1: every caster of this light is in the ray traced scene, so it
	// has no shadow map; the rays below give its whole shadow
	if( pc.rpShadowAtlasOffsets[3].z > 0.5 )
	{
		numSamples = 0.0;
		shadow = 1.0;
		stepSize = 1.0;
	}
#endif

	float shadowTexelSize = pc.rpScreenCorrectionFactor.z * pc.rpJitterTexScale.x;
	for( float si = 0.0; si < numSamples; si += 1.0 )
	{
		float2 jitter = VogelDiskSample( si, numSamples, vogelPhi );

#if USE_SHADOW_ATLAS
		// [0 .. 1] -> rectangle in atlas transform
		float2 shadowTexcoordAtlas = shadowTexcoord.xy * pc.rpJitterTexScale.y + pc.rpShadowAtlasOffsets[ shadowIndex ].xy;

		float2 shadowTexcoordJittered = shadowTexcoordAtlas + jitter * shadowTexelSize;

		shadow += t_ShadowAtlas.SampleCmpLevelZero( s_Shadow, shadowTexcoordJittered.xy, receiver );
#else
		float3 shadowTexcoordJittered = float3( shadowTexcoord.xy + jitter * shadowTexelSize, shadowTexcoord.w );

		shadow += t_ShadowMapArray.SampleCmpLevelZero( s_Shadow, shadowTexcoordJittered, receiver );
#endif
	}

	shadow *= stepSize;
#endif

#else

#if USE_SHADOW_ATLAS
	float2 uvShadow;
	uvShadow.x = shadowTexcoord.x;
	uvShadow.y = shadowTexcoord.y;

	// [0 .. 1] -> rectangle in atlas transform
	uvShadow = uvShadow * pc.rpJitterTexScale.y + pc.rpShadowAtlasOffsets[ shadowIndex ].xy;

	float shadow = t_ShadowAtlas.SampleCmpLevelZero( s_Shadow, uvShadow.xy, receiver );
#else
	float3 uvzShadow;
	uvzShadow.x = shadowTexcoord.x;
	uvzShadow.y = shadowTexcoord.y;
	uvzShadow.z = shadowTexcoord.w;
	float shadow = t_ShadowMapArray.SampleCmpLevelZero( samp2, uvzShadow, receiver );
#endif

#if 0
	if( shadowIndex == 0 )
	{
		result.color = float4( 1.0, 0.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 1 )
	{
		result.color = float4( 0.0, 1.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 2 )
	{
		result.color = float4( 0.0, 0.0, 1.0, 1.0 );
	}
	else if( shadowIndex == 3 )
	{
		result.color = float4( 1.0, 1.0, 0.0, 1.0 );
	}
	else if( shadowIndex == 4 )
	{
		result.color = float4( 1.0, 0.0, 1.0, 1.0 );
	}
	else if( shadowIndex == 5 )
	{
		result.color = float4( 0.0, 1.0, 1.0, 1.0 );
	}

	result.color.rgb *= shadow;
	return;
#endif

#endif

#if defined( USE_RAYTRACED_SHADOWS )
	// texcoord8 is the world space vector from the surface to the light
	float3 worldPosition = pc.rpGlobalLightOrigin.xyz - fragment.texcoord8.xyz;
	// fork: rpShadowAtlasOffsets[2].z = 2: the shadow denoiser has filtered this light's shadow already
	if( pc.rpShadowAtlasOffsets[2].z > 1.5 )
	{
		shadow *= t_ShadowMask[ int2( fragment.position.xy ) ];
	}
	else
	{
		shadow *= RayTracedShadow( worldPosition, pc.rpGlobalLightOrigin.xyz, pc.rpShadowAtlasOffsets[0].z, fragment.position.xy, pc.rpShadowAtlasOffsets[0].w,
								   uint( pc.rpShadowAtlasOffsets[1].z ) );
	}
#endif

	// fork: contact shadows
	shadow *= ContactShadow( fragment.texcoord7.xyz, fragment.position.xy, fragment.position.z );

	// allow shadows to fade out
	shadow = saturate( max( shadow, pc.rpJitterTexScale.z ) );

	float3 halfAngleVector = normalize( lightVector + viewVector );
	float hdotN = clamp( dot3( halfAngleVector, localNormal ), 0.0, 1.0 );

#if USE_PBR
	// RB: roughness 0 somehow is not shiny so we clamp it
	float roughness = max( 0.05, specMapSRGB.r );
	const float metallic = specMapSRGB.g;

	// the vast majority of real-world materials (anything not metal or gems) have F(0)
	// values in a very narrow range (~0.02 - 0.08)

	// approximate non-metals with linear RGB 0.04 which is 0.08 * 0.5 (default in UE4)
	const float3 dielectricColor = _float3( 0.04 );

	// derive diffuse and specular from albedo(m) base color
	const float3 baseColor = diffuseMap;

	float3 diffuseColor = baseColor * ( 1.0 - metallic );
	float3 specularColor = lerp( dielectricColor, baseColor, metallic );

#elif KENNY_PBR
	float3 diffuseColor = diffuseMap;
	float3 specularColor;
	float roughness;

	PBRFromSpecmap( specMapSRGB.rgb, specularColor, roughness );
#else
	float roughness = EstimateLegacyRoughness( specMapSRGB.rgb );

	float3 diffuseColor = diffuseMap;
	float3 specularColor = specMapSRGB.rgb; // RB: should be linear but it looks too flat
#endif

	// fork: wetness darkens and smooths the material and lays a water film over it
#if USE_PBR
	roughness = ApplyDecalRoughness( roughness, decalDetail );
	ApplyWetness( wet, pc.rpWetness, diffuseColor, roughness, metallic );
#else
	roughness = ApplyDecalRoughness( roughness, decalDetail );
	ApplyWetness( wet, pc.rpWetness, diffuseColor, roughness, 0.0 );
#endif

	// fork: sphere area lights (BRDF.inc.hlsl): the highlight takes the light from the nearest point of a
	// sphere around it, so it widens to match the soft shadows; texcoord0 is the unnormalised light vector
	float areaNormalization = 1.0;
	float3 specularLightVector = lightVector;
	if( pc.rpAreaLight.x > 0.0 )
	{
		specularLightVector = SphereLightSpecularDirection( fragment.texcoord0.xyz, localNormal, viewVector, pc.rpAreaLight.x, roughness, areaNormalization );
		halfAngleVector = normalize( specularLightVector + viewVector );
		hdotN = clamp( dot3( halfAngleVector, localNormal ), 0.0, 1.0 );
	}

	// fork: specular anti-aliasing - https://yusuketokuyoshi.com/papers/2021/Tokuyoshi2021SAA.pdf
	roughness = SpecularAntiAliasing( halfAngleVector, localNormal, roughness, pc.rpSpecularAA.xy );


	// RB FIXME or not: compensate r_lightScale 3 and the division of Pi
	//lambert *= 1.3;
	// see http://seblagarde.wordpress.com/2012/01/08/pi-or-not-to-pi-in-game-lighting-equation/
	//lambert /= PI;

	// pc.rpDiffuseModifier contains light color multiplier
	float3 lightColor = sRGBToLinearRGB( lightProj.xyz * lightFalloff.xyz );

	float vdotN = clamp( dot3( viewVector, localNormal ), 0.0, 1.0 );
	float vdotH = clamp( dot3( viewVector, halfAngleVector ), 0.0, 1.0 );
	float ldotH = clamp( dot3( specularLightVector, halfAngleVector ), 0.0, 1.0 );

	// keep in mind this is r_lightScale 3 * 2
	float3 reflectColor = specularColor * pc.rpSpecularModifier.rgb;

	// cheap approximation by ARM with only one division
	// http://community.arm.com/servlet/JiveServlet/download/96891546-19496/siggraph2015-mmg-renaldas-slides.pdf
	// page 26

	float rr = roughness * roughness;
	float rrrr = rr * rr;

	// disney GGX
	float D = ( hdotN * hdotN ) * ( rrrr - 1.0 ) + 1.0;
	float VFapprox = ( ldotH * ldotH ) * ( roughness + 0.5 );

#if KENNY_PBR
	// specular cook-torrance brdf (visibility, geo and denom in one)
	//float D = Distribution_GGX_Disney( hdotN, rr );
	//float Vis = Visibility_Schlick( vdotN, lambert, rr );
	//float3 F = Fresnel_Schlick( reflectColor, vdotH );
	//float3 specularLight = D * Vis * F;

	float3 specularLight = ( rrrr / ( 4.0 * D * D * VFapprox ) ) * ldotN * reflectColor;
#else
	float3 specularLight = ( rrrr / ( 4.0 * PI * D * D * VFapprox ) ) * ldotN * reflectColor;
#endif


#if 0
	result.color = float4( _float3( VFapprox ), 1.0 );
	return;
#endif

	//float3 diffuseColor = mix( diffuseMap, F0, metal ) * pc.rpDiffuseModifier.xyz;
	float3 diffuseLight = diffuseColor * lambert * ( pc.rpDiffuseModifier.xyz );

	// fork: the water film's highlight over the material, which it dims by what it reflects
	float3 color = ( ( diffuseLight + specularLight * areaNormalization ) * WetCoatAttenuation( wet, localNormal, viewVector ) +
					 WetCoatSpecular( wet, localNormal, lightVector, viewVector ) * pc.rpSpecularModifier.rgb ) * lightColor * fragment.color.rgb * shadow;

	result.color.rgb = color;
	result.color.a = 1.0;

	// r_parallaxDebug: the parallax height map, lit only by the light's falloff and projection
	if( pc.rpParallax.w > 1.5 )
	{
		float heightDebug = t_Height.Sample( s_Material, bumpUV ).r;
		result.color.rgb = heightDebug * lightColor * 0.25;
	}
}
