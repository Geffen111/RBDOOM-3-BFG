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

// Ray traced light grid refresh, step 0: an area's runtime atlas starts as a copy of its baked one,
// so the probes not yet traced keep their baked light.

#include "gi_common.inc.hlsl"

Texture2D<float4>		t_Baked		: register( t0 );
RWTexture2D<float4>		u_Atlas		: register( u0 );

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	if( any( float2( threadId.xy ) >= g_GI.atlasSize.xy ) )
	{
		return;
	}
	u_Atlas[ threadId.xy ] = float4( t_Baked[ threadId.xy ].rgb, 1.0 );
}
