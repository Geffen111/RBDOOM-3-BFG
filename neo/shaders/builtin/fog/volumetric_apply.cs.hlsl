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

// Volumetric fog: fogs the HDR scene colour with the integrated froxel volume, looked up at each
// pixel's depth.

#include "volumetric_common.inc.hlsl"

Texture2D<float>		t_Depth			: register( t0 );
Texture3D<float4>		t_Integrated	: register( t1 );

SamplerState			s_Linear		: register( s0 );

VK_IMAGE_FORMAT( "rgba16f" ) RWTexture2D<float4> u_Color : register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( threadId.xy >= uint2( g_Fog.renderSize.xy ) ) )
	{
		return;
	}

	float depth = t_Depth[ threadId.xy ];

	// RBDOOM's infinite far plane projection: window z = 0.999 - zNear / distance
	float distance = g_Fog.viewOrigin.w / max( 0.999 - depth, 1e-6 );

	float slice = VolumetricDistanceToSlice( distance );

	// dither the lookup by up to half a froxel, so the froxel edges turn into noise that TAA or DLSS averages
	float2 dither = float2( VolumetricNoise( float2( threadId.xy ), g_Fog.frameParams.x ), VolumetricNoise( float2( threadId.yx ) + 17.0, g_Fog.frameParams.x ) ) - 0.5;
	if( g_Fog.frameParams.w != 0.0 )
	{
		dither = float2( 0.0, 0.0 );
	}

	float3 texcoord;
	texcoord.xy = ( float2( threadId.xy ) + 0.5 + dither * g_Fog.frameParams.z ) / ( g_Fog.frameParams.z * g_Fog.volumeSize.xy );
	texcoord.z = ( slice - 0.5 + dither.x * 0.5 ) * g_Fog.volumeSize.w;	// texel z holds the integral up to the far side of slice z

	float4 fog = t_Integrated.SampleLevel( s_Linear, texcoord, 0 );

	// nearer than the first slice's far side: fade in from no fog
	if( slice < 1.0 )
	{
		fog = lerp( float4( 0.0, 0.0, 0.0, 1.0 ), fog, saturate( slice ) );
	}

	float4 color = u_Color[ threadId.xy ];
	if( g_Fog.frameParams.w == 1.0 )
	{
		color.rgb = fog.rgb;
	}
	else if( g_Fog.frameParams.w == 2.0 )
	{
		color.rgb = fog.aaa;
	}
	else
	{
		color.rgb = color.rgb * fog.a + fog.rgb;
	}
	u_Color[ threadId.xy ] = color;
}
