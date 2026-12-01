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

// fork: rough refraction for glass (RenderBackend::DrawGlassRefraction). Before a glass surface's own
// stages, what lies behind it is drawn again from a copy of the scene, shifted a little as glass of
// some thickness bends it and blurred by the glass's roughness: a base value plus the grime in the
// glass's own mask texture, so dirty panes frost and clean ones stay clear.
// rpUser0, rpUser1 = the model view matrix's x and y rows; rpUser2 = the heat haze magnitude (minus the thickness without one), base roughness,
// roughness added by the mask, 1 when there is a mask.

#include "global_inc.hlsl"
#include "renderParmSet8.inc.hlsl"

// *INDENT-OFF*
#if USE_GPU_SKINNING
StructuredBuffer<float4> matrices : register(t11);
#endif

struct VS_IN
{
	float4 position	: POSITION;
	float2 texcoord	: TEXCOORD0;
	float4 normal	: NORMAL;
	float4 tangent	: TANGENT;
	float4 color	: COLOR0;
	float4 color2	: COLOR1;
};

struct VS_OUT
{
	float4 position		: SV_Position;
	float4 texcoord0	: TEXCOORD0_centroid;
	float4 texcoord1	: TEXCOORD1_centroid;
};
// *INDENT-ON*

void main( VS_IN vertex, out VS_OUT result )
{
#include "skinning.inc.hlsl"

	result.texcoord0 = float4( vertex.texcoord.xy, 0.0, 0.0 );

	// the surface normal in view space, and the distance along the view
	float3 normal = vertex.normal.xyz * 2.0 - 1.0;
	result.texcoord1.x = dot3( normal, pc.rpUser0 );
	result.texcoord1.y = dot3( normal, pc.rpUser1 );
	result.texcoord1.z = -dot4( modelPosition, pc.rpModelViewMatrixZ );
	result.texcoord1.w = 0.0;
}
