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

#include "global_inc.hlsl"
#include "renderParmSet15.inc.hlsl"


// *INDENT-OFF*
struct PS_IN
{
	float4 position : SV_Position;
	float4 currClip : TEXCOORD0;
	float4 prevClip : TEXCOORD1;
};

struct PS_OUT
{
	float4 color : SV_Target0;
};
// *INDENT-ON*

void main( PS_IN fragment, out PS_OUT result )
{
	// the point was behind the camera last frame: no usable history
	if( fragment.prevClip.w <= 0.0 || fragment.currClip.w <= 0.0 )
	{
		result.color = float4( 0.0, 0.0, 0.0, 1.0 );
		return;
	}

	float2 currNDC = fragment.currClip.xy / fragment.currClip.w;
	float2 prevNDC = fragment.prevClip.xy / fragment.prevClip.w;

	// NDC -> window coords with y down, same as builtin/post/motionBlur VECTORS_ONLY
	float2 currUV = float2( 0.5 + currNDC.x * 0.5, 0.5 - currNDC.y * 0.5 );
	float2 prevUV = float2( 0.5 + prevNDC.x * 0.5, 0.5 - prevNDC.y * 0.5 );

	// pixels, pointing from this frame to the previous one: sourcePos = pos + mv in the TAA resolve
	float2 deltaPos = ( prevUV - currUV ) * pc.rpWindowCoord.zw;

	result.color = float4( deltaPos, 0.0, 1.0 );
}
