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

// Decal surface detail: blend-only decals (blood, scorch marks, bullet impacts), which only darken
// the colour of what they cover, are drawn first into a screen-space decal buffer
// (idRenderBackend::DrawDecalBuffer, builtin/decal_buffer.ps.hlsl). Its texels hold
//   xy = the decals' relief as a height gradient per screen pixel (game units per pixel),
//   z  = a roughness offset (blood is wet), premultiplied by coverage,
//   w  = coverage.
// The lighting, ambient and RR guide shaders read it at their own pixel and fold the relief into
// the surface's tangent space normal, so lights, reflections and denoisers all see it.
//
// Material set (descriptor set 1), t17. Without decals the buffer is black and nothing changes.

Texture2D				t_DecalBuffer		: register( t17 VK_DESCRIPTOR_SET( 1 ) );

float4 LoadDecalDetail( float2 pixel )
{
	return t_DecalBuffer.Load( int3( int2( pixel ), 0 ) );
}

// uv: the bump map's texture coordinates (not parallax shifted), position: any space (model or world),
// both straight from the interpolators. Call outside branches: it takes screen derivatives.
float3 ApplyDecalNormal( float3 localNormal, float4 decal, float2 uv, float3 position )
{
	float2 uvX = ddx( uv );
	float2 uvY = ddy( uv );
	float3 pX = ddx( position );
	float3 pY = ddy( position );

	float det = uvX.x * uvY.y - uvX.y * uvY.x;
	if( abs( det ) < 1e-14 || ( decal.x == 0.0 && decal.y == 0.0 ) )
	{
		return localNormal;
	}

	// the screen gradients as gradients along the texture's u and v, which the tangent frame follows
	float invDet = 1.0 / det;
	float hU = ( decal.x * uvY.y - decal.y * uvX.y ) * invDet;
	float hV = ( decal.y * uvX.x - decal.x * uvY.x ) * invDet;
	float3 pU = ( pX * uvY.y - pY * uvX.y ) * invDet;
	float3 pV = ( pY * uvX.x - pX * uvY.x ) * invDet;

	// slope per game unit along the tangent and bitangent
	float2 slope = float2( hU * rsqrt( max( dot( pU, pU ), 1e-12 ) ), hV * rsqrt( max( dot( pV, pV ), 1e-12 ) ) );
	slope = clamp( slope, -3.0, 3.0 );

	return normalize( localNormal - float3( slope, 0.0 ) );
}

float ApplyDecalRoughness( float roughness, float4 decal )
{
	return clamp( roughness + decal.z, 0.04, 1.0 );
}
