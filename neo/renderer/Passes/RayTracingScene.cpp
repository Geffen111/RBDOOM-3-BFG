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

bool R_MaterialInRayTracingScene( const idMaterial* material )
{
	// opaque surfaces only: perforated ones need an alpha test the BLAS does not do yet, and
	// noselfshadow ones would shadow themselves
	return material != NULL && material->Coverage() == MC_OPAQUE && material->SurfaceCastsShadow() &&
		   !material->TestMaterialFlag( MF_NOSELFSHADOW );
}

bool R_SurfaceInRayTracingScene( const drawSurf_t* surf )
{
	return surf->space != NULL && surf->space->rtShadowModel != NULL && !surf->jointCache && R_MaterialInRayTracingScene( surf->material );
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
	if( device && !blasCache.empty() )
	{
		device->waitForIdle();
	}
	blasCache.clear();
	blasTriangles = 0;
	numInstances = 0;
}

void RayTracingScene::BuildBLAS( nvrhi::ICommandList* commandList, const idRenderModel* model, ModelBLAS& entry )
{
	idList<idVec3> positions;
	idList<uint32> indexes;

	for( int s = 0; s < model->NumSurfaces(); s++ )
	{
		const modelSurface_t* surf = model->Surface( s );
		const srfTriangles_t* tri = surf->geometry;
		if( tri == NULL || tri->verts == NULL || tri->indexes == NULL || tri->numIndexes == 0 || !R_MaterialInRayTracingScene( surf->shader ) )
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

bool RayTracingScene::Update( nvrhi::ICommandList* commandList, const viewDef_t* viewDef )
{
	numInstances = 0;
	if( !supported )
	{
		return false;
	}

	instances.clear();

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
		instance.instanceID = uint32_t( instances.size() );
		instance.instanceMask = 1;
		// shadow rays hit both sides: Doom 3 shadows come from either face of closed geometry
		instance.flags = nvrhi::rt::InstanceFlags::TriangleCullDisable;
		instance.bottomLevelAS = entry->blas;
		instances.push_back( instance );
	}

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
