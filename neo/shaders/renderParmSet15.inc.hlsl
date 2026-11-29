/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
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

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#include "vulkan.hlsli"

// per-object velocity pass, must match rpNominalSet15 in RenderProgs.h (order and count)
struct renderParmSet15_t
{
	// jittered + depth-hacked, used only for SV_Position (depth-EQUAL invariant with builtin/depth)
	float4 rpMVPmatrixX;
	float4 rpMVPmatrixY;
	float4 rpMVPmatrixZ;
	float4 rpMVPmatrixW;

	// this frame, without TAA jitter
	float4 rpUnjitteredMVPmatrixX;
	float4 rpUnjitteredMVPmatrixY;
	float4 rpUnjitteredMVPmatrixZ;
	float4 rpUnjitteredMVPmatrixW;

	// previous frame, without TAA jitter
	float4 rpPrevMVPmatrixX;
	float4 rpPrevMVPmatrixY;
	float4 rpPrevMVPmatrixZ;
	float4 rpPrevMVPmatrixW;

	float4 rpWindowCoord;
	float4 rpProjectionMatrixW;
	float4 rpPSXDistortions;
};

#if USE_PUSH_CONSTANTS

VK_PUSH_CONSTANT ConstantBuffer<renderParmSet15_t> pc :
register( b0 );

#else

cbuffer pc :
register( b0 VK_DESCRIPTOR_SET( 0 ) )
{
	renderParmSet15_t pc;
}

#endif
