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

// Ray traced shadows: skins a GPU skinned mesh into plain float3 positions for a BLAS build,
// with the same maths as the USE_GPU_SKINNING vertex shaders (interaction*.vs.hlsl).

#include "vulkan.hlsli"

struct SkinningConstants
{
	uint	vertexOffset;	// bytes into t_Vertices of the first idDrawVert
	uint	numVerts;
	uint	jointOffset;	// float4 index into t_Joints of the first joint row
	uint	outputOffset;	// bytes into u_Positions
};

#if USE_PUSH_CONSTANTS
VK_PUSH_CONSTANT ConstantBuffer<SkinningConstants> g_Skinning : register( b0 );
#else
cbuffer c_Skinning : register( b0 )
{
	SkinningConstants g_Skinning;
};
#endif

ByteAddressBuffer			t_Vertices	: register( t0 );	// idDrawVert, 32 bytes
StructuredBuffer<float4>	t_Joints	: register( t1 );	// 3 float4 rows per joint
RWByteAddressBuffer			u_Positions	: register( u0 );	// float3 per vertex

float4 UnpackUnorm4( uint packed )
{
	return float4( packed & 0xff, ( packed >> 8 ) & 0xff, ( packed >> 16 ) & 0xff, packed >> 24 ) / 255.0;
}

[numthreads( 64, 1, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	const uint v = threadId.x;
	if( v >= g_Skinning.numVerts )
	{
		return;
	}

	// idDrawVert: xyz float3 at 0, st half2 at 12, normal at 16, tangent at 20, color at 24 (joint indices), color2 at 28 (weights)
	const uint address = g_Skinning.vertexOffset + v * 32;
	const float4 position = float4( asfloat( t_Vertices.Load3( address ) ), 1.0 );
	const float4 color = UnpackUnorm4( t_Vertices.Load( address + 24 ) );
	const float4 color2 = UnpackUnorm4( t_Vertices.Load( address + 28 ) );

	float4 matX = 0, matY = 0, matZ = 0;
	[unroll]
	for( int i = 0; i < 4; i++ )
	{
		// multiplying with 255.1 matches the vertex shaders: same result as floor( w * 255 + 0.5 )
		const int joint = g_Skinning.jointOffset + int( color[i] * 255.1 * 3.0 );
		matX += t_Joints[ joint + 0 ] * color2[i];
		matY += t_Joints[ joint + 1 ] * color2[i];
		matZ += t_Joints[ joint + 2 ] * color2[i];
	}

	const float3 skinned = float3( dot( matX, position ), dot( matY, position ), dot( matZ, position ) );
	u_Positions.Store3( g_Skinning.outputOffset + v * 12, asuint( skinned ) );
}
