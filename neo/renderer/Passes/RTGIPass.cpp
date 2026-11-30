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

#include <algorithm>

#include "renderer/RenderCommon.h"
#include "renderer/BindingCache.h"
#include "CommonPasses.h"
#include "RayTracingScene.h"
#include "RTReflectionsPass.h"
#include "RTGIPass.h"

idCVar r_rtgi( "r_rtgi", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NEW, "ray traced light grid: the probes the ambient light comes from are traced at run time, so bounced light follows lights, doors and glowing surfaces that change (DX12, DXR 1.1 GPU)" );
idCVar r_rtgiProbesPerFrame( "r_rtgiProbesPerFrame", "256", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NEW, "light grid probes traced each frame, shared out over the areas in view, nearest first", 16, 4096 );
idCVar r_rtgiRays( "r_rtgiRays", "64", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NEW, "rays per light grid probe update", 16, 256 );
idCVar r_rtgiHysteresis( "r_rtgiHysteresis", "0.85", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "how much of a probe's old irradiance each update keeps; higher is steadier but slower to follow changes", 0.0f, 0.99f );
idCVar r_rtgiBounce( "r_rtgiBounce", "1", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "how much of the grid's own light a ray hit passes on, for light that bounces more than once; 0 = one bounce", 0.0f, 1.0f );
idCVar r_rtgiIntensity( "r_rtgiIntensity", "1", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "scales the traced irradiance", 0.0f, 4.0f );
idCVar r_rtgiDistance( "r_rtgiDistance", "2048", CVAR_RENDERER | CVAR_FLOAT | CVAR_NEW, "how far a light grid probe's rays look, in game units", 64.0f, 16384.0f );
idCVar r_rtgiDebug( "r_rtgiDebug", "0", CVAR_RENDERER | CVAR_INTEGER | CVAR_NEW, "1 = the traced probes show what their rays found (red = backs of surfaces, green = hits, blue = misses), 2 = their new irradiance alone, not blended", 0, 2 );
idCVar r_rtgiShadows( "r_rtgiShadows", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NEW, "trace shadow rays from the probes' ray hits to the lights" );

static const int GI_PROBE_SIZE = 16;		// LIGHTGRID_IRRADIANCE_SIZE: the tile, with its border
static const int GI_MAX_RAYS = 256;			// gi_integrate.cs.hlsl

void RTGIPass::Init( nvrhi::IDevice* _device, CommonRenderPasses* _commonPasses, BindingCache* _bindingCache )
{
	device = _device;
	commonPasses = _commonPasses;
	bindingCache = _bindingCache;

	nvrhi::BufferDesc desc;
	desc.byteSize = sizeof( RTGIConstants );
	desc.debugName = "RTGIConstants";
	desc.isConstantBuffer = true;
	desc.isVolatile = true;
	desc.maxVersions = 1024;	// one write per area and step, and per light stage
	constantBuffer = device->createBuffer( desc );
}

bool RTGIPass::CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindless )
{
	idList<shaderMacro_t> macros;
	int shaderIdx = renderProgManager.FindShader( name, SHADER_STAGE_COMPUTE, "", macros, true, LAYOUT_DRAW_VERT );
	cs.shader = renderProgManager.GetShader( shaderIdx );
	if( !cs.shader )
	{
		common->Warning( "RT light grid: no compute shader %s", name );
		return false;
	}

	cs.bindingLayout = device->createBindingLayout( layoutDesc );

	nvrhi::ComputePipelineDesc pipelineDesc;
	pipelineDesc.bindingLayouts = { cs.bindingLayout };
	if( bindless )
	{
		pipelineDesc.bindingLayouts.push_back( bindless );
	}
	pipelineDesc.CS = cs.shader;
	cs.pipeline = device->createComputePipeline( pipelineDesc );
	if( !cs.pipeline )
	{
		common->Warning( "RT light grid: could not create the pipeline for %s", name );
	}
	return cs.pipeline != nullptr;
}

bool RTGIPass::InitPipelines( nvrhi::IBindingLayout* bindless )
{
	if( trace.pipeline && pipelineBindless == bindless )
	{
		return true;
	}
	if( pipelinesFailed )
	{
		return false;
	}

	nvrhi::BindingLayoutDesc copyLayout;
	copyLayout.visibility = nvrhi::ShaderType::Compute;
	copyLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc traceLayout;
	traceLayout.visibility = nvrhi::ShaderType::Compute;
	traceLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::RayTracingAccelStruct( 2 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 3 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 4 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Sampler( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 2 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 3 )
	};

	nvrhi::BindingLayoutDesc lightLayout;
	lightLayout.visibility = nvrhi::ShaderType::Compute;
	lightLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 3 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 4 ),
		nvrhi::BindingLayoutItem::RayTracingAccelStruct( 5 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 6 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 7 ),
		nvrhi::BindingLayoutItem::Sampler( 0 ),
		nvrhi::BindingLayoutItem::Sampler( 1 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	nvrhi::BindingLayoutDesc integrateLayout;
	integrateLayout.visibility = nvrhi::ShaderType::Compute;
	integrateLayout.bindings =
	{
		nvrhi::BindingLayoutItem::VolatileConstantBuffer( 0 ),
		nvrhi::BindingLayoutItem::StructuredBuffer_SRV( 0 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 1 ),
		nvrhi::BindingLayoutItem::Texture_SRV( 2 ),
		nvrhi::BindingLayoutItem::Texture_UAV( 0 )
	};

	if( !CreateShader( trace, "builtin/rt/gi_trace", traceLayout, bindless ) ||
			!CreateShader( light, "builtin/rt/gi_light", lightLayout, bindless ) ||
			( !copy.pipeline && !CreateShader( copy, "builtin/rt/gi_copy", copyLayout, nullptr ) ) ||
			( !integrate.pipeline && !CreateShader( integrate, "builtin/rt/gi_integrate", integrateLayout, nullptr ) ) )
	{
		pipelinesFailed = true;
		return false;
	}

	pipelineBindless = bindless;
	return true;
}

void RTGIPass::CreateTargets( int rays, int jobs )
{
	if( hitPosition && targetRays >= rays && targetJobs >= jobs )
	{
		return;
	}
	targetRays = Max( rays, targetRays );
	targetJobs = Max( jobs, targetJobs );

	nvrhi::TextureDesc desc;
	desc.width = targetRays;
	desc.height = targetJobs;
	desc.isUAV = true;
	desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
	desc.keepInitialState = true;

	desc.format = nvrhi::Format::RGBA32_FLOAT;
	desc.debugName = "RTGIHitPosition";
	hitPosition = device->createTexture( desc );

	desc.format = nvrhi::Format::RGBA16_FLOAT;
	desc.debugName = "RTGIHitNormal";
	hitNormal = device->createTexture( desc );
	desc.debugName = "RTGIHitAlbedo";
	hitAlbedo = device->createTexture( desc );
	desc.debugName = "RTGIRadiance";
	radiance = device->createTexture( desc );
}

void RTGIPass::SetGrid( const LightGrid* grid )
{
	const idVec2i res = grid->giImage->GetUploadResolution();
	constants.gridOrigin = idVec4( grid->lightGridOrigin.x, grid->lightGridOrigin.y, grid->lightGridOrigin.z, r_rtgiBounce.GetFloat() > 0.0f ? 1.0f : 0.0f );
	constants.gridSize = idVec4( grid->lightGridSize.x, grid->lightGridSize.y, grid->lightGridSize.z, float( r_rtgiDebug.GetInteger() ) );
	constants.gridBounds = idVec4( float( grid->lightGridBounds[0] ), float( grid->lightGridBounds[1] ), float( grid->lightGridBounds[2] ), 0.0f );
	constants.atlasSize = idVec4( float( res.x ), float( res.y ), 1.0f / res.x, 1.0f / res.y );
}

// an area's runtime atlas: RGBA16F with unordered access, as large as the baked atlas, which
// PrepareArea sets; a reload (vid_restart) makes it again at the size it had
static void R_RTGIAtlasImage( idImage* image, nvrhi::ICommandList* commandList )
{
	const idVec2i res = image->GetUploadResolution();
	image->GenerateImage( NULL, Max( res.x, 16 ), Max( res.y, 16 ), TF_LINEAR, TR_CLAMP, TD_RGBA16F, commandList, false, true );
}

// the area's runtime atlas, made and filled with the baked one the first time it is traced
bool RTGIPass::PrepareArea( nvrhi::ICommandList* commandList, const LightGrid* grid )
{
	idImage* baked = grid->GetIrradianceImage();
	if( baked == NULL || baked->GetTextureHandle() == nullptr )
	{
		return false;
	}
	const idVec2i res = baked->GetUploadResolution();
	const int expectedWidth = grid->lightGridBounds[0] * grid->lightGridBounds[2] * GI_PROBE_SIZE;
	const int expectedHeight = grid->lightGridBounds[1] * GI_PROBE_SIZE;
	if( res.x != expectedWidth || res.y != expectedHeight || grid->imageSingleProbeSize != GI_PROBE_SIZE )
	{
		return false;	// not the atlas layout the shaders read
	}

	// a generated image, so the image manager never tries to load it from a file
	if( grid->giImage == NULL )
	{
		grid->giImage = globalImages->ImageFromFunction( va( "_rtgiArea%i", grid->area ), R_RTGIAtlasImage );
		grid->giReady = false;
	}
	if( grid->giImage->GetTextureHandle() == nullptr || grid->giImage->GetUploadResolution().x != res.x || grid->giImage->GetUploadResolution().y != res.y )
	{
		grid->giImage->GenerateImage( NULL, res.x, res.y, TF_LINEAR, TR_CLAMP, TD_RGBA16F, nullptr, false, true );
		grid->giReady = false;
		if( grid->giImage->GetTextureHandle() == nullptr )
		{
			return false;
		}
	}
	if( grid->giReady )
	{
		return true;
	}

	SetGrid( grid );
	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, baked->GetTextureHandle() ),
		nvrhi::BindingSetItem::Texture_UAV( 0, grid->giImage->GetTextureHandle() )
	};

	nvrhi::ComputeState state;
	state.pipeline = copy.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, copy.bindingLayout ) };
	commandList->setComputeState( state );
	commandList->dispatch( ( res.x + 7 ) / 8, ( res.y + 7 ) / 8, 1 );

	grid->giReady = true;
	grid->giCursor = 0;
	return true;
}

bool RTGIPass::Trace( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, RayTracingScene* _scene, uint32_t frame )
{
	traced = false;
	numJobs = 0;
	numLights = 0;
	areas.clear();

	scene = _scene;
	if( scene == nullptr || !scene->HasHitTables() || scene->GetTLAS() == nullptr || !InitPipelines( scene->GetBindlessLayout() ) )
	{
		return false;
	}

	// the light grids the view's surfaces sample, nearest first
	struct candidate_t
	{
		const LightGrid*	grid;
		float				distance;
	};
	std::vector<candidate_t> candidates;
	const idVec3& viewOrigin = viewDef->renderView.vieworg;
	for( int i = 0; i < viewDef->numDrawSurfs; i++ )
	{
		const portalArea_s* area = viewDef->drawSurfs[i]->area;
		if( area == NULL || area->lightGrid.lightGridPoints.Num() == 0 )
		{
			continue;
		}
		const LightGrid* grid = &area->lightGrid;
		bool known = false;
		for( const candidate_t& c : candidates )
		{
			if( c.grid == grid )
			{
				known = true;
				break;
			}
		}
		if( known )
		{
			continue;
		}

		idBounds bounds( grid->lightGridOrigin );
		bounds.AddPoint( grid->lightGridOrigin + idVec3( grid->lightGridSize.x * ( grid->lightGridBounds[0] - 1 ),
						 grid->lightGridSize.y * ( grid->lightGridBounds[1] - 1 ), grid->lightGridSize.z * ( grid->lightGridBounds[2] - 1 ) ) );
		float distanceSqr = 0.0f;
		for( int axis = 0; axis < 3; axis++ )
		{
			const float outside = Max( Max( bounds[0][axis] - viewOrigin[axis], viewOrigin[axis] - bounds[1][axis] ), 0.0f );
			distanceSqr += outside * outside;
		}
		candidate_t c;
		c.grid = grid;
		c.distance = distanceSqr;
		candidates.push_back( c );
	}
	if( candidates.empty() )
	{
		return false;
	}
	std::sort( candidates.begin(), candidates.end(), []( const candidate_t & a, const candidate_t & b )
	{
		return a.distance < b.distance;
	} );

	numRays = Min( r_rtgiRays.GetInteger(), GI_MAX_RAYS );
	const int budget = r_rtgiProbesPerFrame.GetInteger();
	const int share = Max( budget / int( candidates.size() ), 16 );

	// probes round robin within each area, an equal share each and the rest to the nearest
	idList<RTGIProbeJob> jobs;
	jobs.SetGranularity( 256 );
	for( const candidate_t& c : candidates )
	{
		if( jobs.Num() >= budget )
		{
			break;
		}
		const LightGrid* grid = c.grid;
		if( !PrepareArea( commandList, grid ) )
		{
			continue;
		}

		if( !grid->giProbesBuilt )
		{
			grid->giProbes.Clear();
			for( int p = 0; p < grid->lightGridPoints.Num(); p++ )
			{
				if( grid->lightGridPoints[p].valid )
				{
					grid->giProbes.Append( p );
				}
			}
			grid->giProbesBuilt = true;
		}
		const int numProbes = grid->giProbes.Num();
		if( numProbes == 0 )
		{
			continue;
		}

		const int count = Min( Min( share, numProbes ), budget - jobs.Num() );
		AreaUpdate update;
		update.grid = grid;
		update.firstJob = jobs.Num();
		update.numJobs = count;

		for( int k = 0; k < count; k++ )
		{
			const int probeIndex = grid->giProbes[ ( grid->giCursor + k ) % numProbes ];
			const int bx = grid->lightGridBounds[0];
			const int by = grid->lightGridBounds[1];
			const int gx = probeIndex % bx;
			const int gy = ( probeIndex / bx ) % by;
			const int gz = probeIndex / ( bx * by );

			RTGIProbeJob job;
			const idVec3& origin = grid->lightGridPoints[ probeIndex ].origin;
			job.position = idVec4( origin.x, origin.y, origin.z, 1.0f );
			job.tile[0] = uint32_t( ( gx + gz * bx ) * GI_PROBE_SIZE );
			job.tile[1] = uint32_t( gy * GI_PROBE_SIZE );
			job.tile[2] = 0;
			job.tile[3] = 0;
			jobs.Append( job );
		}
		grid->giCursor = ( grid->giCursor + count ) % numProbes;
		areas.push_back( update );
	}

	numJobs = jobs.Num();
	if( numJobs == 0 )
	{
		return false;
	}

	if( !jobBuffer || jobCapacity < numJobs )
	{
		jobCapacity = Max( numJobs, Max( budget, 256 ) );
		nvrhi::BufferDesc desc;
		desc.byteSize = jobCapacity * sizeof( RTGIProbeJob );
		desc.structStride = sizeof( RTGIProbeJob );
		desc.debugName = "RTGIProbeJobs";
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		jobBuffer = device->createBuffer( desc );
	}
	commandList->writeBuffer( jobBuffer, jobs.Ptr(), numJobs * sizeof( RTGIProbeJob ) );

	CreateTargets( numRays, numJobs );

	// a new random turn of the ray pattern each frame
	idRandom random( int( frame * 2654435761u ) );
	idVec3 axis( random.CRandomFloat(), random.CRandomFloat(), random.CRandomFloat() );
	if( axis.Normalize() < 1e-4f )
	{
		axis.Set( 0.0f, 0.0f, 1.0f );
	}
	const idMat3 rotation = idRotation( vec3_origin, axis, random.RandomFloat() * 360.0f ).ToMat3();

	constants.params = idVec4( float( frame & 0xFFFFFF ), float( numRays ), r_rtgiDistance.GetFloat(), r_rtgiBounce.GetFloat() );
	constants.rotation0 = idVec4( rotation[0].x, rotation[0].y, rotation[0].z, 0.0f );
	constants.rotation1 = idVec4( rotation[1].x, rotation[1].y, rotation[1].z, 0.0f );
	constants.rotation2 = idVec4( rotation[2].x, rotation[2].y, rotation[2].z, 0.0f );

	// the skinned surfaces' vertex cache buffers, which the descriptor table reads untracked
	for( nvrhi::IBuffer* buffer : scene->GetSkinnedHitBuffers() )
	{
		commandList->setBufferState( buffer, nvrhi::ResourceStates::ShaderResource );
	}

	for( const AreaUpdate& update : areas )
	{
		SetGrid( update.grid );
		constants.jobs = idVec4( float( update.firstJob ), float( update.numJobs ), r_rtgiHysteresis.GetFloat(), r_rtgiIntensity.GetFloat() );
		commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 0, jobBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 1, update.grid->giImage->GetTextureHandle() ),
			nvrhi::BindingSetItem::RayTracingAccelStruct( 2, scene->GetTLAS() ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 3, scene->GetGeometryTable() ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 4, scene->GetMaterialTable() ),
			nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearWrapSampler ),
			nvrhi::BindingSetItem::Sampler( 1, commonPasses->m_LinearClampSampler ),
			nvrhi::BindingSetItem::Texture_UAV( 0, hitPosition ),
			nvrhi::BindingSetItem::Texture_UAV( 1, hitNormal ),
			nvrhi::BindingSetItem::Texture_UAV( 2, hitAlbedo ),
			nvrhi::BindingSetItem::Texture_UAV( 3, radiance )
		};

		nvrhi::ComputeState state;
		state.pipeline = trace.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, trace.bindingLayout ), scene->GetDescriptorTable() };
		commandList->setComputeState( state );
		commandList->dispatch( ( numRays + 7 ) / 8, ( update.numJobs + 7 ) / 8, 1 );
	}

	traced = true;
	return true;
}

void RTGIPass::AddLight( nvrhi::ICommandList* commandList, const RTReflectionLight& l )
{
	if( !traced || l.falloffImage == nullptr || l.projectionImage == nullptr )
	{
		return;
	}

	constants.jobs = idVec4( 0.0f, float( numJobs ), r_rtgiHysteresis.GetFloat(), r_rtgiIntensity.GetFloat() );
	constants.lightProjectionS = l.projection[0].ToVec4();
	constants.lightProjectionT = l.projection[1].ToVec4();
	constants.lightProjectionQ = l.projection[2].ToVec4();
	constants.lightFalloffS = l.projection[3].ToVec4();
	constants.lightColor = idVec4( l.color.x, l.color.y, l.color.z, l.ambient ? 1.0f : 0.0f );
	constants.lightOrigin = idVec4( l.origin.x, l.origin.y, l.origin.z, ( l.shadow && !l.ambient && r_rtgiShadows.GetBool() ) ? 1.0f : 0.0f );
	commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

	nvrhi::BindingSetDesc bindings;
	bindings.bindings =
	{
		nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
		nvrhi::BindingSetItem::Texture_SRV( 0, hitPosition ),
		nvrhi::BindingSetItem::Texture_SRV( 1, hitNormal ),
		nvrhi::BindingSetItem::Texture_SRV( 2, hitAlbedo ),
		nvrhi::BindingSetItem::Texture_SRV( 3, l.falloffImage ),
		nvrhi::BindingSetItem::Texture_SRV( 4, l.projectionImage ),
		nvrhi::BindingSetItem::RayTracingAccelStruct( 5, scene->GetTLAS() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 6, scene->GetGeometryTable() ),
		nvrhi::BindingSetItem::StructuredBuffer_SRV( 7, scene->GetMaterialTable() ),
		nvrhi::BindingSetItem::Sampler( 0, commonPasses->m_LinearBorderSampler ),
		nvrhi::BindingSetItem::Sampler( 1, commonPasses->m_LinearWrapSampler ),
		nvrhi::BindingSetItem::Texture_UAV( 0, radiance )
	};

	nvrhi::ComputeState state;
	state.pipeline = light.pipeline;
	state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, light.bindingLayout ), scene->GetDescriptorTable() };
	commandList->setComputeState( state );
	commandList->dispatch( ( numRays + 7 ) / 8, ( numJobs + 7 ) / 8, 1 );
	numLights++;
}

void RTGIPass::Integrate( nvrhi::ICommandList* commandList )
{
	if( !traced )
	{
		return;
	}
	traced = false;

	for( const AreaUpdate& update : areas )
	{
		SetGrid( update.grid );
		constants.jobs = idVec4( float( update.firstJob ), float( update.numJobs ), r_rtgiHysteresis.GetFloat(), r_rtgiIntensity.GetFloat() );
		commandList->writeBuffer( constantBuffer, &constants, sizeof( constants ) );

		nvrhi::BindingSetDesc bindings;
		bindings.bindings =
		{
			nvrhi::BindingSetItem::ConstantBuffer( 0, constantBuffer ),
			nvrhi::BindingSetItem::StructuredBuffer_SRV( 0, jobBuffer ),
			nvrhi::BindingSetItem::Texture_SRV( 1, radiance ),
			nvrhi::BindingSetItem::Texture_SRV( 2, hitAlbedo ),
			nvrhi::BindingSetItem::Texture_UAV( 0, update.grid->giImage->GetTextureHandle() )
		};

		nvrhi::ComputeState state;
		state.pipeline = integrate.pipeline;
		state.bindings = { bindingCache->GetOrCreateBindingSet( bindings, integrate.bindingLayout ) };
		commandList->setComputeState( state );
		commandList->dispatch( update.numJobs, 1, 1 );
	}
}
