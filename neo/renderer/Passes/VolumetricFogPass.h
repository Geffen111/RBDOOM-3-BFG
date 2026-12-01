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

#ifndef RENDERER_PASSES_VOLUMETRICFOGPASS
#define RENDERER_PASSES_VOLUMETRICFOGPASS

#include <nvrhi/nvrhi.h>

class BindingCache;
class CommonRenderPasses;
struct viewDef_t;

/*
================================================================================================

VolumetricFogPass

Light scattering in the air, for the lit haze, light shafts and flashlight cones that Doom 3's
lights do not draw on their own.

A froxel volume covers the view frustum: one column per square tile of the render viewport and
exponentially spaced depth slices out to r_volumetricFogFar. Every light adds its in-scattering
to the froxels inside its volume, evaluated like the interaction shaders evaluate it (projection
and falloff textures, and the shadow map atlas, plus a shadow ray on DX12 when ray traced shadows
hold the casters the atlas leaves out). The volume is blended with last frame's, reprojected,
integrated front to back, and the HDR scene colour is fogged with it at each pixel's depth.

With r_volumetricFogTranslucents the fog is applied to the opaque scene only, and translucent
surfaces draw after it, each fogged at its own depth from the integrated volume (see
builtin/texture_color_fog). Otherwise they draw first and are fogged at the depth of the opaque
surface behind them.

Doom 3's fog lights add to the density inside their boxes (r_volumetricFogVolumes), so lights
crossing a fogged room or pit draw shafts in it, tinted by the fog's colour. That density only
scatters: the fog light's own pass already dims the scene behind it.

The pass also makes the opaque scene's linear depth for soft particles, and draws the ambient
dust: motes floating round the camera, lit by the light the fog gathered at their position.

================================================================================================
*/

struct AmbientDustConstants
{
	idVec4	viewProj[4];
	idVec4	cameraRight;
	idVec4	cameraUp;
	idVec4	params;
	idVec4	fogTexScale;
	idVec4	targetScale;
};

static const int MAX_VOLUMETRIC_FOG_VOLUMES = 8;

struct VolumetricFogConstants
{
	idVec4	viewOrigin;
	idVec4	viewForward;
	idVec4	viewRight;
	idVec4	viewUp;

	idVec4	prevOrigin;
	idVec4	prevForward;
	idVec4	prevRight;
	idVec4	prevUp;

	idVec4	volumeSize;
	idVec4	renderSize;
	idVec4	fogParams;
	idVec4	frameParams;

	int		lightOffset[4];
	int		lightExtent[4];
	idVec4	lightProjectionS;
	idVec4	lightProjectionT;
	idVec4	lightProjectionQ;
	idVec4	lightFalloffS;
	idVec4	lightColor;
	idVec4	lightOrigin;
	idVec4	shadowParams;
	idVec4	cascadeDistances;
	idVec4	shadowAtlasOffsets[6];
	idVec4	shadowMatrices[24];

	// fork: Doom 3 fog lights, read by the integration
	idVec4	fogVolumeParams;									// x count, y share of their extinction that dims the scene
	idVec4	fogVolumePlanes[MAX_VOLUMETRIC_FOG_VOLUMES * 4];	// S, T, Q, falloff S, as the light planes
	idVec4	fogVolumeColors[MAX_VOLUMETRIC_FOG_VOLUMES];		// rgb albedo, a extinction per 1000 units
};

// one light stage, as the injection shader evaluates it; planes and matrices are in world space
struct VolumetricFogLight
{
	enum lightType_t
	{
		PROJECTED,
		POINT,
		PARALLEL
	};

	idPlane					projection[4];		// S, T, Q and the falloff S, as RenderInteractions
	idVec3					color;
	idVec3					origin;
	lightType_t				type;

	bool					shadowMapped;		// the light has its shadow map in the atlas
	bool					rayTraced;			// and the ray traced scene holds the casters the atlas leaves out
	float					shadowBiasScale;
	float					shadowTileScale;	// atlas tile size / atlas size
	idVec4					cascadeDistances;
	idVec4					shadowAtlasOffsets[6];
	idRenderMatrix			shadowMatrices[6];	// world -> shadow map texture space

	idScreenRect			scissorRect;		// viewport relative, y up like viewLight_t::scissorRect
	float					minDistance;		// the light volume's extent along the view direction
	float					maxDistance;

	nvrhi::ITexture*		falloffImage;
	nvrhi::ITexture*		projectionImage;
};

class VolumetricFogPass
{
public:
	VolumetricFogPass();

	void					Init( nvrhi::IDevice* device, CommonRenderPasses* commonPasses, BindingCache* bindingCache );

	// sizes and clears this view's volume; false if the fog is off for it
	bool					BeginView( nvrhi::ICommandList* commandList, const viewDef_t* viewDef );

	// distance range the volume covers along the view direction
	float					GetNear() const
	{
		return volumeNear;
	}
	float					GetFar() const
	{
		return volumeFar;
	}

	// rtScene (with rayTracedScene, its TLAS): the hit tables, to alpha test the shadow rays
	void					AddLight( nvrhi::ICommandList* commandList, const VolumetricFogLight& light, nvrhi::ITexture* shadowAtlas, nvrhi::rt::IAccelStruct* rayTracedScene, const class RayTracingScene* rtScene );

	// a Doom 3 fog light's box (world space light planes), its colour and extinction per game unit, before Finish
	void					AddFogVolume( const idPlane planes[4], const idVec3& color, float extinction );

	// temporal blend, integration, and fogging of colour (the HDR target, a UAV) at depth
	void					Finish( nvrhi::ICommandList* commandList, nvrhi::ITexture* depth, nvrhi::ITexture* color );

	int						GetNumDispatchedLights() const
	{
		return numDispatchedLights;
	}

	// the opaque scene's distance along the view direction, from the depth buffer, for soft particles,
	// the translucent fog lookups and the dust; nullptr when the pass did not load
	nvrhi::ITexture*        LinearizeDepth( nvrhi::ICommandList* commandList, const viewDef_t* viewDef, nvrhi::ITexture* depth );

	// the volume of in-scattered light and transmittance from the camera of the last Finish, or,
	// without fog, a volume that leaves everything as it is
	nvrhi::ITexture*        GetIntegratedVolume( bool fogged ) const;

	// fork: the light arriving in each froxel (rgb light * phase) of the last Finish, which tints particles
	// with r_particleEnvTint; without it, the integrated volume without fog, whose rgb is black
	nvrhi::ITexture*        GetLightVolume() const;

	// RENDERPARM_FOG_VOLUME and RENDERPARM_FOG_SCREEN for translucent stages, after Finish
	void                    GetTranslucentParms( idVec4& volumeParm, idVec4& screenParm ) const;

	// motes lit by this view's fog, after Finish, added to framebuffer's HDR colour at targetWidth x
	// targetHeight: the scene itself, or the image a temporal resolve made of it (afterResolve, which
	// projects without the TAA jitter)
	void                    DrawAmbientDust( nvrhi::ICommandList* commandList, nvrhi::IFramebuffer* framebuffer, const viewDef_t* viewDef, nvrhi::ITexture* linearDepth,
											 bool afterResolve, int targetWidth, int targetHeight );

private:
	struct ComputeShader
	{
		nvrhi::ShaderHandle				shader;
		nvrhi::BindingLayoutHandle		bindingLayout;
		nvrhi::ComputePipelineHandle	pipeline;
	};

	bool					CreateShader( ComputeShader& cs, const char* name, const nvrhi::BindingLayoutDesc& layoutDesc, nvrhi::IBindingLayout* bindlessLayout = nullptr );
	void					CreateVolumes( int width, int height, int depth );
	float					DistanceToSlice( float distance ) const;

	nvrhi::IDevice*			device;
	CommonRenderPasses*		commonPasses;
	BindingCache*			bindingCache;

	nvrhi::BufferHandle		constantBuffer;

	ComputeShader			inject;
	ComputeShader			injectRT;			// loaded the first time a view traces shadow rays
	bool					injectRTFailed;
	ComputeShader			integrate;
	ComputeShader			apply;
	ComputeShader           linearDepth;

	nvrhi::TextureHandle    linearDepthTexture;
	nvrhi::TextureHandle    noFogVolume;        // 1x1x1, no light, transmittance 1
	bool                    noFogVolumeCleared;

	nvrhi::ShaderHandle             dustVS;
	nvrhi::ShaderHandle             dustPS;
	nvrhi::BindingLayoutHandle      dustBindingLayout;
	nvrhi::GraphicsPipelineHandle   dustPipeline;
	nvrhi::IFramebuffer*            dustPipelineFramebuffer;
	nvrhi::BufferHandle             dustConstantBuffer;

	nvrhi::TextureHandle	scatteringVolume;	// this frame's injected light, a = extinction
	nvrhi::TextureHandle	historyVolumes[2];	// blended scattering, ping-ponged between frames
	nvrhi::TextureHandle	integratedVolume;	// rgb in-scattered light, a = transmittance
	int						volumeWidth;
	int						volumeHeight;
	int						volumeDepth;
	int						tileSize;
	int						historyIndex;

	float					volumeNear;
	float					volumeFar;

	VolumetricFogConstants	constants;
	bool					historyValid;
	idVec3					lastOrigin;
	idVec3					lastForward;
	idVec3					lastRight;			// scaled by 1 / tan( fov / 2 )
	idVec3					lastUp;
	int						lastFrame;

	int						numDispatchedLights;
	bool					initialized;
};

#endif
