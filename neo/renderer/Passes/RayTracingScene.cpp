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

bool R_MaterialInRayTracingScene( const idMaterial* material, bool skinned )
{
	if( material == NULL || !material->SurfaceCastsShadow() )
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

	// static models: opaque only. Perforated surfaces such as grates need a real alpha test,
	// and the static BLAS does not mark noselfshadow surfaces yet.
	return material->Coverage() == MC_OPAQUE && !material->TestMaterialFlag( MF_NOSELFSHADOW );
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
	if( device && ( !blasCache.empty() || !skinnedBLAS.empty() ) )
	{
		device->waitForIdle();
	}
	blasCache.clear();
	blasTriangles = 0;
	numInstances = 0;
	skinnedBLAS.clear();
	skinningSets.clear();
	numSkinned = 0;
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

void RayTracingScene::AddSkinnedInstances( nvrhi::ICommandList* commandList, const viewDef_t* viewDef )
{
	numSkinned = 0;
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

	// group each entity's surfaces together, they share one BLAS
	std::stable_sort( surfs.Ptr(), surfs.Ptr() + surfs.Num(), []( const SkinnedSurf & a, const SkinnedSurf & b )
	{
		return a.surf->space < b.surf->space;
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
		instance.instanceMask = 1;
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
			it = skinnedBLAS.erase( it );
		}
		else
		{
			++it;
		}
	}
}

void RayTracingScene::BuildBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, ModelBLAS& entry )
{
	idList<idVec3> positions;
	idList<uint32> indexes;

	for( int s = 0; s < model->NumSurfaces(); s++ )
	{
		const modelSurface_t* surf = model->Surface( s );
		const srfTriangles_t* tri = surf->geometry;
		if( tri == NULL || tri->verts == NULL || tri->indexes == NULL || tri->numIndexes == 0 || !R_MaterialInRayTracingScene( surf->shader, false ) )
		{
			continue;
		}

		const uint32 base = positions.Num();
		positions.AssureSize( base + tri->numVerts );
		for( int v = 0; v < tri->numVerts; v++ )
		{
			positions[ base + v ] = tri->verts[ v ].xyz;
		}

		const int firstIndex = indexes.Num();
		indexes.AssureSize( firstIndex + tri->numIndexes );
		for( int i = 0; i < tri->numIndexes; i++ )
		{
			indexes[ firstIndex + i ] = base + tri->indexes[ i ];
		}
	}

	if( indexes.Num() == 0 )
	{
		return;
	}

	const idStr name = model->Name();

	nvrhi::BufferDesc vertexDesc;
	vertexDesc.byteSize = positions.Num() * sizeof( idVec3 );
	vertexDesc.debugName = ( "RT vertices " + name ).c_str();
	vertexDesc.isAccelStructBuildInput = true;
	vertexDesc.initialState = nvrhi::ResourceStates::CopyDest;
	vertexDesc.keepInitialState = true;
	entry.vertexBuffer = device->createBuffer( vertexDesc );

	nvrhi::BufferDesc indexDesc = vertexDesc;
	indexDesc.byteSize = indexes.Num() * sizeof( uint32 );
	indexDesc.debugName = ( "RT indices " + name ).c_str();
	entry.indexBuffer = device->createBuffer( indexDesc );

	commandList->writeBuffer( entry.vertexBuffer, positions.Ptr(), vertexDesc.byteSize );
	commandList->writeBuffer( entry.indexBuffer, indexes.Ptr(), indexDesc.byteSize );

	nvrhi::rt::GeometryDesc geometry;
	geometry.geometryType = nvrhi::rt::GeometryType::Triangles;
	geometry.flags = nvrhi::rt::GeometryFlags::Opaque;
	auto& triangles = geometry.geometryData.triangles;
	triangles.vertexBuffer = entry.vertexBuffer;
	triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
	triangles.vertexStride = sizeof( idVec3 );
	triangles.vertexCount = positions.Num();
	triangles.indexBuffer = entry.indexBuffer;
	triangles.indexFormat = nvrhi::Format::R32_UINT;
	triangles.indexCount = indexes.Num();

	nvrhi::rt::AccelStructDesc blasDesc;
	blasDesc.isTopLevel = false;
	blasDesc.bottomLevelGeometries = { geometry };
	blasDesc.buildFlags = nvrhi::rt::AccelStructBuildFlags::PreferFastTrace;
	blasDesc.debugName = ( "BLAS " + name ).c_str();

	entry.blas = device->createAccelStruct( blasDesc );
	if( !entry.blas )
	{
		common->Warning( "RT shadows: could not create a BLAS for %s", name.c_str() );
		return;
	}

	commandList->buildBottomLevelAccelStruct( entry.blas, blasDesc.bottomLevelGeometries.data(), blasDesc.bottomLevelGeometries.size(), blasDesc.buildFlags );
	blasTriangles += indexes.Num() / 3;
}

const RayTracingScene::ModelBLAS* RayTracingScene::GetBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model )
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
		if( cached.numSurfaces == model->NumSurfaces() && cached.firstGeometry == firstGeometry && cached.numIndexes == numIndexes )
		{
			return &cached;
		}
		blasCache.erase( it );
	}

	ModelBLAS& entry = blasCache[ model ];
	entry.numSurfaces = model->NumSurfaces();
	entry.firstGeometry = firstGeometry;
	entry.numIndexes = numIndexes;
	BuildBLAS( commandList, model, entry );
	return &entry;
}

uint32_t RayTracingScene::GetEntityId( const viewEntity_t* space ) const
{
	auto it = entityIds.find( space );
	return it != entityIds.end() ? it->second : 0;
}

bool RayTracingScene::Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef )
{
	numInstances = 0;
	if( !supported )
	{
		return false;
	}

	instances.clear();

	// every entity gets an id (1..), stored in its instances' InstanceID and handed to the
	// interaction shader per surface, so a noselfshadow caster can skip its own entity
	entityIds.clear();
	uint32_t nextEntityId = 1;
	for( const viewEntity_t* vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next )
	{
		entityIds[ vEntity ] = nextEntityId++;
	}

	for( const viewEntity_t* vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next )
	{
		if( vEntity->rtShadowModel == NULL )
		{
			continue;
		}

		const ModelBLAS* entry = GetBLAS( commandList, vEntity->rtShadowModel );
		if( entry == NULL || !entry->blas )
		{
			continue;
		}

		// idRenderEntity model matrices are column major: world = sum( local[c] * m[c * 4 + r] ) + m[12 + r]
		nvrhi::rt::InstanceDesc instance;
		const float* m = vEntity->modelMatrix;
		for( int r = 0; r < 3; r++ )
		{
			instance.transform[ r * 4 + 0 ] = m[ 0 * 4 + r ];
			instance.transform[ r * 4 + 1 ] = m[ 1 * 4 + r ];
			instance.transform[ r * 4 + 2 ] = m[ 2 * 4 + r ];
			instance.transform[ r * 4 + 3 ] = m[ 3 * 4 + r ];
		}
		instance.instanceID = GetEntityId( vEntity );
		instance.instanceMask = 1;
		// shadow rays hit both sides: Doom 3 shadows come from either face of closed geometry
		instance.flags = nvrhi::rt::InstanceFlags::TriangleCullDisable;
		instance.bottomLevelAS = entry->blas;
		instances.push_back( instance );
	}

	AddSkinnedInstances( commandList, viewDef );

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
		tlasDesc.debugName = "RT shadow TLAS";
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
	return true;
}
