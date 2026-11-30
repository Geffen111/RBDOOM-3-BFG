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

// Ray traced reflections, step 3: the reflected light, weighted by each pixel's specular albedo (the
// directional albedo of its specular lobe, as the Ray Reconstruction guide holds it), is added to
// the HDR scene. The ambient pass fades its probe specular out by the same weight, see
// ReflectionWeight, so the two do not add up.

#include "reflections_common.inc.hlsl"

Texture2D<float4>		t_Radiance			: register( t0 );
Texture2D<float4>		t_SpecularAlbedo	: register( t1 );
Texture2D<float4>		t_NormalRoughness	: register( t2 );
Texture2D<float4>		t_HitAlbedo			: register( t3 );
Texture2D<float4>		t_HitPosition		: register( t4 );

RWTexture2D<float4>		u_Color				: register( u0 );
RWTexture2D<float>		u_HitDistance		: register( u1 );	// Ray Reconstruction's specular hit distance

// 1 below 80% of the maximum roughness, fading to 0 at it; ambient_lighting_IBL uses the same
float ReflectionWeight( float roughness, float maxRoughness )
{
	return saturate( ( maxRoughness - roughness ) / max( maxRoughness * 0.2, 1e-4 ) );
}

[numthreads( 8, 8, 1 )]
void main( uint3 threadId : SV_DispatchThreadID )
{
	uint2 pixel = threadId.xy;
	if( any( float2( pixel ) >= g_Reflect.renderSize.xy ) )
	{
		return;
	}

	float4 albedoFlag = t_HitAlbedo[ pixel ];
	int debug = int( g_Reflect.params.w );

	// world distance from the surface to what the ray hit: the trace distance for a miss, 0 where no
	// ray was traced (Ray Reconstruction reprojects the reflection with it)
	float hitDistance = 0.0;
	if( albedoFlag.a == HIT_MISS )
	{
		hitDistance = g_Reflect.params2.x;
	}
	else if( albedoFlag.a != HIT_NONE )
	{
		hitDistance = max( t_HitPosition[ pixel ].w, 0.0 );
	}
	u_HitDistance[ pixel ] = hitDistance;

	if( albedoFlag.a == HIT_NONE )
	{
		if( debug > 0 )
		{
			u_Color[ pixel ] = float4( 0.0, 0.0, 0.0, 1.0 );
		}
		return;
	}

	float3 radiance = t_Radiance[ pixel ].rgb;
	float3 specularAlbedo = t_SpecularAlbedo[ pixel ].rgb;
	float weight = ReflectionWeight( t_NormalRoughness[ pixel ].w, g_Reflect.viewOrigin.w ) * g_Reflect.params.z;

	if( debug == 5 )
	{
		u_Color[ pixel ] = float4( albedoFlag.rgb, 1.0 );
		return;
	}
	if( debug == 1 )
	{
		// what the rays hit: albedo off screen, the scene's colour where it was reused (blue tint), misses magenta
		float3 shown = albedoFlag.a == HIT_DONE ? radiance * float3( 0.6, 0.6, 1.0 ) : ( albedoFlag.a == HIT_MISS ? float3( 1.0, 0.0, 1.0 ) : albedoFlag.rgb );
		u_Color[ pixel ] = float4( shown, 1.0 );
		return;
	}
	if( debug == 2 )
	{
		u_Color[ pixel ] = float4( radiance, 1.0 );
		return;
	}
	if( debug == 3 )
	{
		u_Color[ pixel ] = float4( radiance * specularAlbedo * weight, 1.0 );
		return;
	}
	if( debug == 4 )
	{
		float distance = t_HitPosition[ pixel ].w;
		u_Color[ pixel ] = float4( frac( distance / 256.0 ), albedoFlag.a == HIT_DONE ? 1.0 : 0.0, albedoFlag.a == HIT_MISS ? 1.0 : 0.0, 1.0 );
		return;
	}

	float4 color = u_Color[ pixel ];
	color.rgb += radiance * specularAlbedo * weight;
	u_Color[ pixel ] = color;
}
