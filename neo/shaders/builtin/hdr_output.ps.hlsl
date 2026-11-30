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

// HDR output: the final copy of the LDR image to an scRGB swap chain. The LDR image holds gamma 2.2
// values where 1.0 is the GUI's paper white and the tone mapper's highlights go past it; scRGB is
// linear with 1.0 = 80 nits, so the scale (in sharpenFactor) is the GUI paper white / 80.

#include <blit.cb.h>

#ifdef SPIRV

[[vk::push_constant]] ConstantBuffer<BlitConstants> g_Blit;

#else

cbuffer g_Blit :
register( b0 )
{
	BlitConstants g_Blit;
}

#endif

// *INDENT-OFF*
Texture2D tex : register( t0 );
SamplerState samp : register( s0 );

struct PS_IN
{
	float4 posClip	: SV_Position;
	float2 uv		: UV;
};
// *INDENT-ON*

void main(
	PS_IN fragment,
	out float4 o_rgba : SV_Target )
{
	float3 encoded = max( tex.Sample( samp, fragment.uv ).rgb, 0.0 );
	o_rgba = float4( pow( encoded, 2.2 ) * g_Blit.sharpenFactor, 1.0 );
}
