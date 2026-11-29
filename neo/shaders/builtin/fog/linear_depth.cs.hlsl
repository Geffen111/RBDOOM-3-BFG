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

// The opaque scene's distance along the view direction, for the translucent stages and the ambient
// dust to read while the depth buffer itself stays bound for depth testing.

#include "volumetric_common.inc.hlsl"

Texture2D<float>		t_Depth			: register( t0 );

VK_IMAGE_FORMAT( "r32f" ) RWTexture2D<float> u_LinearDepth : register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( threadId.xy >= uint2( g_Fog.renderSize.xy ) ) )
	{
		return;
	}

	float depth = t_Depth[ threadId.xy ];

	// RBDOOM's infinite far plane projection: window z = 0.999 - zNear / distance
	u_LinearDepth[ threadId.xy ] = g_Fog.viewOrigin.w / max( 0.999 - depth, 1e-6 );
}
