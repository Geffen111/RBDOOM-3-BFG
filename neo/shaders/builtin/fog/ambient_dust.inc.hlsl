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

// Ambient dust: motes floating in a box that travels with the camera, lit only by the light the
// volumetric fog gathered at their position. See VolumetricFogPass::DrawAmbientDust.

struct AmbientDustConstants
{
	float4	viewProjX;		// world -> clip, one row each: jittered as the scene, or not when drawn after the resolve
	float4	viewProjY;
	float4	viewProjZ;
	float4	viewProjW;
	float4	cameraRight;	// xyz, w = edge length of the box
	float4	cameraUp;		// xyz, w = time in seconds
	float4	params;			// x = mote radius, y = brightness, z = drift speed, w = world units per pixel at distance 1
	float4	fogTexScale;	// xy = render pixel -> fog volume texcoord, zw = render size
	float4	targetScale;	// xy = target pixel -> render pixel, for drawing after an upscaling resolve
};

cbuffer c_AmbientDust : register( b1 )
{
	AmbientDustConstants g_Dust;
};

struct DUST_VS_OUT
{
	float4 position		: SV_Position;
	float2 corner		: TEXCOORD0;	// -1 .. 1 across the mote's quad
	float3 color		: TEXCOORD1;
	float  viewDepth	: TEXCOORD2;
};
