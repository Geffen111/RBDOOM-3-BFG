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
class idImage;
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

Alpha tested (perforated) static surfaces are in the shadow BLAS as non-opaque geometry while
r_rtShadowsAlphaTested is on: the shadow rays look them up in the hit tables below and test
their texture, so grates and fences cast holed shadows. Noselfshadow static surfaces, alpha tested
ones whose test the tables cannot repeat (see R_RTAlphaTestTraceable), CPU deformed models, and
entities with skins on static models or per-view shadow suppression are left out of the shadows;
they keep casting into the shadow map atlas, and the interaction shader multiplies both shadows
together.

For ray traced reflections (Update with reflections set) the scene also holds what the shadows
leave out but the eye sees: each static model gets a second BLAS of its drawn surfaces that cast
no ray traced shadow (alpha tested ones as non-opaque geometry, tested against their texture in
the shader), instanced with mask RT_MASK_REFLECTION_ONLY so shadow rays (mask RT_MASK_SHADOW)
skip it; and every world area model is instanced, not only those in view, so reflections behind
the camera are not empty. Every BLAS keeps one geometry per surface, and a hit shader finds the
surface's vertices, indices and material through tables: GetGeometryTable (one RTGeometryGPU per
geometry; an instance's InstanceContributionToHitGroupIndex is its BLAS's first entry, plus
GeometryIndex), GetMaterialTable (RTMaterialGPU) and the bindless GetDescriptorTable of the
textures and buffers they refer to (textures as Texture2D in space 1, buffers as
ByteAddressBuffer in space 2, the same slots).

================================================================================================
*/

// a surface whose shadow comes from the ray traced scene rather than the shadow map
bool R_MaterialInRayTracingScene( const idMaterial* material, bool skinned );
bool R_SurfaceInRayTracingScene( const drawSurf_t* surf );
const char* R_RayTracingSceneExclusion( const drawSurf_t* surf );

// instance masks: shadow rays trace RT_MASK_SHADOW, reflection rays everything
static const uint32_t RT_MASK_SHADOW = 1;
static const uint32_t RT_MASK_REFLECTION_ONLY = 2;

// one per BLAS geometry; byte offsets into bindless ByteAddressBuffers. Vertices are idDrawVert
// (32 bytes), indices 16 bit and relative to vertexOffset. Matches rt_tables.inc.hlsl.
struct RTGeometryGPU
{
	uint32_t	vertexBuffer;		// bindless slot
	uint32_t	vertexOffset;
	uint32_t	indexBuffer;		// bindless slot
	uint32_t	indexOffset;
	uint32_t	material;			// into the material table
	uint32_t	flags;				// RT_GEOMETRY_*
	uint32_t	pad[2];
};

static const uint32_t RT_GEOMETRY_ALPHA_TESTED = 1;
static const uint32_t RT_GEOMETRY_TRANSLUCENT = 2;	// glass and glows: reflection rays see through it, other rays ignore it
static const uint32_t RT_GEOMETRY_NO_SELF_SHADOW = 4;	// noselfshadow: shadow rays from its own entity pass through, other rays take it as solid

// what a hit shader can do of a Doom 3 material: its first diffuse stage, its alpha test, and its
// first unlit additive or opaque ambient stage as emission. Matches rt_tables.inc.hlsl.
struct RTMaterialGPU
{
	uint32_t	diffuseTexture;		// bindless slots
	uint32_t	alphaTexture;
	uint32_t	emissiveTexture;
	uint32_t	flags;				// RT_MATERIAL_*
	float		diffuseS[4];		// texture matrix rows: s = dot( float3( u, v, 1 ), S.xyw )
	float		diffuseT[4];
	float		diffuseColor[4];
	float		alphaS[4];
	float		alphaT[4];
	float		emissiveS[4];
	float		emissiveT[4];
	float		emissiveColor[4];
	float		alphaRef;
	float		envColor[3];		// RT_MATERIAL_GLASS_ENV: the environment stage's colour
};

static const uint32_t RT_MATERIAL_DIFFUSE_YCOCG = 1;
static const uint32_t RT_MATERIAL_ALPHA_TEST = 2;
static const uint32_t RT_MATERIAL_EMISSIVE_YCOCG = 4;
static const uint32_t RT_MATERIAL_EMISSIVE = 8;
static const uint32_t RT_MATERIAL_TWO_SIDED = 16;
// translucent materials: the diffuse slot holds a filter (multiply) or blend (alpha) layer, the
// emissive slot an additive one; a reflection ray passing through applies them to what lies behind
static const uint32_t RT_MATERIAL_TRANSLUCENT = 32;
static const uint32_t RT_MATERIAL_FILTER = 64;
static const uint32_t RT_MATERIAL_BLEND = 128;
static const uint32_t RT_MATERIAL_GLASS_ENV = 256;		// an additive environment cubemap stage: the probe reflected off the glass
static const uint32_t RT_MATERIAL_GLASS_MASK = 512;		// the alpha slot holds the mask that weights it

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

	// builds the BLASes this view still needs and its TLAS; false if there is nothing to trace against.
	// With reflections, also the reflection-only geometry and the world areas out of view, and the
	// geometry and material tables for hit shading
	bool					Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, bool reflections = false );

	// hit shading, valid after an Update that found something to trace (the shadow rays read them too)
	bool					HasHitTables() const
	{
		return hitTablesValid;
	}
	nvrhi::IBuffer*			GetGeometryTable() const
	{
		return geometryTable;
	}
	nvrhi::IBuffer*			GetMaterialTable() const
	{
		return materialTable;
	}
	nvrhi::IBindingLayout*	GetBindlessLayout() const
	{
		return bindlessLayout;
	}
	nvrhi::IDescriptorTable*	GetDescriptorTable() const
	{
		return descriptorTable;
	}
	int						GetNumMaterials() const
	{
		return int( materials.size() );
	}
	int						GetNumGeometries() const
	{
		return int( geometries.size() );
	}

	// the vertex cache buffers this view's skinned table entries point at; NVRHI does not track
	// buffers read through the descriptor table, so a hit shading pass puts them in a readable state
	const std::vector<nvrhi::IBuffer*>&	GetSkinnedHitBuffers() const
	{
		return skinnedHitBuffers;
	}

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
	// entities of the last view in the scene for reflections and ambient occlusion only (noshadows)
	int						GetNumReflectionOnlyEntities() const
	{
		return numReflectionOnlyEntities;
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
		nvrhi::rt::AccelStructHandle	blas;		// shadow casters; null when the model has none
		nvrhi::rt::AccelStructHandle	extraBlas;	// drawn surfaces that are not ray traced shadow casters
		nvrhi::BufferHandle				vertexBuffer;	// idDrawVert of every surface in either BLAS
		nvrhi::BufferHandle				indexBuffer;	// 16 bit, per surface
		uint32_t						firstTableGeometry = 0;	// into the geometry table, for blas
		uint32_t						firstExtraTableGeometry = 0;	// and for extraBlas
		bool							hasExtra = false;		// built with the reflection geometry

		// identifies the geometry the BLAS was built from, in case a freed model's address is reused
		int								numSurfaces = 0;
		const void*						firstGeometry = nullptr;
		int								numIndexes = 0;
	};

	const ModelBLAS*		GetBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, bool reflections );
	void					BuildBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, ModelBLAS& entry, bool reflections );
	void					AddModelInstances( const ModelBLAS* entry, const float* modelMatrix, uint32_t entityId, bool reflections, uint32_t shadowMask );

	// hit shading tables
	bool					InitBindless();
	uint32_t				GetTextureSlot( idImage* image );
	uint32_t				GetBufferSlot( nvrhi::IBuffer* buffer );
	uint32_t				GetMaterialIndex( const idMaterial* material );
	void					WriteDescriptor( uint32_t slot, const nvrhi::BindingSetItem& item );
	void					UploadHitTables( nvrhi::ICommandList* commandList );

	nvrhi::BindingLayoutHandle				bindlessLayout;
	nvrhi::DescriptorTableHandle			descriptorTable;
	uint32_t								descriptorCapacity = 0;
	uint32_t								nextSlot = 0;
	struct TextureSlot
	{
		uint32_t		slot;
		nvrhi::ITexture*	texture;	// what the slot holds; rewritten if the image reloads
	};
	std::unordered_map<idImage*, TextureSlot>				textureSlots;
	std::unordered_map<nvrhi::IBuffer*, uint32_t>			bufferSlots;
	std::unordered_map<const idMaterial*, uint32_t>			materialIndex;
	std::vector<RTMaterialGPU>								materials;
	std::vector<RTGeometryGPU>								geometries;			// static models, then this view's skinned surfaces
	size_t													numStaticGeometries = 0;
	nvrhi::BufferHandle										geometryTable;
	nvrhi::BufferHandle										materialTable;
	size_t													uploadedMaterials = 0;
	bool													bindlessFailed = false;
	bool													hitTablesValid = false;
	bool													reflectionScene = false;	// this Update included the reflection geometry
	std::vector<nvrhi::IBuffer*>							skinnedHitBuffers;

	// fork: what the scene lets go of, held until no frame still in flight can use it. NVRHI keeps
	// alive what a command list names, but a TLAS rebuilt in place drops its BLASes as soon as the
	// new build is recorded, the bindless table reads buffers without holding them, and growing the
	// table in place hands its old descriptors straight back to the heap. A frame queued ahead on
	// the GPU (more of them at a high com_engineHz) would then trace freed memory: a GPU page fault.
	// Held per renderer frame and released RT_RETIRE_FRAMES frames later (more than NUM_FRAME_DATA).
	static const int						RT_RETIRE_FRAMES = 5;
	struct RetiredFrame
	{
		int									frame = -1;
		std::vector<nvrhi::ResourceHandle>	resources;
		std::vector<nvrhi::IBuffer*>		slotBuffers;	// their bindless slots come free with them
	};
	RetiredFrame							retired[ RT_RETIRE_FRAMES ];
	int										retireBucket = 0;
	int										churnFrame = -1;		// r_rtDebugChurn
	std::vector<uint32_t>					freeSlots;

	void					BeginRetireFrame( int frame );
	void					Retire( nvrhi::IResource* resource );
	void					RetireModel( const ModelBLAS& entry );
	void					ReleaseRetired();		// all of it; the GPU must be idle
	void					GrowDescriptorTable( uint32_t slot );

	// skinned meshes: skins this view's skinned shadow casters and adds their instances
	void					AddSkinnedInstances( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, bool reflections );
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
	int										numReflectionOnlyEntities = 0;
};

#endif
