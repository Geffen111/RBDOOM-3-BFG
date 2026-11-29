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

// builtin/texture_color for translucent stages, with two additions:
//
// Soft particles: the stage fades out over rpTranslucent.x game units in front of the opaque surface
// behind it, instead of cutting a hard line where its quad meets the wall.
//
// Volumetric fog at the stage's own depth: translucent surfaces draw after the fog has been applied
// to the opaque scene, so each one is fogged here with the integrated froxel volume at its depth.
// For a layer of colour c and coverage a in front of the fogged background, with T the transmittance
// and S the in-scattered light from the camera to the layer, the exact result is
//     (1 - a) * fogged background + a * ( T * c + S )
// so alpha blended stages output T * c + S, and additive stages, which add a * c, output T * c.
// Modulating stages cannot add S through their blend; they fade towards no change by T.

#include "global_inc.hlsl"
#include "renderParmSet16.inc.hlsl"


// *INDENT-OFF*
Texture2D			t_BaseColor		: register( t0 VK_DESCRIPTOR_SET( 1 ) );
Texture2D<float>	t_LinearDepth	: register( t1 VK_DESCRIPTOR_SET( 1 ) );	// distance along the view direction of the opaque scene
Texture3D<float4>	t_Fog			: register( t2 VK_DESCRIPTOR_SET( 1 ) );	// rgb in-scattered light, a transmittance, from the camera

SamplerState		s_Sampler		: register( s0 VK_DESCRIPTOR_SET( 2 ) );
SamplerState		s_LinearClamp	: register( s1 VK_DESCRIPTOR_SET( 2 ) );

struct PS_IN {
	float4 position		: SV_POSITION;
	float3 texcoord0	: TEXCOORD0_centroid;
	float  viewDepth	: TEXCOORD1;
	float4 color		: COLOR0;
};

struct PS_OUT {
	float4 color : SV_Target0;
};
// *INDENT-ON*

// blend modes, as idRenderBackend picks them from the stage's blend functions
#define BLEND_OTHER			0
#define BLEND_ADD			1	// ( one | src alpha, one )
#define BLEND_ALPHA			2	// ( src alpha, one minus src alpha )
#define BLEND_PREMULTIPLIED	3	// ( one, one minus src alpha )
#define BLEND_MODULATE		4	// ( dst color, zero ) or ( zero, src color )
#define BLEND_OPAQUE		5	// ( one, zero )

void main( in PS_IN fragment, out PS_OUT result )
{
	float2 uv = fragment.texcoord0.xy;

	// PSX affine texture mapping
	if( pc.rpPSXDistortions.z > 0.0 )
	{
		uv /= fragment.texcoord0.z;
	}

	float4 color = t_BaseColor.Sample( s_Sampler, uv ) * fragment.color;
	clip( color.a - pc.rpAlphaTest.x );
	color = sRGBAToLinearRGBA( color );

	const int mode = int( pc.rpTranslucent.y );
	const float distance = fragment.viewDepth;

	float fade = 1.0;
	if( pc.rpTranslucent.x > 0.0 )
	{
		float sceneDistance = t_LinearDepth.Load( int3( fragment.position.xy, 0 ) );
		fade = saturate( ( sceneDistance - distance ) / pc.rpTranslucent.x );
	}

	float3 inScattered = float3( 0.0, 0.0, 0.0 );
	float transmittance = 1.0;
	if( pc.rpTranslucent.z > 0.0 )
	{
		float slice = log( max( distance, pc.rpFogVolume.x ) / pc.rpFogVolume.x ) * pc.rpFogVolume.y;

		float3 texcoord;
		texcoord.xy = fragment.position.xy * pc.rpFogScreen.xy;
		texcoord.z = ( slice - 0.5 ) * pc.rpFogVolume.z;	// texel z holds the integral up to the far side of slice z

		float4 fog = t_Fog.SampleLevel( s_LinearClamp, texcoord, 0 );

		// nearer than the first slice's far side: fade in from no fog, as volumetric_apply does
		if( slice < 1.0 )
		{
			fog = lerp( float4( 0.0, 0.0, 0.0, 1.0 ), fog, saturate( slice ) );
		}

		inScattered = fog.rgb;
		transmittance = fog.a;
	}

	if( mode == BLEND_ADD )
	{
		color.rgb *= transmittance * fade;
		color.a *= fade;
	}
	else if( mode == BLEND_ALPHA )
	{
		color.rgb = color.rgb * transmittance + inScattered;
		color.a *= fade;
	}
	else if( mode == BLEND_PREMULTIPLIED )
	{
		color.rgb = ( color.rgb * transmittance + inScattered * color.a ) * fade;
		color.a *= fade;
	}
	else if( mode == BLEND_MODULATE )
	{
		color.rgb = lerp( float3( 1.0, 1.0, 1.0 ), color.rgb, transmittance * fade );
		color.a = lerp( 1.0, color.a, transmittance * fade );
	}
	else if( mode == BLEND_OPAQUE )
	{
		color.rgb = color.rgb * transmittance + inScattered;
	}
	else
	{
		color *= fade;
	}

	result.color = color;

	// r_softParticleDebug
	if( pc.rpTranslucent.w == 1.0 )
	{
		result.color = float4( fade, fade, fade, 1.0 );
	}
	else if( pc.rpTranslucent.w == 2.0 )
	{
		float sceneDistance = t_LinearDepth.Load( int3( fragment.position.xy, 0 ) );
		result.color = float4( frac( sceneDistance / 256.0 ), frac( distance / 256.0 ), 0.0, 1.0 );
	}
	else if( pc.rpTranslucent.w == 3.0 )
	{
		result.color = float4( saturate( color.rgb ), 1.0 );
	}
	else if( pc.rpTranslucent.w == 4.0 )
	{
		result.color = float4( transmittance, transmittance, transmittance, 1.0 );
	}
	else if( pc.rpTranslucent.w == 5.0 )
	{
		result.color = float4( inScattered, 1.0 );
	}
}
