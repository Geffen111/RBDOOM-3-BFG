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

// Detail normals: a fine, tiling surface grain (globalImages->detailNormalImage, generated noise) blended
// onto world materials' bump-mapped normals, so surfaces keep some texture up close where the material's
// own maps run out of resolution. It fades out where its texels shrink below a pixel, so it never adds
// shimmer at a distance.
//
// Material set (descriptor set 1), t14: rg = the pitted grain, ba = the brushed grain (streaks along u).
// Parameters ride in rpSpecularAA.zw: z = strength (0 = off), negative for the brushed grain;
// w = detail repeats per bump map repeat, negative to brush along v.

Texture2D				t_DetailNormal		: register( t14 VK_DESCRIPTOR_SET( 1 ) );

#define DETAIL_NORMAL_SIZE	256.0

float3 ApplyDetailNormal( SamplerState s, float2 bumpUV, float3 localNormal, float4 parms )
{
	if( parms.z == 0.0 )
	{
		return localNormal;
	}

	const float strength = abs( parms.z );
	const bool brushed = parms.z < 0.0;
	const bool alongV = parms.w < 0.0;

	float2 uv = bumpUV * abs( parms.w );
	if( alongV )
	{
		uv = uv.yx;
	}

	// detail texels per pixel: full strength from a quarter to one; gone by four (its second mip), where
	// it would alias, and by a sixteenth, where one texel spreads into a broad smear right up close
	float2 uvDX = ddx( uv );
	float2 uvDY = ddy( uv );
	float2 dx = uvDX * DETAIL_NORMAL_SIZE;
	float2 dy = uvDY * DETAIL_NORMAL_SIZE;
	float texelsPerPixel = sqrt( max( dot( dx, dx ), dot( dy, dy ) ) );
	const float lod = log2( max( texelsPerPixel, 1e-4 ) );
	float fade = saturate( 1.0 - 0.5 * lod ) * saturate( 0.5 * ( lod + 4.0 ) );
	if( fade <= 0.0 )
	{
		return localNormal;
	}

	// explicit gradients: the fade branch above differs between neighbouring pixels
	float4 grain = t_DetailNormal.SampleGrad( s, uv, uvDX, uvDY );
	float2 detail = ( brushed ? grain.zw : grain.xy ) * 2.0 - 1.0;
	if( alongV )
	{
		detail = detail.yx;
	}

	// whiteout-style blend: tilt the material's normal by the detail slope
	return normalize( float3( localNormal.xy + detail * ( strength * fade ) * localNormal.z, localNormal.z ) );
}
