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
// A negative sharpenFactor is the GUI paper white in nits for an HDR10 swap chain instead (BT.2020
// primaries, PQ), which DLSS Frame Generation needs.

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

// SMPTE ST 2084, from nits / 10000
float3 PQEncode( float3 x )
{
	const float m1 = 0.1593017578125;
	const float m2 = 78.84375;
	const float c1 = 0.8359375;
	const float c2 = 18.8515625;
	const float c3 = 18.6875;
	float3 p = pow( saturate( x ), m1 );
	return pow( ( c1 + c2 * p ) / ( 1.0 + c3 * p ), m2 );
}

void main(
	PS_IN fragment,
	out float4 o_rgba : SV_Target )
{
	float3 encoded = max( tex.Sample( samp, fragment.uv ).rgb, 0.0 );
	float3 linear709 = pow( encoded, 2.2 );

	if( g_Blit.sharpenFactor < 0.0 )
	{
		const float3x3 rec709ToRec2020 =
		{
			0.6274040, 0.3292820, 0.0433136,
			0.0690970, 0.9195400, 0.0113612,
			0.0163916, 0.0880132, 0.8955950
		};
		float3 nits = mul( rec709ToRec2020, linear709 ) * -g_Blit.sharpenFactor;
		o_rgba = float4( PQEncode( nits / 10000.0 ), 1.0 );
		return;
	}

	o_rgba = float4( linear709 * g_Blit.sharpenFactor, 1.0 );
}
