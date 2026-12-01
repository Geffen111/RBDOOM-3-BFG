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

// Wetness and clear coat: surfaces as after rain or a burst pipe, with no map or material edits.
//
// Wet surfaces darken where they are porous (rough), turn glossier, and carry a thin water film:
// a second, sharp specular lobe with water's Fresnel (F0 = 0.02) over the material's own. Floors
// (normals near world up) collect puddles: patches placed by world space noise, filling the
// darker texels first, where the water is smooth and flat, ignoring the bump map.
//
// pc.rpWetness: x = wetness 0..1 (0 = dry, everything here off), y = puddle coverage 0..1,
// z = 1 / puddle size in game units, w = a clear coat on dry smooth surfaces 0..1.
// pc.rpWetnessUp: xyz = world up in the draw's model space (the IBL shaders work in world space).

#ifndef WETNESS_INC_HLSL
#define WETNESS_INC_HLSL

struct WetSurface
{
	float	wet;		// 0..1 how wet the surface is
	float	puddle;		// 0..1 standing water
	float	coat;		// 0..1 strength of the water film (or clear coat) lobe
};

float WetHash( float3 p )
{
	p = frac( p * 0.3183099 + 0.1 );
	p *= 17.0;
	return frac( p.x * p.y * p.z * ( p.x + p.y + p.z ) );
}

float WetValueNoise( float3 x )
{
	float3 i = floor( x );
	float3 f = frac( x );
	f = f * f * ( 3.0 - 2.0 * f );
	return lerp( lerp( lerp( WetHash( i + float3( 0, 0, 0 ) ), WetHash( i + float3( 1, 0, 0 ) ), f.x ),
					   lerp( WetHash( i + float3( 0, 1, 0 ) ), WetHash( i + float3( 1, 1, 0 ) ), f.x ), f.y ),
				 lerp( lerp( WetHash( i + float3( 0, 0, 1 ) ), WetHash( i + float3( 1, 0, 1 ) ), f.x ),
					   lerp( WetHash( i + float3( 0, 1, 1 ) ), WetHash( i + float3( 1, 1, 1 ) ), f.x ), f.y ), f.z );
}

// geometricUp: the surface's own (not bump mapped) normal dotted with world up
// position: where to sample the puddle pattern, in game units; fill: 0..1, puddles fill low (dark) texels first
WetSurface WetnessMask( float4 params, float geometricUp, float3 position, float fill )
{
	WetSurface s;
	s.wet = 0.0;
	s.puddle = 0.0;
	s.coat = 0.0;

	if( params.x <= 0.0 )
	{
		return s;
	}

	// floors hold the water, walls stay damp, undersides mostly dry
	s.wet = params.x * ( geometricUp > 0.0 ? lerp( 0.6, 1.0, geometricUp ) : lerp( 0.6, 0.25, -geometricUp ) );

	if( params.y > 0.0 && geometricUp > 0.8 )
	{
		float3 p = position * params.z;
		float n = WetValueNoise( p ) * 0.65 + WetValueNoise( p * 2.7 + 13.1 ) * 0.35;
		float level = n * 0.8 + fill * 0.2;
		float flatness = saturate( ( geometricUp - 0.8 ) * 10.0 );
		s.puddle = saturate( ( params.y * params.x * 1.1 - level ) * 12.0 ) * flatness;
	}
	return s;
}

// what the water does to the material: porous (rough, non-metal) surfaces soak it up and darken;
// the surface turns glossier, and standing water is smooth. Also sets the film's (or a dry clear
// coat's, rpWetness.w, on glossy non-metals: painted panels, plastics) strength.
void ApplyWetness( inout WetSurface s, float4 params, inout float3 diffuseColor, inout float roughness, float metallic )
{
	s.coat = params.w * saturate( 1.0 - roughness * 2.0 ) * ( 1.0 - metallic );
	if( s.wet <= 0.0 )
	{
		return;
	}
	float porosity = saturate( roughness * 1.4 - 0.2 ) * ( 1.0 - metallic );
	diffuseColor *= lerp( 1.0, lerp( 1.0, 0.35, porosity ), s.wet );
	diffuseColor *= lerp( 1.0, 0.7, s.puddle );
	roughness = lerp( roughness, roughness * 0.55, s.wet );
	roughness = lerp( roughness, 0.06, s.puddle );
	s.coat = max( s.coat, saturate( s.wet * 0.85 + s.puddle ) );
}

// a puddle's surface is flat: lean the shading normal back to the geometric one (tangent space z)
float3 WetShadingNormal( WetSurface s, float3 localNormal )
{
	return normalize( lerp( localNormal, float3( 0.0, 0.0, 1.0 ), s.puddle ) );
}

static const float WET_COAT_ROUGHNESS = 0.08;

float WetCoatFresnel( float cosine )
{
	float f = 1.0 - saturate( cosine );
	float f2 = f * f;
	return 0.02 + 0.98 * f2 * f2 * f;
}

// the water film's specular for one light, in the same form (and r_lightScale units) as the
// interaction shaders' own specular term; N, L, V in one space
float WetCoatSpecular( WetSurface s, float3 N, float3 L, float3 V )
{
	if( s.coat <= 0.0 )
	{
		return 0.0;
	}
	float3 H = normalize( L + V );
	float ndotl = saturate( dot( N, L ) );
	float ndoth = saturate( dot( N, H ) );
	float ldoth = saturate( dot( L, H ) );
	float rr = WET_COAT_ROUGHNESS * WET_COAT_ROUGHNESS;
	float rrrr = rr * rr;
	float D = ( ndoth * ndoth ) * ( rrrr - 1.0 ) + 1.0;
	float VFapprox = ( ldoth * ldoth ) * ( WET_COAT_ROUGHNESS + 0.5 );
	return ( rrrr / ( 4.0 * 3.14159265 * D * D * VFapprox ) ) * ndotl * WetCoatFresnel( dot( V, H ) ) * s.coat;
}

// how much light the film reflects away before it reaches the material below
float WetCoatAttenuation( WetSurface s, float3 N, float3 V )
{
	return 1.0 - WetCoatFresnel( dot( N, V ) ) * s.coat;
}

#endif
