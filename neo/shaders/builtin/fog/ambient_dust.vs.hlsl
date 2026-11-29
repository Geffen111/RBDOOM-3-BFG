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

// Ambient dust: one instance per mote, four vertices of a camera facing quad each. Everything about a
// mote comes from a hash of its instance id, so there is no vertex data and no CPU work.
//
// Each mote has a fixed place in a world space lattice of boxes, drifting slowly; it is drawn in the
// copy of its box that holds the camera, so motes stay put as the camera moves and wrap round at the
// box faces, where they fade out.

#include "volumetric_common.inc.hlsl"
#include "ambient_dust.inc.hlsl"

Texture3D<float4>		t_Scattering	: register( t0 );	// this frame's blended scattering: rgb light * phase
Texture3D<float4>		t_Integrated	: register( t1 );	// rgb in-scattered light, a transmittance, from the camera

SamplerState			s_Linear		: register( s0 );

uint DustHash( uint x )
{
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}

float3 DustHash3( uint seed )
{
	uint a = DustHash( seed );
	uint b = DustHash( a ^ 0x9e3779b9u );
	uint c = DustHash( b ^ 0x85ebca6bu );
	return float3( a >> 8, b >> 8, c >> 8 ) * ( 1.0 / 16777216.0 );
}

float4 DustClip( float3 world )
{
	float4 p = float4( world, 1.0 );
	return float4( dot( p, g_Dust.viewProjX ), dot( p, g_Dust.viewProjY ), dot( p, g_Dust.viewProjZ ), dot( p, g_Dust.viewProjW ) );
}

void main( uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID, out DUST_VS_OUT result )
{
	const float boxSize = g_Dust.cameraRight.w;
	const float time = g_Dust.cameraUp.w;
	const float speed = g_Dust.params.z;

	// a slow random drift that settles downwards, plus a lazy wander
	float3 home = DustHash3( instanceId * 3u + 0u );
	float3 velocity = ( DustHash3( instanceId * 3u + 1u ) - 0.5 ) * 2.0 * speed;
	velocity.z -= 0.25 * speed;
	float3 phase = DustHash3( instanceId * 3u + 2u ) * 6.2831853;
	float3 wander = sin( time * float3( 0.37, 0.29, 0.23 ) + phase ) * ( 2.0 * speed );

	float3 origin = g_Fog.viewOrigin.xyz;
	float3 p = home * boxSize + velocity * time + wander;
	float3 offset = ( frac( ( p - origin ) / boxSize ) - 0.5 ) * boxSize;
	float3 world = origin + offset;

	float distance = dot( offset, g_Fog.viewForward.xyz );

	// motes narrower than about a pixel and a half grow to that size, keeping the light they reflect,
	// so that they do not shimmer as they cross pixels
	const float radius = g_Dust.params.x;
	float drawnRadius = max( radius, distance * g_Dust.params.w * 0.75 );
	float energy = ( radius * radius ) / ( drawnRadius * drawnRadius );

	// fade out towards the box faces, where motes wrap round, and near the camera, where they would be large discs
	float3 edge = abs( offset ) / ( 0.5 * boxSize );
	float fade = saturate( ( 1.0 - max( edge.x, max( edge.y, edge.z ) ) ) * 5.0 ) * saturate( ( distance - 16.0 ) / 48.0 );

	float2 corner = float2( vertexId & 1u, vertexId >> 1u ) * 2.0 - 1.0;
	float3 vertexWorld = world + ( g_Dust.cameraRight.xyz * corner.x + g_Dust.cameraUp.xyz * corner.y ) * drawnRadius;

	result.position = DustClip( vertexWorld );
	result.corner = corner;
	result.viewDepth = distance;
	result.color = float3( 0.0, 0.0, 0.0 );

	if( distance > g_Fog.viewForward.w && fade > 0.0 )
	{
		// the froxel the mote's centre falls in
		float4 clip = DustClip( world );
		float2 pixel = ( clip.xy / clip.w * float2( 0.5, -0.5 ) + 0.5 ) * g_Dust.fogTexScale.zw;
		float slice = VolumetricDistanceToSlice( distance );

		// the injection's phase function leaves out the 1 / 4 pi of the normalised Henyey-Greenstein
		// phase (r_volumetricFogIntensity stands in for it), so put it back for a single mote
		float3 texcoord = float3( pixel * g_Dust.fogTexScale.xy, slice * g_Fog.volumeSize.w );
		float3 light = t_Scattering.SampleLevel( s_Linear, texcoord, 0 ).rgb * ( 1.0 / ( 4.0 * 3.14159265 ) );

		// and the fog between it and the camera
		texcoord.z = ( slice - 0.5 ) * g_Fog.volumeSize.w;
		float transmittance = ( slice < 1.0 ) ? 1.0 : t_Integrated.SampleLevel( s_Linear, texcoord, 0 ).a;

		result.color = light * ( transmittance * fade * energy * g_Dust.params.y );
	}

	// motes that would not show are pushed outside the clip volume
	if( all( result.color <= 0.0 ) )
	{
		result.position = float4( -2.0, -2.0, 0.5, 1.0 );
	}
}
