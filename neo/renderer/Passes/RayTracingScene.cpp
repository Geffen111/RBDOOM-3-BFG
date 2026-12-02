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

#include "precompiled.h"
#pragma hdrstop

#include "renderer/RenderCommon.h"
#include "RayTracingScene.h"

#include <algorithm>

void RB_GetShaderTextureMatrix( const float* shaderRegisters, const textureStage_t* texture, float matrix[16] );

// fork: set by RayTracingScene::Update, true while alpha tested static casters are ray traced
static bool rtAlphaTestedShadows = false;
// and the cvars the static BLASes are built by (see Update): a change builds them all again
static int rtStaticRules = -1;

extern idCVar r_forceShadowMapsOnAlphaTestedSurfaces;

// the frontend's rule (R_AddSingleModel): alpha tested surfaces cast shadow maps even with noShadows
// while r_forceShadowMapsOnAlphaTestedSurfaces is on, so the rays must see them too
static bool R_RTMaterialCastsShadow( const idMaterial* material )
{
	return material->SurfaceCastsShadow() || ( material->Coverage() == MC_PERFORATED && r_forceShadowMapsOnAlphaTestedSurfaces.GetBool() );
}

// an alpha tested material whose alpha test the hit tables can repeat: every enabled alpha tested
// stage a plain explicitly mapped image, with registers that do not change (see GetMaterialIndex)
static bool R_RTAlphaTestTraceable( const idMaterial* material )
{
	const float* regs = material->ConstantRegisters();
	if( regs == NULL )
	{
		return false;
	}

	bool found = false;
	for( int i = 0; i < material->GetNumStages(); i++ )
	{
		const shaderStage_t* stage = material->GetStage( i );
		if( !stage->hasAlphaTest || !regs[ stage->conditionRegister ] )
		{
			continue;
		}
		if( stage->texture.image == NULL || stage->texture.cinematic != NULL || stage->newStage != NULL || stage->texture.texgen != TG_EXPLICIT )
		{
			return false;
		}
		found = true;
	}
	return found;
}

bool R_MaterialInRayTracingScene( const idMaterial* material, bool skinned )
{
	if( material == NULL || !R_RTMaterialCastsShadow( material ) )
	{
		return false;
	}

	if( skinned )
	{
		// Doom 3's character materials are alpha tested and noselfshadow. The alpha test only
		// trims edges (torn cloth, hair), so skinned meshes are traced as opaque; noselfshadow is
		// honoured per entity by the shadow ray (see RayTracedShadow in interactionSM.ps.hlsl).
		return material->Coverage() == MC_OPAQUE || material->Coverage() == MC_PERFORATED;
	}

	// static models: opaque, and perforated surfaces such as grates when the shadow rays can alpha
	// test them through the hit tables (non-opaque BLAS geometry). Noselfshadow surfaces are
	// non-opaque geometry the shadow ray filters by entity (RT_GEOMETRY_NO_SELF_SHADOW, see BuildBLAS)
	if( material->Coverage() == MC_PERFORATED )
	{
		return rtAlphaTestedShadows && R_RTAlphaTestTraceable( material );
	}
	return material->Coverage() == MC_OPAQUE;
}

// debug (r_rtShadowsListMapCasters): why a surface stays out of the ray traced scene
const char* R_RayTracingSceneExclusion( const drawSurf_t* surf )
{
	const idMaterial* material = surf->material;
	if( surf->space == NULL || material == NULL )
	{
		return "no entity or material";
	}
	if( !R_RTMaterialCastsShadow( material ) )
	{
		return "casts no shadow";
	}
	if( surf->jointCache )
	{
		return surf->space->rtSkinnedCaster ? "skinned, material not traced" : "skinned, entity not a traced caster";
	}
	if( material->Coverage() == MC_PERFORATED )
	{
		if( !rtAlphaTestedShadows )
		{
			return "perforated, alpha tested rays off";
		}
		if( material->ConstantRegisters() == NULL )
		{
			return "perforated, registers not constant";
		}
		if( !R_RTAlphaTestTraceable( material ) )
		{
			return "perforated, alpha stage not traceable";
		}
	}
	else if( material->Coverage() != MC_OPAQUE )
	{
		return "not opaque";
	}
	return surf->space->rtShadowModel == NULL ? "entity has no traced model" : "in the scene";
}

bool R_SurfaceInRayTracingScene( const drawSurf_t* surf )
{
	if( surf->space == NULL || !R_MaterialInRayTracingScene( surf->material, surf->jointCache != 0 ) )
	{
		return false;
	}

	if( surf->jointCache )
	{
		return surf->space->rtSkinnedCaster && r_rtShadowsSkinned.GetBool();
	}

	return surf->space->rtShadowModel != NULL;
}

RayTracingScene::RayTracingScene()
{
}

RayTracingScene::~RayTracingScene()
{
	Clear();
	tlas = nullptr;
}

bool RayTracingScene::Init( nvrhi::IDevice* _device )
{
	device = _device;
	supported = false;

	if( device->getGraphicsAPI() != nvrhi::GraphicsAPI::D3D12 )
	{
		status = "ray traced shadows are only implemented for DX12 so far (set r_graphicsAPI dx12)";
		return false;
	}

	if( !device->queryFeatureSupport( nvrhi::Feature::RayQuery ) )
	{
		status = "this GPU or driver does not support inline ray queries (DXR 1.1)";
		return false;
	}

	supported = true;
	status = "ready";
	return true;
}

void RayTracingScene::Clear()
{
	bool held = !blasCache.empty() || !skinnedBLAS.empty();
	for( const RetiredFrame& r : retired )
	{
		held = held || !r.resources.empty();
	}
	if( device && held )
	{
		device->waitForIdle();
	}
	ReleaseRetired();
	freeSlots.clear();
	blasCache.clear();
	blasTriangles = 0;
	numInstances = 0;
	skinnedBLAS.clear();
	skinningSets.clear();
	numSkinned = 0;

	// the hit shading tables refer to this level's models, materials and images
	textureSlots.clear();
	bufferSlots.clear();
	materialIndex.clear();
	materials.clear();
	geometries.clear();
	numStaticGeometries = 0;
	uploadedMaterials = 0;
	hitTablesValid = false;
	if( descriptorTable )
	{
		nextSlot = 0;
		GetTextureSlot( globalImages->whiteImage );
	}
}

// fork: a new renderer frame frees what was retired RT_RETIRE_FRAMES frames ago (or before): no
// frame in flight can use it any more. Its bindless slots go back on the free list with it
void RayTracingScene::BeginRetireFrame( int frame )
{
	const int bucket = ( ( frame % RT_RETIRE_FRAMES ) + RT_RETIRE_FRAMES ) % RT_RETIRE_FRAMES;
	retireBucket = bucket;
	RetiredFrame& r = retired[ bucket ];
	if( r.frame == frame )
	{
		return;
	}

	for( nvrhi::IBuffer* buffer : r.slotBuffers )
	{
		auto it = bufferSlots.find( buffer );
		if( it != bufferSlots.end() )
		{
			freeSlots.push_back( it->second );
			bufferSlots.erase( it );
		}
	}
	r.slotBuffers.clear();
	r.resources.clear();
	r.frame = frame;
}

void RayTracingScene::Retire( nvrhi::IResource* resource )
{
	if( resource != nullptr )
	{
		retired[ retireBucket ].resources.push_back( resource );
	}
}

void RayTracingScene::RetireModel( const ModelBLAS& entry )
{
	Retire( entry.blas );
	Retire( entry.extraBlas );
	for( nvrhi::IBuffer* buffer : { entry.vertexBuffer.Get(), entry.indexBuffer.Get() } )
	{
		if( buffer != nullptr )
		{
			Retire( buffer );
			// the slot keeps its descriptor until the buffer goes, so nothing can read a freed buffer
			// through it, nor a new buffer at the same address be handed the stale slot
			retired[ retireBucket ].slotBuffers.push_back( buffer );
		}
	}
}

void RayTracingScene::ReleaseRetired()
{
	for( RetiredFrame& r : retired )
	{
		for( nvrhi::IBuffer* buffer : r.slotBuffers )
		{
			bufferSlots.erase( buffer );
		}
		r.slotBuffers.clear();
		r.resources.clear();
		r.frame = -1;
	}
}

bool RayTracingScene::InitSkinning()
{
	if( skinningPipeline )
	{
		return true;
	}
	if( skinningFailed )
	{
		return false;
	}

	skinningShader = renderProgManager.GetProgramInfo( BUILTIN_RT_SKINNING_CS ).cs;
	if( !skinningShader )
	{
		skinningFailed = true;
		common->Warning( "RT shadows: skinning shader missing, skinned meshes stay in the shadow maps" );
		return false;
	}

	nvrhi::BindingLayoutDesc layoutDesc;
	layoutDesc.visibility = nvrhi::ShaderType::Compute;
	layoutDesc.bindings =
	{
		nvrhi::BindingLayoutItem::PushConstants( 0, sizeof( uint32 ) * 4 ),
		nvrhi::BindingLayoutItem::RawBuffer_SRV( 0 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 1 ),
		nvrhi::BindingLayoutItem::RawBuffer_UAV( 0 )
	};
	skinningLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.CS = skinningShader;
	pipelineDesc.bindingLayouts = { skinningLayout };
	skinningPipeline = device->createComputePipeline( pipelineDesc );

	if( !skinningPipeline )
	{
		skinningFailed = true;
		common->Warning( "RT shadows: could not create the skinning pipeline" );
		return false;
	}
	return true;
}

void RayTracingScene::AddSkinnedInstances( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, bool reflections )
{
	numSkinned = 0;
	skinnedHitBuffers.clear();
	skinnedSeen = skinnedRejectedEntity = skinnedRejectedMaterial = 0;
	skinnedKept = skinnedRefit = skinnedBuilt = 0;
	if( !InitSkinning() )
	{
		return;
	}

	// this view's skinned shadow casters, once each
	struct SkinnedSurf
	{
		const drawSurf_t*	surf;
		int					numVerts;
	};
	idList<SkinnedSurf> surfs;
	size_t totalBytes = 0;

	for( const viewLight_t* vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next )
	{
		const drawSurf_t* lists[ 2 ] = { vLight->globalShadows, vLight->localShadows };
		for( const drawSurf_t* list : lists )
		{
			for( const drawSurf_t* surf = list; surf != NULL; surf = surf->nextOnLight )
			{
				if( !surf->jointCache || surf->numIndexes == 0 )
				{
					continue;
				}
				skinnedSeen++;
				if( !R_SurfaceInRayTracingScene( surf ) )
				{
					if( surf->space == NULL || !surf->space->rtSkinnedCaster )
					{
						skinnedRejectedEntity++;
					}
					else
					{
						skinnedRejectedMaterial++;
					}
					continue;
				}

				bool seen = false;
				for( int i = 0; i < surfs.Num() && !seen; i++ )
				{
					const drawSurf_t* other = surfs[ i ].surf;
					seen = other->ambientCache == surf->ambientCache && other->jointCache == surf->jointCache && other->space == surf->space;
				}
				if( seen )
				{
					continue;
				}

				const int numVerts = int( ( surf->ambientCache >> VERTCACHE_SIZE_SHIFT ) & VERTCACHE_SIZE_MASK ) / int( sizeof( idDrawVert ) );
				if( numVerts <= 0 )
				{
					continue;
				}

				surfs.Append( { surf, numVerts } );
				totalBytes += ALIGN( numVerts * 12, 256 );
			}
		}
	}

	if( surfs.Num() == 0 )
	{
		return;
	}

	// group each entity's surfaces together, they share one BLAS; in a fixed order within it, so a
	// kept BLAS's geometry indices still match the surfaces' hit table entries
	std::stable_sort( surfs.Ptr(), surfs.Ptr() + surfs.Num(), []( const SkinnedSurf & a, const SkinnedSurf & b )
	{
		if( a.surf->space != b.surf->space )
		{
			return a.surf->space < b.surf->space;
		}
		return a.surf->ambientCache < b.surf->ambientCache;
	} );

	if( !skinnedPositions || skinnedPositionsSize < totalBytes )
	{
		skinnedPositionsSize = ALIGN( totalBytes + totalBytes / 2, 65536 );

		nvrhi::BufferDesc desc;
		desc.byteSize = skinnedPositionsSize;
		desc.debugName = "RT skinned positions";
		desc.canHaveUAVs = true;
		desc.canHaveRawViews = true;
		desc.isAccelStructBuildInput = true;
		desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
		desc.keepInitialState = true;
		Retire( skinnedPositions );
		skinnedPositions = device->createBuffer( desc );
		skinningSets.clear();
	}

	skinnedUpdate++;

	// each entity's surfaces go into one BLAS, or two when some are noselfshadow (that is per
	// instance). Decide for each what this view does with it: keep it as it is when the joints
	// have not changed since it was built, refit it when they have, build it in full when it is
	// new or when the joints have just settled after refits (a refitted BVH loosens as the mesh moves)
	enum skinnedAction_t { SKINNED_KEEP, SKINNED_REFIT, SKINNED_BUILD };
	struct SkinnedGroup
	{
		int					first;			// surfs[ first .. last ), the surfaces with this split among them
		int					last;
		bool				noSelfShadow;
		uint64_t			key;			// into skinnedBLAS
		uint64_t			geometryKey;
		uint64_t			jointsHash;
		int					numVerts;
		int					numIndexes;
		skinnedAction_t		action;
	};
	idList<SkinnedGroup> groups;
	idList<int> surfGroup;
	surfGroup.SetNum( surfs.Num() );

	const bool cacheSkinned = r_rtShadowsSkinnedCache.GetBool();
	for( int first = 0; first < surfs.Num(); )
	{
		const viewEntity_t* space = surfs[ first ].surf->space;
		int last = first + 1;
		while( last < surfs.Num() && surfs[ last ].surf->space == space )
		{
			last++;
		}

		for( int split = 0; split < 2; split++ )
		{
			SkinnedGroup g = {};
			g.first = first;
			g.last = last;
			g.noSelfShadow = ( split == 1 );
			g.key = ( uint64_t( uint32_t( space->entityIndex ) ) << 1 ) | uint64_t( split );
			g.jointsHash = 0xcbf29ce484222325ull;
			bool any = false;
			for( int i = first; i < last; i++ )
			{
				const drawSurf_t* surf = surfs[ i ].surf;
				const bool noSelf = surf->material->TestMaterialFlag( MF_NOSELFSHADOW ) && r_rtShadowsNoSelfShadow.GetBool();
				if( noSelf != g.noSelfShadow )
				{
					continue;
				}
				any = true;
				surfGroup[ i ] = groups.Num();
				g.geometryKey = g.geometryKey * 1099511628211ull + surf->ambientCache;
				g.jointsHash = ( g.jointsHash ^ surf->jointsHash ) * 1099511628211ull;
				g.numVerts += surfs[ i ].numVerts;
				g.numIndexes += surf->numIndexes;
			}
			if( !any )
			{
				continue;
			}

			auto it = skinnedBLAS.find( g.key );
			const bool sameGeometry = it != skinnedBLAS.end() && it->second.blas && it->second.geometryKey == g.geometryKey &&
									  it->second.numVerts == g.numVerts && it->second.numIndexes == g.numIndexes;
			if( !sameGeometry )
			{
				g.action = SKINNED_BUILD;
			}
			else if( it->second.jointsHash != g.jointsHash || !cacheSkinned )
			{
				g.action = SKINNED_REFIT;
			}
			else if( it->second.refitted )
			{
				g.action = SKINNED_BUILD;
			}
			else
			{
				g.action = SKINNED_KEEP;
			}
			groups.Append( g );
		}

		first = last;
	}

	// pass 1: skin what is to be built or refitted into disjoint ranges of the scratch buffer, with no barriers in between
	idList<nvrhi::rt::GeometryDesc> geometry;
	idList<bool> skinned;
	geometry.SetNum( surfs.Num() );
	skinned.SetNum( surfs.Num() );
	size_t outputOffset = 0;

	commandList->setEnableUavBarriersForBuffer( skinnedPositions, false );

	for( int i = 0; i < surfs.Num(); i++ )
	{
		const SkinnedSurf& s = surfs[ i ];
		const drawSurf_t* surf = s.surf;
		skinned[ i ] = false;
		if( groups[ surfGroup[ i ] ].action == SKINNED_KEEP )
		{
			continue;
		}

		idVertexBuffer vertexBuffer;
		idIndexBuffer indexBuffer;
		idUniformBuffer jointBuffer;
		if( !vertexCache.GetVertexBuffer( surf->ambientCache, &vertexBuffer ) || !vertexCache.GetIndexBuffer( surf->indexCache, &indexBuffer ) ||
				!vertexCache.GetJointBuffer( surf->jointCache, &jointBuffer ) )
		{
			continue;
		}

		const uint64_t setKey = uint64_t( uintptr_t( vertexBuffer.GetAPIObject() ) ) * 31 + uint64_t( uintptr_t( jointBuffer.GetAPIObject() ) );
		nvrhi::BindingSetHandle& bindingSet = skinningSets[ setKey ];
		if( !bindingSet )
		{
			nvrhi::BindingSetDesc setDesc;
			setDesc.bindings =
			{
				nvrhi::BindingSetItem::PushConstants( 0, sizeof( uint32 ) * 4 ),
				nvrhi::BindingSetItem::RawBuffer_SRV( 0, vertexBuffer.GetAPIObject() ),
				nvrhi::BindingSetItem::StructuredBuffer_SRV( 1, jointBuffer.GetAPIObject() ),
				nvrhi::BindingSetItem::RawBuffer_UAV( 0, skinnedPositions )
			};
			bindingSet = device->createBindingSet( setDesc, skinningLayout );
		}

		nvrhi::ComputeState state;
		state.pipeline = skinningPipeline;
		state.bindings = { bindingSet };
		commandList->setComputeState( state );

		const uint32 constants[ 4 ] =
		{
			uint32( vertexBuffer.GetOffset() ),
			uint32( s.numVerts ),
			uint32( jointBuffer.GetOffset() / sizeof( idVec4 ) ),
			uint32( outputOffset )
		};
		commandList->setPushConstants( constants, sizeof( constants ) );
		commandList->dispatch( ( s.numVerts + 63 ) / 64 );

		nvrhi::rt::GeometryDesc& desc = geometry[ i ];
		desc = nvrhi::rt::GeometryDesc();
		desc.geometryType = nvrhi::rt::GeometryType::Triangles;
		desc.flags = nvrhi::rt::GeometryFlags::Opaque;
		auto& triangles = desc.geometryData.triangles;
		triangles.vertexBuffer = skinnedPositions;
		triangles.vertexOffset = outputOffset;
		triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
		triangles.vertexStride = 12;
		triangles.vertexCount = s.numVerts;
		triangles.indexBuffer = indexBuffer.GetAPIObject();
		triangles.indexOffset = indexBuffer.GetOffset();
		triangles.indexFormat = ( sizeof( triIndex_t ) == 2 ) ? nvrhi::Format::R16_UINT : nvrhi::Format::R32_UINT;
		triangles.indexCount = surf->numIndexes;
		skinned[ i ] = true;

		outputOffset += ALIGN( s.numVerts * 12, 256 );
	}

	commandList->setEnableUavBarriersForBuffer( skinnedPositions, true );

	// pass 2: build, refit or keep each BLAS, and add its instance
	const nvrhi::rt::AccelStructBuildFlags createFlags = nvrhi::rt::AccelStructBuildFlags::PreferFastBuild | nvrhi::rt::AccelStructBuildFlags::AllowUpdate;
	for( int gi = 0; gi < groups.Num(); gi++ )
	{
		const SkinnedGroup& g = groups[ gi ];
		SkinnedBLAS& entry = skinnedBLAS[ g.key ];
		entry.lastUsed = skinnedUpdate;

		if( g.action == SKINNED_KEEP )
		{
			skinnedKept++;
		}
		else
		{
			std::vector<nvrhi::rt::GeometryDesc> geometries;
			bool complete = true;
			for( int i = g.first; i < g.last; i++ )
			{
				if( surfGroup[ i ] != gi )
				{
					continue;
				}
				if( !skinned[ i ] )
				{
					complete = false;
					break;
				}
				geometries.push_back( geometry[ i ] );
			}
			if( !complete )
			{
				// a buffer was missing: drop the entry so the next view builds it afresh
				Retire( entry.blas );
				skinnedBLAS.erase( g.key );
				continue;
			}

			bool refit = ( g.action == SKINNED_REFIT );
			if( !entry.blas || entry.numVerts != g.numVerts || entry.numIndexes != g.numIndexes )
			{
				nvrhi::rt::AccelStructDesc blasDesc;
				blasDesc.isTopLevel = false;
				blasDesc.bottomLevelGeometries = geometries;
				blasDesc.buildFlags = createFlags;
				blasDesc.debugName = "BLAS skinned";
				Retire( entry.blas );
				entry.blas = device->createAccelStruct( blasDesc );
				entry.numVerts = g.numVerts;
				entry.numIndexes = g.numIndexes;
				refit = false;
			}
			if( !entry.blas )
			{
				skinnedBLAS.erase( g.key );
				continue;
			}

			commandList->buildBottomLevelAccelStruct( entry.blas, geometries.data(), geometries.size(),
					refit ? ( createFlags | nvrhi::rt::AccelStructBuildFlags::PerformUpdate ) : createFlags );

			entry.geometryKey = g.geometryKey;
			entry.jointsHash = g.jointsHash;
			entry.refitted = refit;
			if( refit )
			{
				skinnedRefit++;
			}
			else
			{
				skinnedBuilt++;
			}
		}

		// hit shading: the surfaces' vertices and indices as the vertex cache holds them (the BLAS
		// was built from skinned positions, but texture coordinates and normals are the mesh's own)
		// (also without reflections: the shadow rays look up every non-opaque candidate's entry)
		uint32_t firstGeometry = 0;
		if( descriptorTable )
		{
			firstGeometry = uint32_t( geometries.size() );
			for( int i = g.first; i < g.last; i++ )
			{
				if( surfGroup[ i ] != gi )
				{
					continue;
				}
				const drawSurf_t* surf = surfs[ i ].surf;
				idVertexBuffer vertexBuffer;
				idIndexBuffer indexBuffer;
				RTGeometryGPU geo = {};
				if( vertexCache.GetVertexBuffer( surf->ambientCache, &vertexBuffer ) && vertexCache.GetIndexBuffer( surf->indexCache, &indexBuffer ) )
				{
					geo.vertexBuffer = GetBufferSlot( vertexBuffer.GetAPIObject() );
					geo.vertexOffset = uint32_t( vertexBuffer.GetOffset() );
					geo.indexBuffer = GetBufferSlot( indexBuffer.GetAPIObject() );
					geo.indexOffset = uint32_t( indexBuffer.GetOffset() );
					skinnedHitBuffers.push_back( vertexBuffer.GetAPIObject() );
					skinnedHitBuffers.push_back( indexBuffer.GetAPIObject() );
				}
				geo.material = GetMaterialIndex( surf->material );
				geometries.push_back( geo );
			}
		}

		const viewEntity_t* space = surfs[ g.first ].surf->space;
		nvrhi::rt::InstanceDesc instance;
		const float* m = space->modelMatrix;
		for( int r = 0; r < 3; r++ )
		{
			instance.transform[ r * 4 + 0 ] = m[ 0 * 4 + r ];
			instance.transform[ r * 4 + 1 ] = m[ 1 * 4 + r ];
			instance.transform[ r * 4 + 2 ] = m[ 2 * 4 + r ];
			instance.transform[ r * 4 + 3 ] = m[ 3 * 4 + r ];
		}
		instance.instanceID = GetEntityId( space );
		instance.instanceMask = RT_MASK_SHADOW;
		instance.instanceContributionToHitGroupIndex = firstGeometry;
		instance.flags = nvrhi::rt::InstanceFlags::TriangleCullDisable;
		if( g.noSelfShadow )
		{
			// non-opaque, so the shadow ray gets to skip it when it lights this entity
			instance.flags = instance.flags | nvrhi::rt::InstanceFlags::ForceNonOpaque;
		}
		instance.bottomLevelAS = entry.blas;
		instances.push_back( instance );
		numSkinned++;
	}

	// let go of the BLASes of entities not seen for a while
	for( auto it = skinnedBLAS.begin(); it != skinnedBLAS.end(); )
	{
		if( skinnedUpdate - it->second.lastUsed > 600 )
		{
			Retire( it->second.blas );
			it = skinnedBLAS.erase( it );
		}
		else
		{
			++it;
		}
	}
}

// fork: a translucent material the reflection rays can see through: glass and glows whose stages
// are plain explicitly mapped images (no deforms, which move the geometry the BLAS holds, and no
// screen-mapped or program stages such as heat haze)
static bool R_RTTranslucentTraceable( const idMaterial* material )
{
	if( material->Deform() != DFRM_NONE )
	{
		return false;
	}
	for( int i = 0; i < material->GetNumStages(); i++ )
	{
		const shaderStage_t* stage = material->GetStage( i );
		if( stage->texture.image != NULL && stage->texture.cinematic == NULL && stage->newStage == NULL && stage->texture.texgen == TG_EXPLICIT )
		{
			return true;
		}
	}
	return false;
}

// fork: a static surface the reflections see although the ray traced shadows leave it out: drawn,
// opaque, alpha tested or a translucent layer the rays pass through
static bool R_MaterialInReflections( const idMaterial* material )
{
	if( material == NULL || !material->IsDrawn() || material->IsPortalSky() || material->GetSort() == SS_SUBVIEW )
	{
		return false;
	}
	if( material->Coverage() == MC_TRANSLUCENT )
	{
		return R_RTTranslucentTraceable( material );
	}
	return material->Coverage() == MC_OPAQUE || material->Coverage() == MC_PERFORATED;
}

// fork: lists the translucent world surfaces reflection rays see through, nearest to the view
// first, to find places to test glass in reflections
CONSOLE_COMMAND( rtListTranslucent, "lists the translucent world surfaces ray traced reflections see through, nearest first: [count] [material filter] [all = decals too]", NULL )
{
	if( tr.primaryWorld == NULL )
	{
		return;
	}
	const idVec3 origin = tr.primaryView ? tr.primaryView->renderView.vieworg : vec3_origin;
	struct item_t
	{
		const idMaterial*	material;
		idVec3				center;
		idVec3				size;
		float				distance;
	};
	idList<item_t> items;
	const char* filter = args.Argc() > 2 ? args.Argv( 2 ) : NULL;
	const bool all = args.Argc() > 3 && idStr::Icmp( args.Argv( 3 ), "all" ) == 0;	// also those reflections leave out (decals)
	const idRenderWorldLocal* world = tr.primaryWorld;
	auto addModel = [&]( const idRenderModel * model, const idVec3 & offset )
	{
		for( int s = 0; model != NULL && s < model->NumSurfaces(); s++ )
		{
			const modelSurface_t* surf = model->Surface( s );
			if( surf->geometry == NULL || surf->shader == NULL || surf->shader->Coverage() != MC_TRANSLUCENT || ( !all && !R_MaterialInReflections( surf->shader ) ) )
			{
				continue;
			}
			if( filter != NULL && idStr::FindText( surf->shader->GetName(), filter, false ) < 0 )
			{
				continue;
			}
			item_t item;
			item.material = surf->shader;
			item.center = surf->geometry->bounds.GetCenter() + offset;
			item.size = surf->geometry->bounds[1] - surf->geometry->bounds[0];
			item.distance = ( item.center - origin ).Length();
			items.Append( item );
		}
	};
	for( int a = 0; a < world->areaModels.Num(); a++ )
	{
		addModel( world->areaModels[a], vec3_origin );
	}
	// static entity models, placed by their origin (rotation ignored: a rough position to go and look)
	for( int e = 0; e < world->entityDefs.Num(); e++ )
	{
		const idRenderEntityLocal* def = world->entityDefs[e];
		if( def != NULL && def->parms.hModel != NULL && def->parms.hModel->IsDynamicModel() == DM_STATIC )
		{
			addModel( def->parms.hModel, def->parms.origin );
		}
	}
	std::sort( items.Ptr(), items.Ptr() + items.Num(), []( const item_t & x, const item_t & y )
	{
		return x.distance < y.distance;
	} );
	const int count = Min( items.Num(), args.Argc() > 1 ? atoi( args.Argv( 1 ) ) : 20 );
	for( int i = 0; i < count; i++ )
	{
		const item_t& it = items[i];
		common->Printf( "%6.0f  %s  center ( %.0f %.0f %.0f )  size ( %.0f %.0f %.0f )\n", it.distance, it.material->GetName(),
						it.center.x, it.center.y, it.center.z, it.size.x, it.size.y, it.size.z );
	}
	common->Printf( "%d translucent world surfaces\n", items.Num() );
}

void RayTracingScene::BuildBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, ModelBLAS& entry, bool reflections )
{
	// surfaces of either BLAS, with their vertices as they are (idDrawVert) and their 16 bit
	// indices relative to their own first vertex, one BLAS geometry each
	struct SurfaceRange
	{
		const modelSurface_t*	surf;
		bool					shadow;
		size_t					vertexOffset;	// bytes
		size_t					indexOffset;
	};
	idList<SurfaceRange> ranges;
	size_t vertexBytes = 0;
	size_t indexBytes = 0;

	for( int s = 0; s < model->NumSurfaces(); s++ )
	{
		const modelSurface_t* surf = model->Surface( s );
		const srfTriangles_t* tri = surf->geometry;
		if( tri == NULL || tri->verts == NULL || tri->indexes == NULL || tri->numIndexes == 0 )
		{
			continue;
		}

		const bool shadow = R_MaterialInRayTracingScene( surf->shader, false );
		const bool extra = !shadow && reflections && R_MaterialInReflections( surf->shader );
		if( !shadow && !extra )
		{
			continue;
		}

		SurfaceRange range;
		range.surf = surf;
		range.shadow = shadow;
		range.vertexOffset = vertexBytes;
		range.indexOffset = indexBytes;
		ranges.Append( range );

		vertexBytes += tri->numVerts * sizeof( idDrawVert );
		indexBytes += ALIGN( tri->numIndexes * sizeof( triIndex_t ), 4 );
	}

	entry.hasExtra = reflections;
	if( ranges.Num() == 0 )
	{
		return;
	}

	const idStr name = model->Name();

	nvrhi::BufferDesc vertexDesc;
	vertexDesc.byteSize = vertexBytes;
	vertexDesc.debugName = ( "RT vertices " + name ).c_str();
	vertexDesc.isAccelStructBuildInput = true;
	vertexDesc.canHaveRawViews = true;
	vertexDesc.initialState = nvrhi::ResourceStates::CopyDest;
	vertexDesc.keepInitialState = true;		// tracked from CopyDest; made permanently readable once built, below
	entry.vertexBuffer = device->createBuffer( vertexDesc );

	nvrhi::BufferDesc indexDesc = vertexDesc;
	indexDesc.byteSize = indexBytes;
	indexDesc.debugName = ( "RT indices " + name ).c_str();
	entry.indexBuffer = device->createBuffer( indexDesc );

	if( !entry.vertexBuffer || !entry.indexBuffer )
	{
		common->Warning( "RT: could not create the geometry buffers for %s", name.c_str() );
		return;
	}

	idList<byte> vertexData;
	idList<byte> indexData;
	vertexData.SetNum( int( vertexBytes ) );
	indexData.SetNum( int( indexBytes ) );
	memset( indexData.Ptr(), 0, indexBytes );
	for( const SurfaceRange& r : ranges )
	{
		const srfTriangles_t* tri = r.surf->geometry;
		memcpy( vertexData.Ptr() + r.vertexOffset, tri->verts, tri->numVerts * sizeof( idDrawVert ) );
		memcpy( indexData.Ptr() + r.indexOffset, tri->indexes, tri->numIndexes * sizeof( triIndex_t ) );
	}
	commandList->writeBuffer( entry.vertexBuffer, vertexData.Ptr(), vertexBytes );
	commandList->writeBuffer( entry.indexBuffer, indexData.Ptr(), indexBytes );

	const bool tables = InitBindless();
	const uint32_t vertexSlot = tables ? GetBufferSlot( entry.vertexBuffer ) : 0;
	const uint32_t indexSlot = tables ? GetBufferSlot( entry.indexBuffer ) : 0;

	// the shadow BLAS first, then the extra one; each one's table entries are contiguous
	for( int pass = 0; pass < 2; pass++ )
	{
		const bool shadowPass = ( pass == 0 );
		std::vector<nvrhi::rt::GeometryDesc> geometryDescs;
		const uint32_t firstGeometry = uint32_t( geometries.size() );
		int numTriangles = 0;

		for( const SurfaceRange& r : ranges )
		{
			if( r.shadow != shadowPass )
			{
				continue;
			}
			const srfTriangles_t* tri = r.surf->geometry;
			const bool perforated = r.surf->shader->Coverage() == MC_PERFORATED;
			const bool translucent = r.surf->shader->Coverage() == MC_TRANSLUCENT;
			// a noselfshadow caster shadows everything but its own entity: the shadow ray sees it as a
			// candidate and compares instance ids (the other rays take it as solid)
			const bool noSelfShadow = shadowPass && tables && r.surf->shader->TestMaterialFlag( MF_NOSELFSHADOW ) && r_rtShadowsNoSelfShadow.GetBool();

			nvrhi::rt::GeometryDesc geometry;
			geometry.geometryType = nvrhi::rt::GeometryType::Triangles;
			geometry.flags = ( perforated || translucent || noSelfShadow ) ? nvrhi::rt::GeometryFlags::None : nvrhi::rt::GeometryFlags::Opaque;
			auto& triangles = geometry.geometryData.triangles;
			triangles.vertexBuffer = entry.vertexBuffer;
			triangles.vertexOffset = r.vertexOffset;
			triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
			triangles.vertexStride = sizeof( idDrawVert );
			triangles.vertexCount = tri->numVerts;
			triangles.indexBuffer = entry.indexBuffer;
			triangles.indexOffset = r.indexOffset;
			triangles.indexFormat = ( sizeof( triIndex_t ) == 2 ) ? nvrhi::Format::R16_UINT : nvrhi::Format::R32_UINT;
			triangles.indexCount = tri->numIndexes;
			geometryDescs.push_back( geometry );
			numTriangles += tri->numIndexes / 3;

			if( tables )
			{
				RTGeometryGPU g = {};
				g.vertexBuffer = vertexSlot;
				g.vertexOffset = uint32_t( r.vertexOffset );
				g.indexBuffer = indexSlot;
				g.indexOffset = uint32_t( r.indexOffset );
				g.material = GetMaterialIndex( r.surf->shader );
				g.flags = ( perforated ? RT_GEOMETRY_ALPHA_TESTED : 0 ) | ( translucent ? RT_GEOMETRY_TRANSLUCENT : 0 ) | ( noSelfShadow ? RT_GEOMETRY_NO_SELF_SHADOW : 0 );
				geometries.push_back( g );
			}
		}

		if( geometryDescs.empty() )
		{
			continue;
		}

		nvrhi::rt::AccelStructDesc blasDesc;
		blasDesc.isTopLevel = false;
		blasDesc.bottomLevelGeometries = geometryDescs;
		blasDesc.buildFlags = nvrhi::rt::AccelStructBuildFlags::PreferFastTrace;
		blasDesc.debugName = ( ( shadowPass ? "BLAS " : "BLAS extra " ) + name ).c_str();

		nvrhi::rt::AccelStructHandle blas = device->createAccelStruct( blasDesc );
		if( !blas )
		{
			common->Warning( "RT: could not create a BLAS for %s", name.c_str() );
			continue;
		}

		commandList->buildBottomLevelAccelStruct( blas, geometryDescs.data(), geometryDescs.size(), blasDesc.buildFlags );
		blasTriangles += numTriangles;

		if( shadowPass )
		{
			entry.blas = blas;
			entry.firstTableGeometry = firstGeometry;
		}
		else
		{
			entry.extraBlas = blas;
			entry.firstExtraTableGeometry = firstGeometry;
		}
	}

	numStaticGeometries = geometries.size();

	// bindless hit shaders read them without NVRHI tracking their state
	commandList->setPermanentBufferState( entry.vertexBuffer, nvrhi::ResourceStates::ShaderResource );
	commandList->setPermanentBufferState( entry.indexBuffer, nvrhi::ResourceStates::ShaderResource );
}

const RayTracingScene::ModelBLAS* RayTracingScene::GetBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, bool reflections )
{
	const modelSurface_t* first = model->NumSurfaces() > 0 ? model->Surface( 0 ) : NULL;
	const void* firstGeometry = first ? first->geometry : NULL;
	int numIndexes = 0;
	for( int s = 0; s < model->NumSurfaces(); s++ )
	{
		const srfTriangles_t* tri = model->Surface( s )->geometry;
		numIndexes += tri ? tri->numIndexes : 0;
	}

	auto it = blasCache.find( model );
	if( it != blasCache.end() )
	{
		const ModelBLAS& cached = it->second;
		// a model built for the shadows alone is built again with its reflection geometry
		if( cached.numSurfaces == model->NumSurfaces() && cached.firstGeometry == firstGeometry && cached.numIndexes == numIndexes &&
				( cached.hasExtra || !reflections ) )
		{
			return &cached;
		}
		RetireModel( it->second );
		blasCache.erase( it );
	}

	ModelBLAS& entry = blasCache[ model ];
	entry.numSurfaces = model->NumSurfaces();
	entry.firstGeometry = firstGeometry;
	entry.numIndexes = numIndexes;
	BuildBLAS( commandList, model, entry, reflections );
	return &entry;
}

void RayTracingScene::AddModelInstances( const ModelBLAS* entry, const float* m, uint32_t entityId, bool reflections, uint32_t shadowMask )
{
	nvrhi::rt::InstanceDesc instance;

	// idRenderEntity model matrices are column major: world = sum( local[c] * m[c * 4 + r] ) + m[12 + r]
	for( int r = 0; r < 3; r++ )
	{
		instance.transform[ r * 4 + 0 ] = m[ 0 * 4 + r ];
		instance.transform[ r * 4 + 1 ] = m[ 1 * 4 + r ];
		instance.transform[ r * 4 + 2 ] = m[ 2 * 4 + r ];
		instance.transform[ r * 4 + 3 ] = m[ 3 * 4 + r ];
	}
	instance.instanceID = entityId;
	// shadow rays hit both sides: Doom 3 shadows come from either face of closed geometry
	instance.flags = nvrhi::rt::InstanceFlags::TriangleCullDisable;

	if( entry->blas )
	{
		instance.instanceMask = shadowMask;
		instance.instanceContributionToHitGroupIndex = entry->firstTableGeometry;
		instance.bottomLevelAS = entry->blas;
		instances.push_back( instance );
	}

	if( reflections && entry->extraBlas )
	{
		instance.instanceMask = RT_MASK_REFLECTION_ONLY;
		instance.instanceContributionToHitGroupIndex = entry->firstExtraTableGeometry;
		instance.bottomLevelAS = entry->extraBlas;
		instances.push_back( instance );
	}
}

uint32_t RayTracingScene::GetEntityId( const viewEntity_t* space ) const
{
	auto it = entityIds.find( space );
	return it != entityIds.end() ? it->second : 0;
}

/*
================================================================================================

Hit shading tables

================================================================================================
*/

static const uint32_t RT_DESCRIPTOR_START_CAPACITY = 4096;

bool RayTracingScene::InitBindless()
{
	if( descriptorTable )
	{
		return true;
	}
	if( bindlessFailed )
	{
		return false;
	}

	// the ray traced interaction programs are created with renderProgManager's bindless layout, so
	// the table is made for that one; the same description otherwise
	bindlessLayout = renderProgManager.rtBindlessLayout;
	if( !bindlessLayout )
	{
		nvrhi::BindlessLayoutDesc desc;
		desc.visibility = nvrhi::ShaderType::All;
		desc.firstSlot = 0;
		desc.maxCapacity = 1 << 16;
		desc.registerSpaces =
		{
			nvrhi::BindingLayoutItem::Texture_SRV( 1 ),		// Texture2D t_Bindless[] : register( t0, space1 )
			nvrhi::BindingLayoutItem::RawBuffer_SRV( 2 )	// ByteAddressBuffer b_Bindless[] : register( t0, space2 )
		};
		bindlessLayout = device->createBindlessLayout( desc );
	}
	if( bindlessLayout )
	{
		descriptorTable = device->createDescriptorTable( bindlessLayout );
	}
	if( !descriptorTable )
	{
		bindlessFailed = true;
		common->Warning( "RT: could not create the bindless descriptor table" );
		return false;
	}

	descriptorCapacity = RT_DESCRIPTOR_START_CAPACITY;
	device->resizeDescriptorTable( descriptorTable, descriptorCapacity, false );
	nextSlot = 0;

	// slot 0: white, for materials without a usable texture
	GetTextureSlot( globalImages->whiteImage );
	return true;
}

void RayTracingScene::WriteDescriptor( uint32_t slot, const nvrhi::BindingSetItem& item )
{
	if( slot >= descriptorCapacity )
	{
		GrowDescriptorTable( slot );
	}
	device->writeDescriptorTable( descriptorTable, item );
}

// fork: a bigger table is a new one, every slot written again, and the old one retired:
// resizeDescriptorTable would hand the old descriptors back to the heap at once, while command
// lists recorded earlier (this frame's, and frames still in flight) point the shaders at them
void RayTracingScene::GrowDescriptorTable( uint32_t slot )
{
	uint32_t capacity = descriptorCapacity;
	while( capacity <= slot )
	{
		capacity *= 2;
	}

	nvrhi::DescriptorTableHandle table = device->createDescriptorTable( bindlessLayout );
	if( !table )
	{
		common->FatalError( "RT: could not grow the bindless descriptor table" );
	}
	device->resizeDescriptorTable( table, capacity, false );

	Retire( descriptorTable );
	descriptorTable = table;
	descriptorCapacity = capacity;

	for( auto& it : textureSlots )
	{
		nvrhi::ITexture* texture = ( nvrhi::ITexture* )it.first->GetTextureID();
		if( texture == nullptr || texture->getDesc().dimension != nvrhi::TextureDimension::Texture2D )
		{
			texture = ( nvrhi::ITexture* )globalImages->whiteImage->GetTextureID();
		}
		it.second.texture = texture;
		device->writeDescriptorTable( descriptorTable, nvrhi::BindingSetItem::Texture_SRV( it.second.slot, texture ) );
	}
	for( auto& it : bufferSlots )
	{
		device->writeDescriptorTable( descriptorTable, nvrhi::BindingSetItem::RawBuffer_SRV( it.second, it.first ) );
	}
}

uint32_t RayTracingScene::GetTextureSlot( idImage* image )
{
	if( image == NULL )
	{
		return 0;
	}

	auto it = textureSlots.find( image );
	if( it != textureSlots.end() )
	{
		return it->second.slot;
	}

	nvrhi::ITexture* texture = ( nvrhi::ITexture* )image->GetTextureID();
	if( texture == nullptr || texture->getDesc().dimension != nvrhi::TextureDimension::Texture2D )
	{
		// not loaded (yet), a cube map or a render target: white, and asked again next time
		return 0;
	}

	TextureSlot ts;
	ts.slot = nextSlot++;
	ts.texture = texture;
	textureSlots[ image ] = ts;
	WriteDescriptor( ts.slot, nvrhi::BindingSetItem::Texture_SRV( ts.slot, texture ) );
	return ts.slot;
}

uint32_t RayTracingScene::GetBufferSlot( nvrhi::IBuffer* buffer )
{
	auto it = bufferSlots.find( buffer );
	if( it != bufferSlots.end() )
	{
		return it->second;
	}

	uint32_t slot;
	if( !freeSlots.empty() )
	{
		// a retired buffer's, released frames ago
		slot = freeSlots.back();
		freeSlots.pop_back();
	}
	else
	{
		slot = nextSlot++;
	}
	bufferSlots[ buffer ] = slot;
	WriteDescriptor( slot, nvrhi::BindingSetItem::RawBuffer_SRV( slot, buffer ) );
	return slot;
}

// a stage's texture matrix rows, s = S.x * u + S.y * v + S.w, as RB_GetShaderTextureMatrix builds it
static void R_RTStageMatrix( const float* regs, const textureStage_t& texture, float S[4], float T[4] )
{
	if( !texture.hasMatrix )
	{
		S[0] = 1.0f; S[1] = 0.0f; S[2] = 0.0f; S[3] = 0.0f;
		T[0] = 0.0f; T[1] = 1.0f; T[2] = 0.0f; T[3] = 0.0f;
		return;
	}
	float m[16];
	RB_GetShaderTextureMatrix( regs, &texture, m );
	S[0] = m[0]; S[1] = m[4]; S[2] = 0.0f; S[3] = m[12];
	T[0] = m[1]; T[1] = m[5]; T[2] = 0.0f; T[3] = m[13];
}

uint32_t RayTracingScene::GetMaterialIndex( const idMaterial* material )
{
	auto it = materialIndex.find( material );
	if( it != materialIndex.end() )
	{
		return it->second;
	}

	RTMaterialGPU m = {};
	R_RTStageMatrix( NULL, textureStage_t(), m.diffuseS, m.diffuseT );
	R_RTStageMatrix( NULL, textureStage_t(), m.alphaS, m.alphaT );
	R_RTStageMatrix( NULL, textureStage_t(), m.emissiveS, m.emissiveT );
	m.diffuseColor[0] = m.diffuseColor[1] = m.diffuseColor[2] = 0.5f;
	m.diffuseColor[3] = 1.0f;

	if( material != NULL )
	{
		// the registers as an entity with the default shader parms would have them at time 0
		idList<float> registers;
		const float* regs = material->ConstantRegisters();
		if( regs == NULL && material->GetNumRegisters() > 0 )
		{
			float entityParms[ MAX_ENTITY_SHADER_PARMS ] = {};
			float globalParms[ MAX_GLOBAL_SHADER_PARMS ] = {};
			entityParms[0] = entityParms[1] = entityParms[2] = entityParms[3] = 1.0f;
			registers.SetNum( material->GetNumRegisters() );
			material->EvaluateRegisters( registers.Ptr(), entityParms, globalParms, 0.0f, NULL );
			regs = registers.Ptr();
		}

		bool haveDiffuse = false;
		bool haveEmissive = false;
		const bool translucent = material->Coverage() == MC_TRANSLUCENT;
		if( translucent )
		{
			m.flags |= RT_MATERIAL_TRANSLUCENT;
			m.diffuseColor[0] = m.diffuseColor[1] = m.diffuseColor[2] = 0.0f;
		}
		for( int i = 0; regs != NULL && i < material->GetNumStages(); i++ )
		{
			const shaderStage_t* stage = material->GetStage( i );
			idImage* image = stage->texture.image;
			if( !regs[ stage->conditionRegister ] || image == NULL || stage->texture.cinematic != NULL || stage->newStage != NULL )
			{
				continue;
			}

			// glass: an additive environment cubemap stage (often weighted by a mask written to the
			// alpha channel first) is its look; the trace stands the view's radiance probe in for it
			if( translucent && stage->texture.texgen == TG_REFLECT_CUBE && ( stage->drawStateBits & GLS_DSTBLEND_BITS ) == GLS_DSTBLEND_ONE &&
					!( m.flags & RT_MATERIAL_GLASS_ENV ) )
			{
				m.flags |= RT_MATERIAL_GLASS_ENV;
				m.envColor[0] = regs[ stage->color.registers[0] ];
				m.envColor[1] = regs[ stage->color.registers[1] ];
				m.envColor[2] = regs[ stage->color.registers[2] ];
				if( ( stage->drawStateBits & GLS_SRCBLEND_BITS ) != GLS_SRCBLEND_DST_ALPHA )
				{
					m.flags &= ~RT_MATERIAL_GLASS_MASK;	// not weighted by the mask
				}
				continue;
			}

			if( stage->texture.texgen != TG_EXPLICIT )
			{
				continue;
			}

			// a stage that only writes alpha: the glass mask the environment stage is weighted by
			if( ( stage->drawStateBits & GLS_COLORMASK ) == GLS_COLORMASK )
			{
				if( translucent && !( m.flags & ( RT_MATERIAL_ALPHA_TEST | RT_MATERIAL_GLASS_MASK ) ) && !( stage->drawStateBits & GLS_ALPHAMASK ) )
				{
					m.flags |= RT_MATERIAL_GLASS_MASK;
					m.alphaTexture = GetTextureSlot( image );
					R_RTStageMatrix( regs, stage->texture, m.alphaS, m.alphaT );
				}
				continue;
			}

			const float r = regs[ stage->color.registers[0] ];
			const float g = regs[ stage->color.registers[1] ];
			const float b = regs[ stage->color.registers[2] ];
			const float a = regs[ stage->color.registers[3] ];
			const bool ycocg = image->GetOpts().colorFormat == CFM_YCOCG_DXT5;

			if( stage->hasAlphaTest && !( m.flags & RT_MATERIAL_ALPHA_TEST ) )
			{
				m.flags |= RT_MATERIAL_ALPHA_TEST;
				m.alphaTexture = GetTextureSlot( image );
				m.alphaRef = regs[ stage->alphaTestRegister ];
				R_RTStageMatrix( regs, stage->texture, m.alphaS, m.alphaT );
			}

			// translucent: the first filter or alpha blended stage is the layer that tints what lies behind
			const uint64 stageBlend = stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
			const bool filter = stageBlend == ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO ) || stageBlend == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_SRC_COLOR );
			const bool alphaBlend = stageBlend == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA );
			if( translucent && stage->lighting == SL_AMBIENT && ( filter || alphaBlend ) && !haveDiffuse )
			{
				haveDiffuse = true;
				m.flags |= filter ? RT_MATERIAL_FILTER : RT_MATERIAL_BLEND;
				m.diffuseTexture = GetTextureSlot( image );
				m.diffuseColor[0] = r;
				m.diffuseColor[1] = g;
				m.diffuseColor[2] = b;
				m.diffuseColor[3] = a;
				if( ycocg )
				{
					m.flags |= RT_MATERIAL_DIFFUSE_YCOCG;
				}
				R_RTStageMatrix( regs, stage->texture, m.diffuseS, m.diffuseT );
				continue;
			}

			if( stage->lighting == SL_DIFFUSE && !haveDiffuse && !translucent )
			{
				haveDiffuse = true;
				m.diffuseTexture = GetTextureSlot( image );
				m.diffuseColor[0] = r;
				m.diffuseColor[1] = g;
				m.diffuseColor[2] = b;
				m.diffuseColor[3] = a;
				if( ycocg )
				{
					m.flags |= RT_MATERIAL_DIFFUSE_YCOCG;
				}
				R_RTStageMatrix( regs, stage->texture, m.diffuseS, m.diffuseT );
			}
			else if( stage->lighting == SL_AMBIENT && !haveEmissive )
			{
				// light given off: additive stages (lamps, screens, glows) and opaque unlit ones
				const uint64 blend = stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
				const bool additive = blend == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) || blend == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE );
				const bool opaque = ( blend == 0 || blend == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO ) ) && !translucent;
				if( ( additive || opaque ) && ( r > 0.0f || g > 0.0f || b > 0.0f ) )
				{
					haveEmissive = true;
					m.flags |= RT_MATERIAL_EMISSIVE;
					m.emissiveTexture = GetTextureSlot( image );
					m.emissiveColor[0] = r;
					m.emissiveColor[1] = g;
					m.emissiveColor[2] = b;
					m.emissiveColor[3] = a;
					if( ycocg )
					{
						m.flags |= RT_MATERIAL_EMISSIVE_YCOCG;
					}
					R_RTStageMatrix( regs, stage->texture, m.emissiveS, m.emissiveT );
				}
			}
		}

		// unlit surfaces with no diffuse stage show only what they give off
		if( !haveDiffuse && haveEmissive && !translucent )
		{
			m.diffuseColor[0] = m.diffuseColor[1] = m.diffuseColor[2] = 0.0f;
		}

		if( material->GetCullType() == CT_TWO_SIDED )
		{
			m.flags |= RT_MATERIAL_TWO_SIDED;
		}
	}

	const uint32_t index = uint32_t( materials.size() );
	materials.push_back( m );
	materialIndex[ material ] = index;
	return index;
}

void RayTracingScene::UploadHitTables( nvrhi::ICommandList* commandList )
{
	hitTablesValid = false;
	if( !descriptorTable || geometries.empty() || materials.empty() )
	{
		return;
	}

	// images reloaded since their slot was written (vid_restart, reloadImages) get their new texture
	for( auto& it : textureSlots )
	{
		nvrhi::ITexture* texture = ( nvrhi::ITexture* )it.first->GetTextureID();
		if( texture != it.second.texture )
		{
			if( texture == nullptr || texture->getDesc().dimension != nvrhi::TextureDimension::Texture2D )
			{
				texture = ( nvrhi::ITexture* )globalImages->whiteImage->GetTextureID();
			}
			it.second.texture = texture;
			WriteDescriptor( it.second.slot, nvrhi::BindingSetItem::Texture_SRV( it.second.slot, texture ) );
		}
	}

	const size_t geometryBytes = geometries.size() * sizeof( RTGeometryGPU );
	if( !geometryTable || geometryTable->getDesc().byteSize < geometryBytes )
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = ALIGN( geometryBytes + geometryBytes / 2, 65536 );
		desc.structStride = sizeof( RTGeometryGPU );
		desc.debugName = "RT geometry table";
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		geometryTable = device->createBuffer( desc );
	}

	const size_t materialBytes = materials.size() * sizeof( RTMaterialGPU );
	if( !materialTable || materialTable->getDesc().byteSize < materialBytes )
	{
		nvrhi::BufferDesc desc;
		desc.byteSize = ALIGN( materialBytes + materialBytes / 2, 65536 );
		desc.structStride = sizeof( RTMaterialGPU );
		desc.debugName = "RT material table";
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		materialTable = device->createBuffer( desc );
		uploadedMaterials = 0;
	}

	if( !geometryTable || !materialTable )
	{
		return;
	}

	// the static part only changes when a model is built, but the skinned part every view
	commandList->writeBuffer( geometryTable, geometries.data(), geometryBytes );
	if( uploadedMaterials != materials.size() )
	{
		commandList->writeBuffer( materialTable, materials.data(), materialBytes );
		uploadedMaterials = materials.size();
	}

	hitTablesValid = true;
}

bool RayTracingScene::Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, bool reflections )
{
	numInstances = 0;
	numReflectionOnlyEntities = 0;
	hitTablesValid = false;
	if( !supported )
	{
		return false;
	}

	BeginRetireFrame( tr.frameCount );

	// r_rtDebugChurn: every N frames let go of every cached BLAS, as a stress test of their release
	// while frames are in flight; negative frees them at once, as the scene did before (GPU faults)
	const int churn = r_rtDebugChurn.GetInteger();
	if( churn != 0 && tr.frameCount != churnFrame && ( tr.frameCount % abs( churn ) ) == 0 )
	{
		churnFrame = tr.frameCount;
		if( churn > 0 )
		{
			for( auto& it : blasCache )
			{
				RetireModel( it.second );
			}
			for( auto& it : skinnedBLAS )
			{
				Retire( it.second.blas );
			}
		}
		blasCache.clear();
		skinnedBLAS.clear();
		geometries.clear();
		numStaticGeometries = 0;
	}

	// the hit tables also serve the shadow rays, to alpha test grates and fences
	const bool tables = InitBindless();
	reflections = reflections && tables;
	reflectionScene = reflections;

	// alpha tested casters switched on or off, or the rules for noShadows and noselfshadow surfaces
	// changed: every static BLAS is built again
	const bool alphaTested = tables && r_rtShadowsAlphaTested.GetBool();
	const int staticRules = ( alphaTested ? 1 : 0 ) | ( r_forceShadowMapsOnAlphaTestedSurfaces.GetBool() ? 2 : 0 ) | ( r_rtShadowsNoSelfShadow.GetBool() ? 4 : 0 );
	if( staticRules != rtStaticRules )
	{
		Clear();
		rtAlphaTestedShadows = alphaTested;
		rtStaticRules = staticRules;
	}

	instances.clear();

	// the skinned table entries of the last view go; the static ones stay
	geometries.resize( numStaticGeometries );

	// every entity gets an id (1..), stored in its instances' InstanceID and handed to the
	// interaction shader per surface, so a noselfshadow caster can skip its own entity
	entityIds.clear();
	uint32_t nextEntityId = 1;
	for( const viewEntity_t* vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next )
	{
		entityIds[ vEntity ] = nextEntityId++;
	}

	std::unordered_map<const idRenderModel*, bool> instanced;
	for( const viewEntity_t* vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next )
	{
		if( vEntity->rtShadowModel == NULL )
		{
			continue;
		}

		const ModelBLAS* entry = GetBLAS( commandList, vEntity->rtShadowModel, reflections );
		if( entry == NULL )
		{
			continue;
		}

		AddModelInstances( entry, vEntity->modelMatrix, GetEntityId( vEntity ), reflections, RT_MASK_SHADOW );
		instanced[ vEntity->rtShadowModel ] = true;
	}

	// entities that cast no shadow (noshadows and the like) are still seen by reflection and
	// ambient occlusion rays: all their geometry goes in with the mask shadow rays skip
	if( reflections )
	{
		for( const viewEntity_t* vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next )
		{
			if( vEntity->rtReflectionModel == NULL )
			{
				continue;
			}

			const ModelBLAS* entry = GetBLAS( commandList, vEntity->rtReflectionModel, true );
			if( entry != NULL )
			{
				AddModelInstances( entry, vEntity->modelMatrix, GetEntityId( vEntity ), true, RT_MASK_REFLECTION_ONLY );
				numReflectionOnlyEntities++;
			}
		}
	}

	// reflections see the world areas out of view too; they stay out of the shadow rays, which
	// keep tracing only what this view's lights touch
	if( reflections )
	{
		static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		for( int i = 0; i < viewDef->numRTAreaModels; i++ )
		{
			const idRenderModel* model = viewDef->rtAreaModels[ i ];
			if( model == NULL || instanced.find( model ) != instanced.end() )
			{
				continue;
			}
			const ModelBLAS* entry = GetBLAS( commandList, model, true );
			if( entry != NULL )
			{
				AddModelInstances( entry, identity, 0, true, RT_MASK_REFLECTION_ONLY );
			}
		}
	}

	// and the rigid entities near the view that are not view entities (a door behind the camera)
	if( reflections )
	{
		for( int i = 0; i < viewDef->numRTExtraEntities; i++ )
		{
			const rtExtraEntity_t& extra = viewDef->rtExtraEntities[ i ];
			const ModelBLAS* entry = GetBLAS( commandList, extra.model, true );
			if( entry != NULL )
			{
				AddModelInstances( entry, extra.modelMatrix, 0, true, RT_MASK_REFLECTION_ONLY );
				numReflectionOnlyEntities++;
			}
		}
	}

	AddSkinnedInstances( commandList, viewDef, reflections );

	if( instances.empty() )
	{
		return false;
	}

	if( !tlas || tlasCapacity < instances.size() )
	{
		tlasCapacity = Max<size_t>( 1024, instances.size() * 2 );

		nvrhi::rt::AccelStructDesc tlasDesc;
		tlasDesc.isTopLevel = true;
		tlasDesc.topLevelMaxInstances = tlasCapacity;
		tlasDesc.debugName = "RT TLAS";
		Retire( tlas );
		tlas = device->createAccelStruct( tlasDesc );
		if( !tlas )
		{
			common->Warning( "RT shadows: could not create the TLAS" );
			supported = false;
			status = "TLAS creation failed";
			return false;
		}
	}

	commandList->buildTopLevelAccelStruct( tlas, instances.data(), instances.size() );
	numInstances = int( instances.size() );

	if( tables )
	{
		UploadHitTables( commandList );
		if( !hitTablesValid )
		{
			return false;	// the shadow shaders read the tables; without them the shadow maps take every caster
		}
	}
	return true;
}
