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

// Parallax occlusion mapping, shared by the interaction and ambient lighting shaders.
//
// The height map is the material's parallax image (white = highest, black = deepest), bound at t13
// next to the material's normal, specular and base colour maps. Every light pass of a surface
// marches the same ray, so the additive passes all agree on the displaced texture coordinates.
//
// pc.rpParallax: x = depth in bump map texture units (0 = off), y = most steps, z = fewest steps,
// w = 1 for a height map derived from the normal map: r = height 0 .. 1, g = its range in texture
// units, and x scales that range

// tangent space view vector of a surface, from its world space tangent frame rows (the IBL shaders)
float3 ParallaxTangentView( float3 globalView, float4 row0, float4 row1, float4 row2 )
{
	float3 tangent = float3( row0.x, row1.x, row2.x );
	float3 bitangent = float3( row0.y, row1.y, row2.y );
	float3 normal = float3( row0.z, row1.z, row2.z );
	return float3( dot( tangent, globalView ), dot( bitangent, globalView ), dot( normal, globalView ) );
}

// offset to add to the bump map texture coordinates
float2 ParallaxOcclusionOffset( Texture2D heightMap, SamplerState heightSampler, float2 uv, float3 viewTS, float4 parms, float4 bumpS, float4 bumpT )
{
	float3 view = normalize( viewTS );
	if( parms.x <= 0.0 || view.z <= 0.0 )
	{
		return float2( 0.0, 0.0 );
	}

	// the smallest mip: the mean height, and for derived maps the height range
	const float2 heightMean = heightMap.SampleLevel( heightSampler, uv, 16.0 ).rg;
	const float depthScale = min( ( parms.w > 0.5 ) ? parms.x * heightMean.g : parms.x, 0.25 );
	if( depthScale <= 0.0 )
	{
		return float2( 0.0, 0.0 );
	}

	float2 uvDX = ddx( uv );
	float2 uvDY = ddy( uv );

	// more steps at grazing angles, where the ray crosses more texels
	const float numSteps = round( lerp( parms.y, parms.z, view.z ) );
	const float stepDepth = 1.0 / numSteps;

	// texture space distance the ray travels from the surface to the deepest point, limited at grazing
	// angles. The tangent frame follows the model's texture coordinates; the bump map's texture matrix
	// may scale, rotate or mirror them, so the direction goes through the matrix (scale removed).
	float2 rayDirection = view.xy / max( view.z, 0.2 );
	float2 bumpDirection = float2( dot( bumpS.xy, rayDirection ), dot( bumpT.xy, rayDirection ) );
	float bumpScale = sqrt( abs( bumpS.x * bumpT.y - bumpS.y * bumpT.x ) );
	if( bumpScale > 1e-4 )
	{
		rayDirection = bumpDirection / bumpScale;
	}
	const float2 rayEnd = rayDirection * depthScale;
	const float2 stepUV = rayEnd * stepDepth;

	float2 currentUV = uv;
	float rayDepth = 0.0;
	float surfaceDepth = 1.0 - heightMap.SampleGrad( heightSampler, currentUV, uvDX, uvDY ).r;
	float previousSurfaceDepth = surfaceDepth;

	[loop]
	for( int i = 0; i < 64 && rayDepth < surfaceDepth && float( i ) < numSteps; i++ )
	{
		previousSurfaceDepth = surfaceDepth;
		currentUV -= stepUV;
		rayDepth += stepDepth;
		surfaceDepth = 1.0 - heightMap.SampleGrad( heightSampler, currentUV, uvDX, uvDY ).r;
	}

	// refine between the last step above the surface and the first one below it
	float after = surfaceDepth - rayDepth;
	float before = previousSurfaceDepth - ( rayDepth - stepDepth );
	float weight = ( before - after ) != 0.0 ? after / ( after - before ) : 0.0;
	float2 hitUV = lerp( currentUV, currentUV + stepUV, saturate( weight ) );

	// Doom 3's height maps put the flat surface at mid grey, not at white. Measure the depth from
	// the texture's average height (its smallest mip) so the surface as a whole stays where the
	// geometry is, and only what is above or below the average shifts.
	float referenceDepth = 1.0 - heightMean.r;

	return hitUV - uv + rayEnd * referenceDepth;
}

// carries an offset of the bump map coordinates over to another texture's coordinates, through
// the two stages' texture matrices (rpBumpMatrixS/T and rpDiffuseMatrixS/T or rpSpecularMatrixS/T)
float2 ParallaxTransferOffset( float2 bumpOffset, float4 bumpS, float4 bumpT, float4 otherS, float4 otherT )
{
	float det = bumpS.x * bumpT.y - bumpS.y * bumpT.x;
	if( abs( det ) < 1e-8 )
	{
		return bumpOffset;
	}

	float2 raw;
	raw.x = (  bumpT.y * bumpOffset.x - bumpS.y * bumpOffset.y ) / det;
	raw.y = ( -bumpT.x * bumpOffset.x + bumpS.x * bumpOffset.y ) / det;

	return float2( dot( otherS.xy, raw ), dot( otherT.xy, raw ) );
}
