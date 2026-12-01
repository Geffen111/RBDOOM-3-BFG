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

// Geometry buffer with the guide buffers DLSS Ray Reconstruction needs.
//
// Drawn instead of builtin/gbuffer while Ray Reconstruction is on, with the ambient IBL vertex shader
// and binding layout, so it sees the same material textures, texture matrices and parallax offset as
// the lighting passes. Target 0 is the engine's _currentNormals, encoded exactly as builtin/gbuffer
// writes it, so SSAO and SSR read the same data either way. The other three are for Ray Reconstruction:
// world space normal with linear roughness in w, diffuse albedo, and specular albedo (the directional
// albedo of the specular lobe, as the DLSS-RR integration guide's appendix computes it).
//
// The material decode follows ambient_lighting_IBL.ps.hlsl: PBR materials read roughness and metal
// from their RMAO map, legacy Doom 3 specular maps go through the same PBRFromSpecmap estimate.

#include "global_inc.hlsl"
#include "renderParmSet9.inc.hlsl"

#include "BRDF.inc.hlsl"
#include "wetness.inc.hlsl"


// *INDENT-OFF*
Texture2D t_Normal				: register( t0 VK_DESCRIPTOR_SET( 1 ) );
Texture2D t_Specular			: register( t1 VK_DESCRIPTOR_SET( 1 ) );
Texture2D t_BaseColor			: register( t2 VK_DESCRIPTOR_SET( 1 ) );
Texture2D t_Height				: register( t13 VK_DESCRIPTOR_SET( 1 ) );	// parallax occlusion height map

#include "parallax.inc.hlsl"
#include "detail_normal.inc.hlsl"
#include "decal_detail.inc.hlsl"

SamplerState s_Material			: register( s0 VK_DESCRIPTOR_SET( 3 ) ); // (Wrap) Anisotropic sampler
SamplerState s_LinearClamp		: register( s1 VK_DESCRIPTOR_SET( 3 ) ); // unused, part of the shared layout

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
	float4 color		: COLOR0;
};

struct PS_OUT
{
	float4 normals			: SV_Target0;	// _currentNormals
	float4 normalRoughness	: SV_Target1;	// world space normal, linear roughness
	float4 diffuseAlbedo	: SV_Target2;
	float4 specularAlbedo	: SV_Target3;
};
// *INDENT-ON*

// DLSS-RR Integration Guide, appendix "Specular Albedo Calculation" [Ray Tracing Gems, chapter 32]
float3 EnvBRDFApprox2( float3 specularColor, float alpha, float NoV )
{
	NoV = abs( NoV );

	float4 X;
	X.x = 1.0;
	X.y = NoV;
	X.z = NoV * NoV;
	X.w = NoV * X.z;

	float4 Y;
	Y.x = 1.0;
	Y.y = alpha;
	Y.z = alpha * alpha;
	Y.w = alpha * Y.z;

	float2x2 M1 = float2x2( 0.99044, -1.28514, 1.29678, -0.755907 );
	float3x3 M2 = float3x3( 1.0, 2.92338, 59.4188, 20.3225, -27.0302, 222.592, 121.563, 626.13, 316.627 );
	float2x2 M3 = float2x2( 0.0365463, 3.32707, 9.0632, -9.04756 );
	float3x3 M4 = float3x3( 1.0, 3.59685, -1.36772, 9.04401, -16.3174, 9.22949, 5.56589, 19.7886, -20.2123 );

	float bias = dot( mul( M1, X.xy ), Y.xy ) * rcp( dot( mul( M2, X.xyw ), Y.xyw ) );
	float scale = dot( mul( M3, X.xy ), Y.xy ) * rcp( dot( mul( M4, X.xzw ), Y.xyw ) );

	// a hack for a specular reflectance of 0
	bias *= saturate( specularColor.g * 50.0 );

	return mad( specularColor, max( 0.0, scale ), max( 0.0, bias ) );
}

void main( PS_IN fragment, out PS_OUT result )
{
	float2 baseUV = fragment.texcoord1.xy;
	float2 bumpUV = fragment.texcoord0.xy;
	float2 specUV = fragment.texcoord2.xy;

	// PSX affine texture mapping
	if( pc.rpPSXDistortions.z > 0.0 )
	{
		baseUV /= fragment.texcoord0.z;
		bumpUV /= fragment.texcoord0.z;
		specUV /= fragment.texcoord0.z;
	}

	// parallax occlusion mapping, so the guides line up with the lit image
	if( pc.rpParallax.x > 0.0 && pc.rpPSXDistortions.z <= 0.0 )
	{
		float3 parallaxView = ParallaxTangentView( pc.rpGlobalEyePos.xyz - fragment.texcoord7.xyz, fragment.texcoord4, fragment.texcoord5, fragment.texcoord6 );
		float2 parallaxOffset = ParallaxOcclusionOffset( t_Height, s_Material, bumpUV, parallaxView, pc.rpParallax, pc.rpBumpMatrixS, pc.rpBumpMatrixT );
		bumpUV += parallaxOffset;
		baseUV += ParallaxTransferOffset( parallaxOffset, pc.rpBumpMatrixS, pc.rpBumpMatrixT, pc.rpDiffuseMatrixS, pc.rpDiffuseMatrixT );
		specUV += ParallaxTransferOffset( parallaxOffset, pc.rpBumpMatrixS, pc.rpBumpMatrixT, pc.rpSpecularMatrixS, pc.rpSpecularMatrixT );
	}

	float4 bumpMap =		t_Normal.Sample( s_Material, bumpUV );
	float4 YCoCG =			t_BaseColor.Sample( s_Material, baseUV );
	float4 specMapSRGB =	t_Specular.Sample( s_Material, specUV );
	float4 specMap =		sRGBAToLinearRGBA( specMapSRGB );

	float3 diffuseMap = sRGBToLinearRGB( DecodeDiffuseMap( YCoCG, pc.rpSpecularAA.y ) );

	// _currentNormals, exactly as builtin/gbuffer.ps.hlsl computes it
	{
		float3 bump = bumpMap.xyz * 2.0 - 1.0;
		float3 localNormal = float3( bumpMap.w * 2.0 - 1.0, bump.y, 0.0 );
		localNormal.z = sqrt( 1.0 - dot3( localNormal, localNormal ) );

		float3 globalNormal;
		globalNormal.x = dot3( localNormal, fragment.texcoord4 );
		globalNormal.y = dot3( localNormal, fragment.texcoord5 );
		globalNormal.z = dot3( localNormal, fragment.texcoord6 );

		result.normals.rgb = ( globalNormal.xyz * 0.5 + 0.5 ) * fragment.color.rgb;
		result.normals.a = 1.0;
	}

	// shading normal, as the lighting passes compute it
	float3 localNormal;
	localNormal.xy = bumpMap.wy - 0.5;
	localNormal.z = sqrt( abs( dot( localNormal.xy, localNormal.xy ) - 0.25 ) );
	localNormal = normalize( localNormal );
	localNormal = ApplyDetailNormal( s_Material, bumpUV, localNormal, pc.rpSpecularAA );	// fork: detail normals
	float4 decalDetail = LoadDecalDetail( fragment.position.xy );	// fork: decal surface detail
	localNormal = ApplyDecalNormal( localNormal, decalDetail, fragment.texcoord0.xy, fragment.texcoord7.xyz );

	float3 globalNormal;
	globalNormal.x = dot3( localNormal, fragment.texcoord4 );
	globalNormal.y = dot3( localNormal, fragment.texcoord5 );
	globalNormal.z = dot3( localNormal, fragment.texcoord6 );
	globalNormal = normalize( globalNormal );

	float3 globalView = normalize( pc.rpGlobalEyePos.xyz - fragment.texcoord7.xyz );
	float vDotN = saturate( dot3( globalView, globalNormal ) );

#if USE_PBR
	const float metallic = specMapSRGB.g;
	float roughness = specMapSRGB.r;

	// approximate non-metals with linear RGB 0.04, as the lighting passes do
	const float3 dielectricColor = _float3( 0.04 );

	float3 diffuseColor = diffuseMap * ( 1.0 - metallic );
	float3 specularColor = lerp( dielectricColor, diffuseMap, metallic );
#elif KENNY_PBR
	float3 diffuseColor = diffuseMap;
	float3 specularColor;
	float roughness;

	PBRFromSpecmap( specMapSRGB.rgb, specularColor, roughness );
#else
	float roughness = EstimateLegacyRoughness( specMapSRGB.rgb );

	float3 diffuseColor = diffuseMap;
	float3 specularColor = specMap.rgb;
#endif

	// fork: wetness, as the lighting passes apply it, so reflections and Ray Reconstruction follow it
	float3 wetGeometricNormal = normalize( float3( fragment.texcoord4.z, fragment.texcoord5.z, fragment.texcoord6.z ) );
	WetSurface wet = WetnessMask( pc.rpWetness, wetGeometricNormal.z, fragment.texcoord7.xyz, dot( diffuseMap, float3( 0.2126, 0.7152, 0.0722 ) ) );
#if USE_PBR
	roughness = ApplyDecalRoughness( roughness, decalDetail );
	ApplyWetness( wet, pc.rpWetness, diffuseColor, roughness, metallic );
#else
	roughness = ApplyDecalRoughness( roughness, decalDetail );
	ApplyWetness( wet, pc.rpWetness, diffuseColor, roughness, 0.0 );
#endif
	globalNormal = normalize( lerp( globalNormal, wetGeometricNormal, wet.puddle ) );
	vDotN = saturate( dot3( globalView, globalNormal ) );

	// Vertex coloured stages (blended terrain) are drawn additively, weighted by the vertex colour,
	// so the weights of complementary stages sum to one. Diffuse albedo takes the colour as a tint;
	// the other guides take it as a weight.
	const float weight = dot( fragment.color.rgb, _float3( 1.0 / 3.0 ) );

	result.normalRoughness = float4( globalNormal, saturate( roughness ) ) * weight;
	result.diffuseAlbedo = float4( saturate( diffuseColor ) * fragment.color.rgb, 1.0 );
	float coatF = WetCoatFresnel( vDotN ) * wet.coat;
	result.specularAlbedo = float4( saturate( EnvBRDFApprox2( specularColor, roughness * roughness, vDotN ) * ( 1.0 - coatF ) + coatF ) * weight, 1.0 );
}
