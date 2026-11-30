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

#ifndef RENDERER_PASSES_PARALLAXHEIGHTPASS
#define RENDERER_PASSES_PARALLAXHEIGHTPASS

#include <nvrhi/nvrhi.h>
#include <unordered_map>

class BindingCache;
class CommonRenderPasses;
class idImage;
struct viewDef_t;

/*
================================================================================================

ParallaxHeightPass

Height maps for parallax occlusion mapping, derived on the GPU from the normal maps of materials
that have no height map of their own. Doom 3 keeps most of its surface relief (panel rings, grates,
seams) only in normal maps baked from high polygon models; their heightmap() sources hold the fine
detail.

The normal map's slopes are integrated into heights by relaxing a Poisson equation from a coarse
grid to the full size (parallax_solve.cs.hlsl), then normalised into an RG16F texture with mips:
r = height 0 .. 1, g = the height range in bump map texture units, so the lighting shaders can
displace by the depth the normal map implies.

Heights are derived the first time a view draws the material, a few per frame, and kept until the
level changes.

================================================================================================
*/

class ParallaxHeightPass
{
public:
	ParallaxHeightPass();

	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// derive the missing height maps of this view's materials, within the per frame budget
	void					Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef );

	// the derived height map of a bump map, or nullptr while it is not ready
	nvrhi::ITexture*		GetHeightMap( const idImage* bumpImage ) const;

	// drops every derived height map, when the level's images are purged
	void					Clear();

	int						GetNumHeightMaps() const
	{
		return int( heightMaps.size() );
	}

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	struct HeightMap
	{
		nvrhi::TextureHandle			texture;
		nvrhi::ITexture*				bumpTexture;	// the bump texture it came from; a reload makes it stale
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc );
	bool					Derive( nvrhi::ICommandList* commandList, const idImage* bumpImage );
	void					Dispatch( nvrhi::ICommandList* commandList, const ComputeShader& cs, const nvrhi::BindingSetDesc& bindings, const void* constants, int width, int height );

	nvrhi::IDevice*			device;
	CommonRenderPasses*		commonPasses;
	BindingCache*			bindingCache;
	bool					initialized;

	ComputeShader			solve;
	ComputeShader			range;
	ComputeShader			finish;
	ComputeShader			downsample;
	ComputeShader			highpass;

	nvrhi::TextureHandle	scratch[2];			// R32F ping-pong heights, sized for the largest level
	nvrhi::TextureHandle	coarse;				// R32F, the coarse level kept for r_parallaxDeriveHighPass
	int						scratchSize;
	nvrhi::BufferHandle		rangeBuffer;		// ordered uint min and max

	std::unordered_map<const idImage*, HeightMap>	heightMaps;
};

#endif
