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

// Volumetric fog: a froxel volume over the view frustum. Each froxel column covers a square tile
// of the render viewport, and the depth slices are spaced exponentially from near to far.

#include "vulkan.hlsli"

struct VolumetricFogConstants
{
	float4	viewOrigin;			// xyz camera position, w = zNear of the depth buffer projection
	float4	viewForward;		// xyz, w = distance of the volume's first slice
	float4	viewRight;			// xyz * tan( fov_x / 2 ), w = distance of the volume's far end
	float4	viewUp;				// xyz * tan( fov_y / 2 ), w = log( far / near )

	float4	prevOrigin;			// last frame's camera, w = 1 when the history volume is usable
	float4	prevForward;
	float4	prevRight;			// xyz / tan( fov_x / 2 )
	float4	prevUp;				// xyz / tan( fov_y / 2 )

	float4	volumeSize;			// froxels W, H, D, 1 / D
	float4	renderSize;			// viewport w, h, 1 / w, 1 / h
	float4	fogParams;			// x extinction per 1000 units, y phase anisotropy g, z slice jitter, w history weight
	float4	frameParams;		// x frame number, y scattering scale, z froxel tile size in pixels, w debug view

	int4	lightOffset;		// first froxel of this light's dispatch, w = 0 projected, 1 point, 2 parallel
	int4	lightExtent;		// froxels covered by the dispatch
	float4	lightProjectionS;	// world space, as the interaction shaders
	float4	lightProjectionT;
	float4	lightProjectionQ;
	float4	lightFalloffS;
	float4	lightColor;			// rgb, w = 1 when the light has a shadow map in the atlas
	float4	lightOrigin;		// xyz, w = shadow map depth bias scale
	float4	shadowParams;		// x atlas tile scale, y = 1 to trace a shadow ray as well
	float4	cascadeDistances;
	float4	shadowAtlasOffsets[6];
	float4	shadowMatrices[24];	// world -> shadow map, 4 rows per side or cascade

	// fork: Doom 3 fog lights
	float4	fogVolumeParams;		// x count, y share of their extinction that dims the scene
	float4	fogVolumePlanes[32];	// S, T, Q, falloff S per fog light, world space
	float4	fogVolumeColors[8];		// rgb albedo, a extinction per 1000 units
};

cbuffer c_VolumetricFog : register( b0 )
{
	VolumetricFogConstants g_Fog;
};

float VolumetricSliceDistance( float slice )
{
	return g_Fog.viewForward.w * exp( slice * g_Fog.volumeSize.w * g_Fog.viewUp.w );
}

// slice coordinate 0 .. D for a distance along the view direction
float VolumetricDistanceToSlice( float distance )
{
	return log( max( distance, g_Fog.viewForward.w ) / g_Fog.viewForward.w ) / g_Fog.viewUp.w * g_Fog.volumeSize.z;
}

// direction through a point of the viewport, scaled so that one unit travels one unit along viewForward
float3 VolumetricViewRay( float2 froxelXY )
{
	float2 ndc = froxelXY * g_Fog.frameParams.z * g_Fog.renderSize.zw * 2.0 - 1.0;
	return g_Fog.viewForward.xyz + g_Fog.viewRight.xyz * ndc.x - g_Fog.viewUp.xyz * ndc.y;
}

float3 VolumetricWorldPosition( float2 froxelXY, float slice )
{
	return g_Fog.viewOrigin.xyz + VolumetricViewRay( froxelXY ) * VolumetricSliceDistance( slice );
}

// extinction per 1000 units the fog lights add at a point, and their albedo weighted by it
float FogVolumeDensity( float3 worldPosition, out float3 albedo )
{
	float4 position = float4( worldPosition, 1.0 );
	float density = 0.0;
	albedo = float3( 0.0, 0.0, 0.0 );

	int count = int( g_Fog.fogVolumeParams.x );
	for( int i = 0; i < count; i++ )
	{
		float q = dot( position, g_Fog.fogVolumePlanes[i * 4 + 2] );
		if( q <= 0.0 )
		{
			continue;
		}

		float2 st = float2( dot( position, g_Fog.fogVolumePlanes[i * 4 + 0] ), dot( position, g_Fog.fogVolumePlanes[i * 4 + 1] ) ) / q;
		float falloff = dot( position, g_Fog.fogVolumePlanes[i * 4 + 3] );
		if( any( st < 0.0 ) || any( st > 1.0 ) || falloff < 0.0 || falloff > 1.0 )
		{
			continue;
		}

		float sigma = g_Fog.fogVolumeColors[i].a;
		density += sigma;
		albedo += g_Fog.fogVolumeColors[i].rgb * sigma;
	}

	return density;
}

float VolumetricNoise( float2 pixel, float frame )
{
	pixel += frame * 5.588238;
	return frac( 52.9829189 * frac( dot( pixel, float2( 0.06711056, 0.00583715 ) ) ) );
}
