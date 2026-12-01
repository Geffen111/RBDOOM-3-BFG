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

// Volumetric fog: blends this frame's in-scattering with last frame's, reprojected, and then
// integrates each froxel column from the camera outwards into in-scattered light and transmittance.

#include "volumetric_common.inc.hlsl"

Texture3D<float4>		t_Scattering	: register( t0 );	// this frame: rgb light * phase, a extinction per 1000 units
Texture3D<float4>		t_History		: register( t1 );	// last frame's blended scattering

SamplerState			s_Linear		: register( s0 );

VK_IMAGE_FORMAT( "rgba16f" ) RWTexture3D<float4> u_History		: register( u0 );	// this frame's blended scattering
VK_IMAGE_FORMAT( "rgba16f" ) RWTexture3D<float4> u_Integrated	: register( u1 );	// rgb in-scattered light, a transmittance

float3 PreviousFroxelTexcoord( float3 worldPosition )
{
	float3 v = worldPosition - g_Fog.prevOrigin.xyz;
	float distance = dot( v, g_Fog.prevForward.xyz );
	if( distance <= 0.0 )
	{
		return float3( -1.0, -1.0, -1.0 );
	}

	float2 ndc = float2( dot( v, g_Fog.prevRight.xyz ), dot( v, g_Fog.prevUp.xyz ) ) / distance;
	float2 pixel = ( float2( ndc.x, -ndc.y ) * 0.5 + 0.5 ) * g_Fog.renderSize.xy;

	float3 texcoord;
	texcoord.xy = pixel / ( g_Fog.frameParams.z * g_Fog.volumeSize.xy );
	texcoord.z = VolumetricDistanceToSlice( distance ) * g_Fog.volumeSize.w;
	return texcoord;
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( threadId.xy >= uint2( g_Fog.volumeSize.xy ) ) )
	{
		return;
	}

	const int depth = int( g_Fog.volumeSize.z );
	const float2 froxelCenter = float2( threadId.xy ) + 0.5;
	const float rayLength = length( VolumetricViewRay( froxelCenter ) );	// units travelled per unit of view distance
	const float scatteringScale = g_Fog.frameParams.y;

	float3 inScattered = float3( 0.0, 0.0, 0.0 );
	float transmittance = 1.0;			// through everything: weights the light scattered further out
	float sceneTransmittance = 1.0;		// without the fog lights' share their own pass already applies
	const float fogVolumeDim = g_Fog.fogVolumeParams.y;

	for( int z = 0; z < depth; z++ )
	{
		int3 froxel = int3( threadId.xy, z );
		float4 scattering = t_Scattering[ froxel ];

		if( g_Fog.prevOrigin.w > 0.0 )
		{
			float3 worldPosition = VolumetricWorldPosition( froxelCenter, z + 0.5 );
			float3 texcoord = PreviousFroxelTexcoord( worldPosition );

			if( all( texcoord > 0.0 ) && all( texcoord < 1.0 ) )
			{
				float4 history = t_History.SampleLevel( s_Linear, texcoord, 0 );
				scattering = lerp( scattering, history, g_Fog.fogParams.w );
			}
		}

		u_History[ froxel ] = scattering;

		float thickness = ( VolumetricSliceDistance( z + 1.0 ) - VolumetricSliceDistance( z ) ) * rayLength;

		// fork: Doom 3 fog lights add density, coloured by their fog
		float3 fogAlbedo = float3( 0.0, 0.0, 0.0 );
		float fogDensity = 0.0;
		if( g_Fog.fogVolumeParams.x > 0.0 )
		{
			fogDensity = FogVolumeDensity( VolumetricWorldPosition( froxelCenter, z + 0.5 ), fogAlbedo );
		}

		float globalExtinction = scattering.a * 0.001;
		float extinction = globalExtinction + fogDensity * 0.001;
		float3 albedo = ( globalExtinction + fogAlbedo * 0.001 ) / max( extinction, 1e-9 );	// the global fog scatters everything it absorbs
		float3 source = scattering.rgb * albedo * ( extinction * scatteringScale );

		float sliceTransmittance = exp( -extinction * thickness );

		// energy conserving integration over the slice (Hillaire, Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite)
		float3 sliceScattering = ( extinction > 0.0 ) ? ( source - source * sliceTransmittance ) / extinction : source * thickness;

		inScattered += transmittance * sliceScattering;
		transmittance *= sliceTransmittance;
		sceneTransmittance *= exp( -( globalExtinction + fogDensity * 0.001 * fogVolumeDim ) * thickness );

		u_Integrated[ froxel ] = float4( inScattered, sceneTransmittance );
	}
}
