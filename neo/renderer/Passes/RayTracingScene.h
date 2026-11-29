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

#ifndef RENDERER_PASSES_RAYTRACINGSCENE
#define RENDERER_PASSES_RAYTRACINGSCENE

#include <nvrhi/nvrhi.h>
#include <unordered_map>
#include <vector>

class idRenderModel;
class idMaterial;
struct viewDef_t;
struct drawSurf_t;
struct viewEntity_t;

/*
================================================================================================

RayTracingScene

Acceleration structures for ray traced shadows, built with NVRHI's DXR support.

One bottom level acceleration structure (BLAS) per static render model, holding the surfaces
that cast ordinary opaque shadows, built the first time a view needs the model and kept until
the level changes. Every view rebuilds the top level structure (TLAS) from its shadow casting
entities, so doors, lifts and other rigid movers follow their entity's transform.

GPU skinned meshes that cast shadows into this view's lights are skinned by a compute pass
(rt_skinning.cs.hlsl, the vertex shaders' maths) into a scratch buffer, and get a BLAS rebuilt
each view from it.

Alpha tested (perforated) and noselfshadow surfaces, CPU deformed models, and entities with
skins on static models or per-view shadow suppression are left out; they keep casting into the
shadow map atlas, and the interaction shader multiplies both shadows together.

================================================================================================
*/

// a surface whose shadow comes from the ray traced scene rather than the shadow map
bool R_MaterialInRayTracingScene( const idMaterial* material, bool skinned );
bool R_SurfaceInRayTracingScene( const drawSurf_t* surf );

class RayTracingScene
{
public:
	RayTracingScene();
	~RayTracingScene();

	// false when the device cannot trace inline ray queries (DXR tier 1.1); DX12 only for now
	bool					Init( nvrhi::IDevice* device );
	bool					IsSupported() const
	{
		return supported;
	}
	const char*				GetStatus() const
	{
		return status.c_str();
	}

	// drops every BLAS, e.g. at a level change when the models they were built from go away
	void					Clear();

	// builds the BLASes this view still needs and its TLAS; false if there is nothing to trace against
	bool					Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef );

	nvrhi::rt::IAccelStruct*	GetTLAS() const
	{
		return tlas;
	}

	// id of an entity of the last updated view, as stored in its instances' InstanceID; 0 if unknown
	uint32_t				GetEntityId( const viewEntity_t* space ) const;

	int						GetNumInstances() const
	{
		return numInstances;
	}
	int						GetNumSkinned() const
	{
		return numSkinned;
	}
	int						GetNumBLAS() const
	{
		return int( blasCache.size() );
	}
	size_t					GetBLASTriangles() const
	{
		return blasTriangles;
	}

private:
	struct ModelBLAS
	{
		nvrhi::rt::AccelStructHandle	blas;		// null when the model has no ray traced surfaces
		nvrhi::BufferHandle				vertexBuffer;
		nvrhi::BufferHandle				indexBuffer;

		// identifies the geometry the BLAS was built from, in case a freed model's address is reused
		int								numSurfaces = 0;
		const void*						firstGeometry = nullptr;
		int								numIndexes = 0;
	};

	const ModelBLAS*		GetBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model );
	void					BuildBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, ModelBLAS& entry );

	// skinned meshes: skins this view's skinned shadow casters and adds their instances
	void					AddSkinnedInstances( nvrhi::ICommandList* commandList, const viewDef_t* viewDef );
	bool					InitSkinning();

	struct SkinnedBLAS
	{
		nvrhi::rt::AccelStructHandle	blas;
		int								numVerts = 0;
		int								numIndexes = 0;
		uint64_t						geometryKey = 0;	// the vertex cache handles it was built from
		uint64_t						jointsHash = 0;		// the joints it was last skinned with
		bool							refitted = false;	// last updated by a refit: rebuilt in full once the joints settle
		int								lastUsed = 0;
	};
	// one per entity and noselfshadow split, keyed by entityIndex * 2 + split; kept while the
	// entity's joints do not change, so a corpse at rest costs no skinning and no BLAS update
	std::unordered_map<uint64_t, SkinnedBLAS>	skinnedBLAS;
	int											skinnedUpdate = 0;
	std::unordered_map<const viewEntity_t*, uint32_t>		entityIds;

	nvrhi::ShaderHandle						skinningShader;
	nvrhi::BindingLayoutHandle				skinningLayout;
	nvrhi::ComputePipelineHandle			skinningPipeline;
	nvrhi::BufferHandle						skinnedPositions;		// float3 per skinned vertex, rewritten each view
	size_t									skinnedPositionsSize = 0;
	std::unordered_map<uint64_t, nvrhi::BindingSetHandle>	skinningSets;	// by vertex buffer and joint buffer
	bool									skinningFailed = false;
	int										numSkinned = 0;

public:
	// last view: skinned shadow surfaces seen, and why some stayed in the shadow maps
	int										skinnedSeen = 0;
	int										skinnedRejectedEntity = 0;
	int										skinnedRejectedMaterial = 0;
	int										skinnedKept = 0;		// BLASes reused as they were
	int										skinnedRefit = 0;		// skinned and refitted
	int										skinnedBuilt = 0;		// skinned and built in full

	nvrhi::IDevice*			device = nullptr;
	bool					supported = false;
	std::string				status = "not initialised";

	std::unordered_map<const idRenderModel*, ModelBLAS>	blasCache;
	size_t					blasTriangles = 0;

	nvrhi::rt::AccelStructHandle			tlas;
	size_t									tlasCapacity = 0;
	std::vector<nvrhi::rt::InstanceDesc>	instances;
	int										numInstances = 0;
};

#endif
