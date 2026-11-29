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

// Ambient dust: a soft round mote, added to the HDR image, hidden behind and faded into geometry.
// With TAA or DLSS it is drawn after their resolve, at output resolution: motes of a pixel or two
// have no motion vectors of their own, and the temporal resolve would average them away.

#include "volumetric_common.inc.hlsl"
#include "ambient_dust.inc.hlsl"

Texture2D<float>		t_LinearDepth	: register( t2 );

float4 main( DUST_VS_OUT fragment ) : SV_Target0
{
	float sceneDistance = t_LinearDepth.Load( int3( fragment.position.xy * g_Dust.targetScale.xy, 0 ) );
	float depthFade = saturate( ( sceneDistance - fragment.viewDepth ) * 0.25 );

	float r2 = dot( fragment.corner, fragment.corner );
	float disk = saturate( 1.0 - r2 );
	disk *= disk;

	return float4( fragment.color * ( disk * depthFade ), 0.0 );
}
