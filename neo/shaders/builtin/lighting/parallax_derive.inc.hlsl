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

// Parallax occlusion mapping: height maps derived from normal maps (see ParallaxHeightPass.cpp).
//
// The normal map gives the surface slope at every texel. The height whose slopes match best solves
// a Poisson equation, laplacian( h ) = divergence( slope ), which is relaxed from a coarse grid to
// the full size with Jacobi iterations. Heights are in units of the bump map's texture coordinates,
// and the texture wraps, as the material tiles.

#include "vulkan.hlsli"

struct ParallaxDeriveConstants
{
	int2	size;			// texels written by this dispatch
	int2	sourceSize;		// texels of the source: the coarser level when upsampling, the finer mip when downsampling
	float	normalLod;		// normal map mip that matches this level
	float	slopeLimit;		// steepest slope taken from the normal map
	uint	mode;			// solve: 0 = upsample the coarser level, 1 = one Jacobi iteration
	uint	flipY;			// debugging: negate the y slope
};

VK_PUSH_CONSTANT ConstantBuffer<ParallaxDeriveConstants> g_Derive : register( b0 );

int2 WrapTexel( int2 p, int2 size )
{
	return ( p % size + size ) % size;
}

// float bits that sort like the floats, for atomic min and max
uint OrderedUint( float f )
{
	uint u = asuint( f );
	return ( u & 0x80000000u ) ? ~u : ( u | 0x80000000u );
}

float FromOrderedUint( uint u )
{
	return asfloat( ( u & 0x80000000u ) ? ( u & 0x7fffffffu ) : ~u );
}
