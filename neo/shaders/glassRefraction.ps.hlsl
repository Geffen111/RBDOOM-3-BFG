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

// fork: rough refraction for glass; see glassRefraction.vs.hlsl

#include "global_inc.hlsl"
#include "renderParmSet8.inc.hlsl"

// *INDENT-OFF*
Texture2D t_Scene	: register( t0 VK_DESCRIPTOR_SET( 0 ) );	// the scene behind the glass, with mips
Texture2D t_Normal	: register( t1 VK_DESCRIPTOR_SET( 0 ) );	// the glass's heat haze normal map
Texture2D t_Mask	: register( t2 VK_DESCRIPTOR_SET( 0 ) );	// the glass's own grime mask (alpha)

SamplerState LinearSampler : register( s0 VK_DESCRIPTOR_SET( 1 ) );

struct PS_IN
{
	float4 position		: SV_Position;
	float4 texcoord0	: TEXCOORD0_centroid;
	float4 texcoord1	: TEXCOORD1_centroid;
};

struct PS_OUT
{
	float4 color : SV_Target;
};
// *INDENT-ON*

void main( PS_IN fragment, out PS_OUT result )
{
	float grime = 0.0;
	if( pc.rpUser2.w > 0.0 )
	{
		grime = t_Mask.Sample( LinearSampler, fragment.texcoord0.xy ).a;
	}
	float roughness = saturate( pc.rpUser2.y + pc.rpUser2.z * grime );

	float distance = max( fragment.texcoord1.z, 1.0 );
	float2 offset;
	if( pc.rpUser2.x >= 0.0 )
	{
		// the glass's heat haze distortion, as heatHaze.vs/ps.hlsl compute it
		float4 bump = t_Normal.Sample( LinearSampler, fragment.texcoord0.xy ) * 2.0 - 1.0;
		offset = bump.wy * min( 0.56 / distance, 0.02 ) * pc.rpUser2.x;
	}
	else
	{
		// thicker glass, and glass seen at a slant, shifts what is behind it more
		offset = fragment.texcoord1.xy * float2( 1.0, -1.0 ) * ( -pc.rpUser2.x / distance );
	}

	uint width, height, levels;
	t_Scene.GetDimensions( 0, width, height, levels );
	float2 uv = saturate( vposToScreenPosTexCoord( fragment.position.xy ) + offset );

	// roughness to a blur: the lobe's width in pixels, as a mip level
	float lod = clamp( log2( max( roughness * roughness * float( height ) * 0.25, 1.0 ) ), 0.0, float( levels - 1 ) );

	result.color = float4( t_Scene.SampleLevel( LinearSampler, uv, lod ).rgb, 1.0 );
}
