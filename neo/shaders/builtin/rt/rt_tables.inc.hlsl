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

// The ray traced scene's hit tables (see RayTracingScene.h): what a ray query needs to find the
// surface, texture coordinates and material of the triangle it hit.
//
// An instance's InstanceContributionToHitGroupIndex is the table index of its BLAS's first geometry,
// so a hit's entry is that plus its GeometryIndex. Vertices are idDrawVert (32 bytes), indices 16 bit
// and relative to the geometry's vertexOffset, both in bindless ByteAddressBuffers.
//
// The including file defines the registers of the tables and of the material sampler first:
// RT_GEOMETRY_TABLE_REGISTER, RT_MATERIAL_TABLE_REGISTER (t#) and RT_MATERIAL_SAMPLER_REGISTER (s#),
// or instead of the last RT_MATERIAL_SAMPLER, the name of a wrapping sampler it already declares.
// RT_TABLES_ALPHA_TEST_ONLY leaves out what needs global_inc.hlsl (RTDecodeColor), for shaders
// that only alpha test.

#define RT_GEOMETRY_ALPHA_TESTED	1
#define RT_GEOMETRY_TRANSLUCENT		2	// glass and glows: only reflection rays see them, as a layer
#define RT_GEOMETRY_NO_SELF_SHADOW	4	// noselfshadow: shadow rays from its own entity pass through

#define RT_MATERIAL_DIFFUSE_YCOCG	1
#define RT_MATERIAL_ALPHA_TEST		2
#define RT_MATERIAL_EMISSIVE_YCOCG	4
#define RT_MATERIAL_EMISSIVE		8
#define RT_MATERIAL_TWO_SIDED		16
#define RT_MATERIAL_TRANSLUCENT		32
#define RT_MATERIAL_FILTER			64	// the diffuse slot multiplies what lies behind
#define RT_MATERIAL_BLEND			128	// the diffuse slot is blended over it by its alpha
#define RT_MATERIAL_GLASS_ENV		256	// an additive environment cubemap: the probe reflected off the glass
#define RT_MATERIAL_GLASS_MASK		512	// the alpha slot holds the mask that weights it

#define RT_MASK_SHADOW				1
#define RT_MASK_REFLECTION_ONLY		2

struct RTGeometry
{
	uint	vertexBuffer;
	uint	vertexOffset;
	uint	indexBuffer;
	uint	indexOffset;
	uint	material;
	uint	flags;
	uint2	pad;
};

struct RTMaterial
{
	uint	diffuseTexture;
	uint	alphaTexture;
	uint	emissiveTexture;
	uint	flags;
	float4	diffuseS;
	float4	diffuseT;
	float4	diffuseColor;
	float4	alphaS;
	float4	alphaT;
	float4	emissiveS;
	float4	emissiveT;
	float4	emissiveColor;
	float	alphaRef;
	float3	envColor;		// RT_MATERIAL_GLASS_ENV: the environment stage's colour
};

Texture2D			t_BindlessTextures[]	: register( t0, space1 );
ByteAddressBuffer	t_BindlessBuffers[]		: register( t0, space2 );

StructuredBuffer<RTGeometry>	t_Geometries		: register( RT_GEOMETRY_TABLE_REGISTER );
StructuredBuffer<RTMaterial>	t_Materials			: register( RT_MATERIAL_TABLE_REGISTER );
#if !defined( RT_MATERIAL_SAMPLER )
SamplerState					s_MaterialSampler	: register( RT_MATERIAL_SAMPLER_REGISTER );
#define RT_MATERIAL_SAMPLER		s_MaterialSampler
#endif

struct RTVertex
{
	float3	position;	// object space
	float2	texcoord;
	float3	normal;		// object space
};

// the three 16 bit indices of a triangle
uint3 RTLoadTriangle( RTGeometry geometry, uint primitive )
{
	uint byteOffset = geometry.indexOffset + primitive * 6;
	uint aligned = byteOffset & ~3u;
	uint2 words = t_BindlessBuffers[ NonUniformResourceIndex( geometry.indexBuffer ) ].Load2( aligned );

	uint3 indexes;
	if( byteOffset & 2u )
	{
		indexes = uint3( words.x >> 16, words.y & 0xFFFF, words.y >> 16 );
	}
	else
	{
		indexes = uint3( words.x & 0xFFFF, words.x >> 16, words.y & 0xFFFF );
	}
	return indexes;
}

RTVertex RTLoadVertex( RTGeometry geometry, uint index )
{
	uint address = geometry.vertexOffset + index * 32;
	ByteAddressBuffer vertices = t_BindlessBuffers[ NonUniformResourceIndex( geometry.vertexBuffer ) ];

	uint4 a = vertices.Load4( address );		// xyz, st
	uint normalBytes = vertices.Load( address + 16 );

	RTVertex v;
	v.position = asfloat( a.xyz );
	v.texcoord = f16tof32( uint2( a.w & 0xFFFF, a.w >> 16 ) );
	v.normal = float3( normalBytes & 0xFF, ( normalBytes >> 8 ) & 0xFF, ( normalBytes >> 16 ) & 0xFF ) * ( 2.0 / 255.0 ) - 1.0;
	return v;
}

// a hit's surface, interpolated with the triangle's barycentrics
struct RTSurface
{
	float2	texcoord;
	float3	normal;				// object space, interpolated
	float3	geometricNormal;	// object space, from the winding
	float	texelArea;			// texture coordinate area over object space area, for the ray cone LOD
};

RTSurface RTLoadSurface( RTGeometry geometry, uint primitive, float2 barycentrics )
{
	uint3 indexes = RTLoadTriangle( geometry, primitive );
	RTVertex v0 = RTLoadVertex( geometry, indexes.x );
	RTVertex v1 = RTLoadVertex( geometry, indexes.y );
	RTVertex v2 = RTLoadVertex( geometry, indexes.z );

	float3 weights = float3( 1.0 - barycentrics.x - barycentrics.y, barycentrics.x, barycentrics.y );

	RTSurface s;
	s.texcoord = v0.texcoord * weights.x + v1.texcoord * weights.y + v2.texcoord * weights.z;
	s.normal = v0.normal * weights.x + v1.normal * weights.y + v2.normal * weights.z;

	float3 edge1 = v1.position - v0.position;
	float3 edge2 = v2.position - v0.position;
	float3 cross12 = cross( edge1, edge2 );
	float worldArea = length( cross12 );
	s.geometricNormal = cross12 / max( worldArea, 1e-8 );

	float2 uv1 = v1.texcoord - v0.texcoord;
	float2 uv2 = v2.texcoord - v0.texcoord;
	float uvArea = abs( uv1.x * uv2.y - uv1.y * uv2.x );
	s.texelArea = uvArea / max( worldArea, 1e-8 );
	return s;
}

float2 RTStageTexcoord( float2 texcoord, float4 S, float4 T )
{
	float3 st = float3( texcoord, 1.0 );
	return float2( dot( st, S.xyw ), dot( st, T.xyw ) );
}

// mip level for a ray cone of this width at the hit (Akenine-Moller et al., "Texture Level of Detail
// Strategies for Real-Time Ray Tracing", Ray Tracing Gems chapter 20)
float RTTextureLod( uint texture, float texelArea, float coneWidth, float cosine )
{
	uint width, height;
	t_BindlessTextures[ NonUniformResourceIndex( texture ) ].GetDimensions( width, height );
	float lambda = 0.5 * log2( max( texelArea * width * height, 1e-12 ) );
	return max( 0.0, lambda + log2( max( coneWidth, 1e-6 ) ) - log2( max( abs( cosine ), 0.05 ) ) );
}

float4 RTSampleTexture( uint texture, float2 texcoord, float lod )
{
	return t_BindlessTextures[ NonUniformResourceIndex( texture ) ].SampleLevel( RT_MATERIAL_SAMPLER, texcoord, lod );
}

#if !defined( RT_TABLES_ALPHA_TEST_ONLY )
float3 RTDecodeColor( float4 texel, bool ycocg )
{
	float3 rgb = ycocg ? float3( ConvertYCoCgToRGB( half4( texel ) ) ) : texel.rgb;
	return sRGBToLinearRGB( rgb );
}
#endif

// false where an alpha tested surface has a hole
bool RTAlphaTest( RTGeometry geometry, uint primitive, float2 barycentrics )
{
	// translucent layers never stop a ray; the reflection trace applies them itself
	if( geometry.flags & RT_GEOMETRY_TRANSLUCENT )
	{
		return false;
	}
	if( ( geometry.flags & RT_GEOMETRY_ALPHA_TESTED ) == 0 )
	{
		return true;
	}

	RTMaterial material = t_Materials[ geometry.material ];
	if( ( material.flags & RT_MATERIAL_ALPHA_TEST ) == 0 )
	{
		return true;
	}

	RTSurface surface = RTLoadSurface( geometry, primitive, barycentrics );
	float2 texcoord = RTStageTexcoord( surface.texcoord, material.alphaS, material.alphaT );
	float alpha = RTSampleTexture( material.alphaTexture, texcoord, 0.0 ).a;
	return alpha >= material.alphaRef;
}
