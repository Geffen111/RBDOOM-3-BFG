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

// The soft ray traced shadow denoiser's shared parts (renderer/Passes/ShadowDenoisePass.h).

#include "global_inc.hlsl"

struct ShadowDenoiseConstants
{
	float4	viewOrigin;			// xyz, w = zNear
	float4	viewForward;
	float4	viewRight;			// scaled by tan( fov_x / 2 )
	float4	viewUp;				// scaled by tan( fov_y / 2 )
	float4	prevOrigin;			// w = 1 when the history is valid
	float4	prevForward;		// w = previous zNear
	float4	prevRight;
	float4	prevUp;
	float4	renderSize;			// width, height, 1 / width, 1 / height
	float4	params;				// x = new sample weight, y = clamp spread, z = a-trous step, w = depth tolerance
};

ConstantBuffer<ShadowDenoiseConstants> g_Denoise : register( b0 );

// distance along the view direction of a depth buffer value (window z = 0.999 - zNear / distance)
float LinearDistance( float depth, float zNear )
{
	return zNear / max( 0.999 - depth, 1e-6 );
}

float3 DenoiseWorldPosition( float2 pixel, float distance )
{
	float2 ndc = ( pixel + 0.5 ) * g_Denoise.renderSize.zw * 2.0 - 1.0;
	float3 ray = g_Denoise.viewForward.xyz + g_Denoise.viewRight.xyz * ndc.x - g_Denoise.viewUp.xyz * ndc.y;
	return g_Denoise.viewOrigin.xyz + ray * distance;
}

// sky and the view weapon (its depth is compressed towards the eye) are left as they are
bool DenoiseSkip( float depth )
{
	return depth >= 1.0 || depth < 0.5;
}
