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

// renderParmSet4 plus the soft particle and volumetric fog parameters of builtin/texture_color_fog.
// The order must match rpMaximalSet16 in RenderProgs.h.

#include "vulkan.hlsli"

struct renderParmSet16_t
{
	float4 rpLocalViewOrigin;

	float4 rpVertexColorModulate;
	float4 rpVertexColorAdd;

	float4 rpColor;

	float4 rpMVPmatrixX;
	float4 rpMVPmatrixY;
	float4 rpMVPmatrixZ;
	float4 rpMVPmatrixW;

	float4 rpProjectionMatrixW;

	float4 rpTextureMatrixS;
	float4 rpTextureMatrixT;

	float4 rpTexGen0S;
	float4 rpTexGen0T;
	float4 rpTexGen0Enabled;

	float4 rpAlphaTest;

	float4 rpPSXDistortions;

	float4 rpTranslucent;		// x = soft particle fade distance (0 = off), y = blend mode, z = 1 to apply the volumetric fog
	float4 rpFogVolume;			// x = distance of the fog volume's first slice, y = slices per unit of log distance, z = 1 / slices
	float4 rpFogScreen;			// xy = render pixel to fog volume texture coordinate, z = r_particleEnvTint, w = r_particleEnvTintLevel
};

#if USE_PUSH_CONSTANTS

VK_PUSH_CONSTANT ConstantBuffer<renderParmSet16_t> pc :
register( b0 );

#else

cbuffer pc :
register( b0 VK_DESCRIPTOR_SET( 0 ) )
{
	renderParmSet16_t pc;
}

#endif
