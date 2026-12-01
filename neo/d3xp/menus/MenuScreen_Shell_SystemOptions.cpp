/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company.
Copyright (C) 2014-2023 Robert Beckebans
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

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/
#include "precompiled.h"
#pragma hdrstop
#include "../Game_local.h"

const static int NUM_SYSTEM_OPTIONS_OPTIONS = 8;

extern idCVar r_graphicsAPI;
extern idCVar r_antiAliasing;
extern idCVar r_useFilmicPostFX;
extern idCVar r_swapInterval;
extern idCVar s_volume_dB;
extern idCVar r_exposure; // RB: use this to control HDR exposure or brightness in LDR mode
extern idCVar r_lightScale;
extern idCVar r_useSSR;
// fork: DLSS and ray traced shadows
extern idCVar r_useDLSS;
extern idCVar r_dlssMode;
extern idCVar r_dlssRR;
extern idCVar r_rtShadows;
extern idCVar r_rtShadowsLightRadius;
extern idCVar r_volumetricFog;
extern idCVar r_volumetricFogDensity;
extern idCVar r_ambientDust;
extern idCVar r_softParticles;
extern idCVar r_particleEnvTint;
extern idCVar r_parallaxOcclusion;
extern idCVar r_parallaxDerivedScale;
extern idCVar r_specularAA;
extern idCVar r_tonemap;
extern idCVar r_bloom;
extern idCVar r_rtShadowsDenoise;
extern idCVar r_contactShadows;
extern idCVar r_areaLightRadius;
extern idCVar r_volumetricFogVolumes;
extern idCVar r_decalDetail;
extern idCVar r_wetness;
extern idCVar r_clearCoat;
extern idCVar r_glassRefraction;
extern idCVar r_graphicsAPI;
int R_DLSSMenuState();
int R_DLSSRRMenuState();
int R_RTShadowsMenuState();
extern idCVar r_rtReflections;
extern idCVar r_rtao;
extern idCVar r_rtgi;
extern idCVar r_hdrOutput;
bool R_HDROutput();
bool R_HDRDisplayIsHDR();
bool R_StreamlineBuilt();
bool R_StreamlineActive();
bool R_FrameGenLoaded();
bool R_FrameGenRequested();
extern idCVar r_reflex;
extern idCVar r_frameGen;

// the menu's volumetric fog setting: 0 off, then light, medium and heavy by density
static int R_VolumetricFogMenuLevel()
{
	if( !r_volumetricFog.GetBool() )
	{
		return 0;
	}
	const float density = r_volumetricFogDensity.GetFloat();
	return ( density <= 0.035f ) ? 1 : ( ( density <= 0.07f ) ? 2 : 3 );
}

// the menu's particle lighting setting: 0 off, then subtle, medium and strong by r_particleEnvTint
static const float particleTintLevels[] = { 0.0f, 0.3f, 0.6f, 1.0f };
static int R_ParticleTintMenuLevel()
{
	const float tint = r_particleEnvTint.GetFloat();
	return ( tint <= 0.0f ) ? 0 : ( ( tint <= 0.45f ) ? 1 : ( ( tint <= 0.8f ) ? 2 : 3 ) );
}

// the menu's bloom setting: 0 off, then subtle, medium and strong by r_bloom
static const float bloomLevels[] = { 0.0f, 0.02f, 0.04f, 0.08f };
static int R_BloomMenuLevel()
{
	const float bloom = r_bloom.GetFloat();
	return ( bloom <= 0.0f ) ? 0 : ( ( bloom <= 0.03f ) ? 1 : ( ( bloom <= 0.06f ) ? 2 : 3 ) );
}

// the menu's parallax occlusion setting: 0 off, then subtle, normal and deep by derived depth
static int R_ParallaxMenuLevel()
{
	if( !r_parallaxOcclusion.GetBool() )
	{
		return 0;
	}
	const float scale = r_parallaxDerivedScale.GetFloat();
	return ( scale <= 0.375f ) ? 1 : ( ( scale <= 0.75f ) ? 2 : 3 );
}

// fork: the menu's contact shadow setting: 0 off, then short, medium and long by the march length
static const float contactShadowLevels[] = { 0.0f, 4.0f, 8.0f, 16.0f };
static int R_ContactShadowsMenuLevel()
{
	const float length = r_contactShadows.GetFloat();
	return ( length <= 0.0f ) ? 0 : ( ( length <= 6.0f ) ? 1 : ( ( length <= 12.0f ) ? 2 : 3 ) );
}

// fork: the menu's fog volume setting: 0 off, then light, medium and heavy by r_volumetricFogVolumes
static const float fogVolumeLevels[] = { 0.0f, 0.15f, 0.3f, 0.6f };
static int R_FogVolumesMenuLevel()
{
	const float scale = r_volumetricFogVolumes.GetFloat();
	return ( scale <= 0.0f ) ? 0 : ( ( scale <= 0.2f ) ? 1 : ( ( scale <= 0.45f ) ? 2 : 3 ) );
}

// fork: the menu's wetness setting: 0 dry, then damp, wet and soaked
static const float wetnessLevels[] = { 0.0f, 0.35f, 0.7f, 1.0f };
static int R_WetnessMenuLevel()
{
	const float wetness = r_wetness.GetFloat();
	return ( wetness <= 0.0f ) ? 0 : ( ( wetness <= 0.5f ) ? 1 : ( ( wetness <= 0.85f ) ? 2 : 3 ) );
}

// the menu's specular anti-aliasing setting: 0 off, 1 normal (r_specularAA 1), 2 strong (2)
static int R_SpecularAAMenuLevel()
{
	const float strength = r_specularAA.GetFloat();
	return ( strength <= 0.0f ) ? 0 : ( ( strength <= 1.5f ) ? 1 : 2 );
}

/*
========================
idMenuScreen_Shell_SystemOptions::Initialize
========================
*/
void idMenuScreen_Shell_SystemOptions::Initialize( idMenuHandler* data )
{
	idMenuScreen::Initialize( data );

	if( data != NULL )
	{
		menuGUI = data->GetGUI();
	}

	SetSpritePath( "menuSystemOptions" );

	options = new( TAG_SWF ) idMenuWidget_SystemOptionsList(); // RB: allow more options than defined in the SWF
	options->SetNumVisibleOptions( NUM_SYSTEM_OPTIONS_OPTIONS );
	options->SetSpritePath( GetSpritePath(), "info", "options" );
	options->SetWrappingAllowed( true );
	options->SetControlList( true );
	options->Initialize( data );

	btnBack = new( TAG_SWF ) idMenuWidget_Button();
	btnBack->Initialize( data );
	btnBack->SetLabel( "#str_swf_settings" );
	btnBack->SetSpritePath( GetSpritePath(), "info", "btnBack" );
	btnBack->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_GO_BACK );

	AddChild( options );
	AddChild( btnBack );

	idMenuWidget_ControlButton* control;

#ifdef _WIN32
	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Render API" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RENDERAPI );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RENDERAPI );
	options->AddChild( control );
#endif

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "#str_02154" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FULLSCREEN );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FULLSCREEN );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "#str_swf_framerate" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FRAMERATE );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FRAMERATE );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "#str_04126" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VSYNC );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VSYNC );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "HDR Output" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_HDR_OUTPUT );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_HDR_OUTPUT );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "#str_04128" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_ANTIALIASING );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_ANTIALIASING );
	options->AddChild( control );

	// fork: NVIDIA DLSS and ray traced shadows
	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "NVIDIA DLSS" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DLSS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DLSS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ray Reconstruction" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DLSS_RR );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DLSS_RR );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "NVIDIA Reflex" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_REFLEX );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_REFLEX );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Frame Generation" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FRAME_GEN );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FRAME_GEN );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ray Traced Shadows" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_SHADOWS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_SHADOWS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Shadow Softness" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_SHADOW_SOFTNESS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_SHADOW_SOFTNESS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Shadow Denoiser" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SHADOW_DENOISE );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SHADOW_DENOISE );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Contact Shadows" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CONTACT_SHADOWS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CONTACT_SHADOWS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Light Size" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_LIGHT_SIZE );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_LIGHT_SIZE );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ray Traced Reflections" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_REFLECTIONS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_REFLECTIONS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ray Traced Ambient Occlusion" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_AO );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_AO );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ray Traced GI" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_GI );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RT_GI );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Volumetric Fog" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VOLUMETRIC_FOG );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VOLUMETRIC_FOG );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Fog Volumes" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FOG_VOLUMES );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FOG_VOLUMES );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Ambient Dust" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_AMBIENT_DUST );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_AMBIENT_DUST );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Soft Particles" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SOFT_PARTICLES );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SOFT_PARTICLES );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Particle Lighting" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_PARTICLE_TINT );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_PARTICLE_TINT );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Parallax Mapping" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_PARALLAX );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_PARALLAX );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Decal Detail" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DECAL_DETAIL );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_DECAL_DETAIL );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Wetness" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_WETNESS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_WETNESS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Clear Coat" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CLEAR_COAT );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CLEAR_COAT );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Glass Refraction" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_GLASS_REFRACTION );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_GLASS_REFRACTION );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Specular Anti-Aliasing" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SPECULAR_AA );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SPECULAR_AA );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Tone Mapping" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_TONEMAP );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_TONEMAP );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Bloom" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BLOOM );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BLOOM );
	options->AddChild( control );

	// RB begin
	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Render Mode" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RENDERMODE );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_RENDERMODE );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_BAR );
	control->SetLabel( "Ambient Lighting" );
	control->SetDescription( "Sets the amount of indirect lighting. Needed for modern PBR reflections" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_AMBIENT_BRIGHTNESS );
	control->SetupEvents( 2, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_AMBIENT_BRIGHTNESS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "SSAO" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SSAO );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_SSAO );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Blood Reflections" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BLOOD_REFLECTIONS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BLOOD_REFLECTIONS );
	options->AddChild( control );

	/*control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_BAR );
	control->SetLabel( "#str_swf_lodbias" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_LODBIAS );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_LODBIAS );
	options->AddChild( control );*/

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "Filmic Post FX" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FILMIC_POSTFX );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_FILMIC_POSTFX );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_TEXT );
	control->SetLabel( "CRT Filter" );
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CRT_POSTFX );
	control->SetupEvents( DEFAULT_REPEAT_TIME, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_CRT_POSTFX );
	options->AddChild( control );
	// RB end

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_BAR );
	control->SetLabel( "#str_02155" );	// Brightness
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BRIGHTNESS );
	control->SetupEvents( 2, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_BRIGHTNESS );
	options->AddChild( control );

	control = new( TAG_SWF ) idMenuWidget_ControlButton();
	control->SetOptionType( OPTION_SLIDER_BAR );
	control->SetLabel( "#str_02163" );	// Volume
	control->SetDataSource( &systemData, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VOLUME );
	control->SetupEvents( 2, options->GetChildren().Num() );
	control->AddEventAction( WIDGET_EVENT_PRESS ).Set( WIDGET_ACTION_COMMAND, idMenuDataSource_SystemSettings::SYSTEM_FIELD_VOLUME );
	options->AddChild( control );

	options->AddEventAction( WIDGET_EVENT_SCROLL_DOWN ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_SCROLL_DOWN_START_REPEATER, WIDGET_EVENT_SCROLL_DOWN ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_UP ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_SCROLL_UP_START_REPEATER, WIDGET_EVENT_SCROLL_UP ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_DOWN_RELEASE ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_STOP_REPEATER, WIDGET_EVENT_SCROLL_DOWN_RELEASE ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_UP_RELEASE ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_STOP_REPEATER, WIDGET_EVENT_SCROLL_UP_RELEASE ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_DOWN_LSTICK ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_SCROLL_DOWN_START_REPEATER, WIDGET_EVENT_SCROLL_DOWN_LSTICK ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_UP_LSTICK ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_SCROLL_UP_START_REPEATER, WIDGET_EVENT_SCROLL_UP_LSTICK ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_DOWN_LSTICK_RELEASE ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_STOP_REPEATER, WIDGET_EVENT_SCROLL_DOWN_LSTICK_RELEASE ) );
	options->AddEventAction( WIDGET_EVENT_SCROLL_UP_LSTICK_RELEASE ).Set( new( TAG_SWF ) idWidgetActionHandler( options, WIDGET_ACTION_EVENT_STOP_REPEATER, WIDGET_EVENT_SCROLL_UP_LSTICK_RELEASE ) );
}

/*
========================
idMenuScreen_Shell_SystemOptions::Update
========================
*/
void idMenuScreen_Shell_SystemOptions::Update()
{

	if( menuData != NULL )
	{
		idMenuWidget_CommandBar* cmdBar = menuData->GetCmdBar();
		if( cmdBar != NULL )
		{
			cmdBar->ClearAllButtons();
			idMenuWidget_CommandBar::buttonInfo_t* buttonInfo;
			buttonInfo = cmdBar->GetButton( idMenuWidget_CommandBar::BUTTON_JOY2 );
			if( menuData->GetPlatform() != 2 )
			{
				buttonInfo->label = "#str_00395";
			}
			buttonInfo->action.Set( WIDGET_ACTION_GO_BACK );

			buttonInfo = cmdBar->GetButton( idMenuWidget_CommandBar::BUTTON_JOY1 );
			buttonInfo->action.Set( WIDGET_ACTION_PRESS_FOCUSED );
		}
	}

	idSWFScriptObject& root = GetSWFObject()->GetRootObject();
	if( BindSprite( root ) )
	{
		idSWFTextInstance* heading = GetSprite()->GetScriptObject()->GetNestedText( "info", "txtHeading" );
		if( heading != NULL )
		{
			heading->SetText( "#str_00183" );	// FULLSCREEN
			heading->SetStrokeInfo( true, 0.75f, 1.75f );
		}

		idSWFSpriteInstance* gradient = GetSprite()->GetScriptObject()->GetNestedSprite( "info", "gradient" );
		if( gradient != NULL && heading != NULL )
		{
			gradient->SetXPos( heading->GetTextLength() );
		}
	}

	if( btnBack != NULL )
	{
		btnBack->BindSprite( root );
	}

	idMenuScreen::Update();
}

/*
========================
idMenuScreen_Shell_SystemOptions::ShowScreen
========================
*/
void idMenuScreen_Shell_SystemOptions::ShowScreen( const mainMenuTransition_t transitionType )
{

	systemData.LoadData();

	idMenuScreen::ShowScreen( transitionType );
}

/*
========================
idMenuScreen_Shell_SystemOptions::HideScreen
========================
*/
void idMenuScreen_Shell_SystemOptions::HideScreen( const mainMenuTransition_t transitionType )
{

	if( systemData.IsRestartRequired() )
	{
		class idSWFScriptFunction_Restart : public idSWFScriptFunction_RefCounted
		{
		public:
			idSWFScriptFunction_Restart( gameDialogMessages_t _msg, bool _restart )
			{
				msg = _msg;
				restart = _restart;
			}
			idSWFScriptVar Call( idSWFScriptObject* thisObject, const idSWFParmList& parms )
			{
				common->Dialog().ClearDialog( msg );
				if( restart )
				{
					// DG: Sys_ReLaunch() doesn't need any options anymore
					//     (the old way would have been unnecessarily painful on POSIX systems)
					Sys_ReLaunch();
					// DG end
				}
				return idSWFScriptVar();
			}
		private:
			gameDialogMessages_t msg;
			bool restart;
		};
		idStaticList<idSWFScriptFunction*, 4> callbacks;
		idStaticList<idStrId, 4> optionText;
		callbacks.Append( new idSWFScriptFunction_Restart( GDM_GAME_RESTART_REQUIRED, false ) );
		callbacks.Append( new idSWFScriptFunction_Restart( GDM_GAME_RESTART_REQUIRED, true ) );
		optionText.Append( idStrId( "#str_00100113" ) ); // Continue
		optionText.Append( idStrId( "#str_02487" ) ); // Restart Now
		common->Dialog().AddDynamicDialog( GDM_GAME_RESTART_REQUIRED, callbacks, optionText, true, idStr() );
	}

	if( systemData.IsDataChanged() )
	{
		systemData.CommitData();
	}

	idMenuScreen::HideScreen( transitionType );
}

/*
========================
idMenuScreen_Shell_SystemOptions::HandleAction h
========================
*/
bool idMenuScreen_Shell_SystemOptions::HandleAction( idWidgetAction& action, const idWidgetEvent& event, idMenuWidget* widget, bool forceHandled )
{

	if( menuData == NULL )
	{
		return true;
	}

	if( menuData->ActiveScreen() != SHELL_AREA_SYSTEM_OPTIONS )
	{
		return false;
	}

	widgetAction_t actionType = action.GetType();
	const idSWFParmList& parms = action.GetParms();

	switch( actionType )
	{
		case WIDGET_ACTION_GO_BACK:
		{
			if( menuData != NULL )
			{
				menuData->SetNextScreen( SHELL_AREA_SETTINGS, MENU_TRANSITION_SIMPLE );
			}
			return true;
		}
		case WIDGET_ACTION_ADJUST_FIELD:
			if( widget->GetDataSourceFieldIndex() == idMenuDataSource_SystemSettings::SYSTEM_FIELD_FULLSCREEN )
			{
				menuData->SetNextScreen( SHELL_AREA_RESOLUTION, MENU_TRANSITION_SIMPLE );
				return true;
			}
			break;
		case WIDGET_ACTION_COMMAND:
		{

			if( options == NULL )
			{
				return true;
			}

			int selectionIndex = options->GetFocusIndex();
			if( parms.Num() > 0 )
			{
				selectionIndex = parms[0].ToInteger();
			}

			if( options && selectionIndex != options->GetFocusIndex() )
			{
				options->SetViewIndex( options->GetViewOffset() + selectionIndex );
				options->SetFocusIndex( selectionIndex );
			}

			switch( parms[0].ToInteger() )
			{
				case idMenuDataSource_SystemSettings::SYSTEM_FIELD_FULLSCREEN:
				{
					menuData->SetNextScreen( SHELL_AREA_RESOLUTION, MENU_TRANSITION_SIMPLE );
					return true;
				}
				default:
				{
					systemData.AdjustField( parms[0].ToInteger(), 1 );
					options->Update();
				}
			}

			return true;
		}
		case WIDGET_ACTION_START_REPEATER:
		{

			if( options == NULL )
			{
				return true;
			}

			if( parms.Num() == 4 )
			{
				int selectionIndex = parms[3].ToInteger();
				if( selectionIndex != options->GetFocusIndex() )
				{
					options->SetViewIndex( options->GetViewOffset() + selectionIndex );
					options->SetFocusIndex( selectionIndex );
				}
			}
			break;
		}
	}

	return idMenuWidget::HandleAction( action, event, widget, forceHandled );
}

/////////////////////////////////
// SCREEN SETTINGS
/////////////////////////////////

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::idMenuDataSource_SystemSettings
========================
*/
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::idMenuDataSource_SystemSettings()
{
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::LoadData
========================
*/
void idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::LoadData()
{
	originalRenderAPI = r_graphicsAPI.GetString();
	originalFramerate = com_engineHz.GetInteger();
	originalAntialias = r_antiAliasing.GetInteger();
	originalVsync = r_swapInterval.GetInteger();
	originalBrightness = r_exposure.GetFloat();
	originalVolume = s_volume_dB.GetFloat();
	// RB begin
	originalRenderMode = r_renderMode.GetInteger();
	originalAmbientBrightness = r_forceAmbient.GetFloat();
	originalSSAO = r_useSSAO.GetInteger();
	originalBloodReflections = r_useSSR.GetInteger();
	originalPostProcessing = r_useFilmicPostFX.GetInteger();
	originalCRTPostFX = r_useCRTPostFX.GetInteger();
	// RB end
	originalUseDLSS = r_useDLSS.GetInteger();
	originalDLSSMode = r_dlssMode.GetInteger();
	originalDLSSRR = r_dlssRR.GetInteger();
	originalRTShadows = r_rtShadows.GetInteger();
	originalRTReflections = r_rtReflections.GetInteger();
	originalRTAO = r_rtao.GetInteger();
	originalRTGI = r_rtgi.GetInteger();
	originalHDROutput = r_hdrOutput.GetInteger();
	originalReflex = r_reflex.GetInteger();
	originalFrameGen = r_frameGen.GetInteger();
	originalRTShadowSoftness = r_rtShadowsLightRadius.GetFloat();
	originalVolumetricFog = r_volumetricFog.GetInteger();
	originalVolumetricFogDensity = r_volumetricFogDensity.GetFloat();
	originalAmbientDust = r_ambientDust.GetInteger();
	originalSoftParticles = r_softParticles.GetInteger();
	originalParticleTint = r_particleEnvTint.GetFloat();
	originalParallax = r_parallaxOcclusion.GetInteger();
	originalParallaxScale = r_parallaxDerivedScale.GetFloat();
	originalSpecularAA = r_specularAA.GetFloat();
	originalTonemap = r_tonemap.GetInteger();
	originalBloom = r_bloom.GetFloat();
	originalShadowDenoise = r_rtShadowsDenoise.GetInteger();
	originalContactShadows = r_contactShadows.GetFloat();
	originalLightSize = r_areaLightRadius.GetFloat();
	originalFogVolumes = r_volumetricFogVolumes.GetFloat();
	originalDecalDetail = r_decalDetail.GetInteger();
	originalWetness = r_wetness.GetFloat();
	originalClearCoat = r_clearCoat.GetFloat();
	originalGlassRefraction = r_glassRefraction.GetInteger();

	const int fullscreen = r_fullscreen.GetInteger();
	if( fullscreen > 0 )
	{
		R_GetModeListForDisplay( fullscreen - 1, modeList );
	}
	else
	{
		modeList.Clear();
	}
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::IsRestartRequired
========================
*/
bool idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::IsRestartRequired() const
{
	/*
	if( originalAntialias != r_antiAliasing.GetInteger() )
	{
		return true;
	}
	*/

	if( idStr::Icmp( r_graphicsAPI.GetString(), originalRenderAPI ) != 0 )
	{
		return true;
	}

	// fork: the swap chain format is chosen at start up
	if( originalHDROutput != r_hdrOutput.GetInteger() )
	{
		return true;
	}

	// fork: Streamline, and its frame generation plugin, are loaded at start up
	if( R_StreamlineBuilt() && ( originalReflex != r_reflex.GetInteger() || originalFrameGen != r_frameGen.GetInteger() ) )
	{
		if( !R_StreamlineActive() && ( r_reflex.GetInteger() > 0 || r_frameGen.GetInteger() > 0 ) )
		{
			return true;
		}
		if( R_StreamlineActive() && r_frameGen.GetInteger() >= 2 && !R_FrameGenRequested() )
		{
			return true;
		}
	}

	if( originalFramerate != com_engineHz.GetInteger() )
	{
		return true;
	}

	return false;
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::CommitData
========================
*/
void idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::CommitData()
{
	cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
}

/*
========================
AdjustOption
Given a current value in an array of possible values, returns the next n value
========================
*/
int AdjustOption( int currentValue, const int values[], int numValues, int adjustment )
{
	int index = 0;
	for( int i = 0; i < numValues; i++ )
	{
		if( currentValue == values[i] )
		{
			index = i;
			break;
		}
	}
	index += adjustment;
	while( index < 0 )
	{
		index += numValues;
	}
	index %= numValues;
	return values[index];
}

/*
========================
LinearAdjust
Linearly converts a float from one scale to another
========================
*/
float LinearAdjust( float input, float currentMin, float currentMax, float desiredMin, float desiredMax )
{
	return ( ( input - currentMin ) / ( currentMax - currentMin ) ) * ( desiredMax - desiredMin ) + desiredMin;
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::AdjustField
========================
*/
void idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::AdjustField( const int fieldIndex, const int adjustAmount )
{
	switch( fieldIndex )
	{
#ifdef _WIN32
		case SYSTEM_FIELD_RENDERAPI:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			int option = 0;

			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				option = 1;
			}
			else
			{
				option = 0;
			}

			option = AdjustOption( option, values, numValues, adjustAmount );

			if( option == 1 )
			{
				r_graphicsAPI.SetString( "vulkan" );
			}
			else
			{
				r_graphicsAPI.SetString( "dx12" );
			}
			break;
		}
#endif

		case SYSTEM_FIELD_FRAMERATE:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 60, 120 };
			com_engineHz.SetInteger( AdjustOption( com_engineHz.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_VSYNC:
		{
			static const int numValues = 3;
			static const int values[numValues] = { 0, 1, 2 };
			r_swapInterval.SetInteger( AdjustOption( r_swapInterval.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_REFLEX:
		{
			if( !R_StreamlineBuilt() || !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				break;
			}
			static const int numValues = 3;
			static const int values[numValues] = { 0, 1, 2 };
			r_reflex.SetInteger( AdjustOption( r_reflex.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_FRAME_GEN:
		{
			if( !R_StreamlineBuilt() || !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				break;
			}
			static const int numValues = 6;
			static const int values[numValues] = { 0, 2, 3, 4, 5, 6 };
			r_frameGen.SetInteger( AdjustOption( r_frameGen.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_HDR_OUTPUT:
		{
			// DX12 only so far
			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_hdrOutput.SetInteger( AdjustOption( r_hdrOutput.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_ANTIALIASING:
		{
#if ID_MSAA
			static const int numValues = 5;
			static const int values[numValues] =
			{
				ANTI_ALIASING_NONE,
				ANTI_ALIASING_TAA,
				ANTI_ALIASING_TAA_SMAA_1X,
				ANTI_ALIASING_MSAA_2X,
				ANTI_ALIASING_MSAA_4X,
			};
#else
			static const int numValues = 3;
			static const int values[numValues] =
			{
				ANTI_ALIASING_NONE,
				ANTI_ALIASING_SMAA_1X,
				ANTI_ALIASING_TAA,
			};
#endif

			r_antiAliasing.SetInteger( AdjustOption( r_antiAliasing.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_DLSS:
		{
			if( R_DLSSMenuState() == 1 || R_DLSSMenuState() == 2 )
			{
				break;
			}
			// -1 = off, 0 = DLAA, 1-4 = Quality .. Ultra Performance
			static const int numValues = 6;
			static const int values[numValues] = { -1, 0, 1, 2, 3, 4 };
			const int current = r_useDLSS.GetBool() ? r_dlssMode.GetInteger() : -1;
			const int option = AdjustOption( current, values, numValues, adjustAmount );
			if( option < 0 )
			{
				r_useDLSS.SetBool( false );
			}
			else
			{
				r_useDLSS.SetBool( true );
				r_dlssMode.SetInteger( option );
				// DLSS takes the place of the TAA resolve
				r_antiAliasing.SetInteger( ANTI_ALIASING_TAA );
			}
			break;
		}
		case SYSTEM_FIELD_DLSS_RR:
		{
			// Ray Reconstruction replaces DLSS super resolution / DLAA, so it needs DLSS on
			if( R_DLSSRRMenuState() != 0 || !r_useDLSS.GetBool() )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_dlssRR.SetInteger( AdjustOption( r_dlssRR.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_RT_SHADOWS:
		{
			if( R_RTShadowsMenuState() != 0 )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_rtShadows.SetInteger( AdjustOption( r_rtShadows.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_RT_REFLECTIONS:
		{
			// the same ray traced scene as the shadows: DX12 and DXR 1.1
			if( R_RTShadowsMenuState() != 0 )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_rtReflections.SetInteger( AdjustOption( r_rtReflections.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_RT_AO:
		{
			// the same ray traced scene as the shadows: DX12 and DXR 1.1
			if( R_RTShadowsMenuState() != 0 )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_rtao.SetInteger( AdjustOption( r_rtao.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_RT_GI:
		{
			// the same ray traced scene as the shadows: DX12 and DXR 1.1
			if( R_RTShadowsMenuState() != 0 )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_rtgi.SetInteger( AdjustOption( r_rtgi.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_RT_SHADOW_SOFTNESS:
		{
			static const int numValues = 4;
			static const int values[numValues] = { 0, 2, 4, 8 };
			r_rtShadowsLightRadius.SetFloat( float( AdjustOption( idMath::Ftoi( r_rtShadowsLightRadius.GetFloat() ), values, numValues, adjustAmount ) ) );
			break;
		}
		case SYSTEM_FIELD_VOLUMETRIC_FOG:
		{
			// off, light, medium, heavy
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			static const float densities[numValues] = { 0.0f, 0.03f, 0.05f, 0.1f };
			const int level = AdjustOption( R_VolumetricFogMenuLevel(), values, numValues, adjustAmount );
			r_volumetricFog.SetBool( level > 0 );
			if( level > 0 )
			{
				r_volumetricFogDensity.SetFloat( densities[ level ] );
			}
			break;
		}
		case SYSTEM_FIELD_SHADOW_DENOISE:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_rtShadowsDenoise.SetInteger( AdjustOption( r_rtShadowsDenoise.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_CONTACT_SHADOWS:
		{
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_contactShadows.SetFloat( contactShadowLevels[ AdjustOption( R_ContactShadowsMenuLevel(), values, numValues, adjustAmount ) ] );
			break;
		}
		case SYSTEM_FIELD_LIGHT_SIZE:
		{
			// point lights, or sphere lights as large as the soft shadows' lights
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			const int level = AdjustOption( r_areaLightRadius.GetFloat() != 0.0f ? 1 : 0, values, numValues, adjustAmount );
			r_areaLightRadius.SetFloat( level > 0 ? -1.0f : 0.0f );
			break;
		}
		case SYSTEM_FIELD_FOG_VOLUMES:
		{
			// they thicken the volumetric fog, so they need it on
			if( !r_volumetricFog.GetBool() )
			{
				break;
			}
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_volumetricFogVolumes.SetFloat( fogVolumeLevels[ AdjustOption( R_FogVolumesMenuLevel(), values, numValues, adjustAmount ) ] );
			break;
		}
		case SYSTEM_FIELD_DECAL_DETAIL:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_decalDetail.SetInteger( AdjustOption( r_decalDetail.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_WETNESS:
		{
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_wetness.SetFloat( wetnessLevels[ AdjustOption( R_WetnessMenuLevel(), values, numValues, adjustAmount ) ] );
			break;
		}
		case SYSTEM_FIELD_CLEAR_COAT:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_clearCoat.SetFloat( float( AdjustOption( r_clearCoat.GetFloat() > 0.0f ? 1 : 0, values, numValues, adjustAmount ) ) );
			break;
		}
		case SYSTEM_FIELD_GLASS_REFRACTION:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_glassRefraction.SetInteger( AdjustOption( r_glassRefraction.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_AMBIENT_DUST:
		{
			// the motes are lit by the volumetric fog's light, so they need the fog on
			if( !r_volumetricFog.GetBool() )
			{
				break;
			}
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_ambientDust.SetInteger( AdjustOption( r_ambientDust.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_SOFT_PARTICLES:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_softParticles.SetInteger( AdjustOption( r_softParticles.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_PARTICLE_TINT:
		{
			// the tint comes from the volumetric fog's light, so it needs the fog on
			if( !r_volumetricFog.GetBool() )
			{
				break;
			}
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_particleEnvTint.SetFloat( particleTintLevels[ AdjustOption( R_ParticleTintMenuLevel(), values, numValues, adjustAmount ) ] );
			break;
		}
		case SYSTEM_FIELD_PARALLAX:
		{
			// off, subtle, normal, deep
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			static const float scales[numValues] = { 0.0f, 0.25f, 0.5f, 1.0f };
			const int level = AdjustOption( R_ParallaxMenuLevel(), values, numValues, adjustAmount );
			r_parallaxOcclusion.SetBool( level > 0 );
			if( level > 0 )
			{
				r_parallaxDerivedScale.SetFloat( scales[ level ] );
			}
			break;
		}
		case SYSTEM_FIELD_SPECULAR_AA:
		{
			// off, normal, strong
			static const int numValues = 3;
			static const int values[numValues] = { 0, 1, 2 };
			r_specularAA.SetFloat( float( AdjustOption( R_SpecularAAMenuLevel(), values, numValues, adjustAmount ) ) );
			break;
		}
		case SYSTEM_FIELD_TONEMAP:
		{
			// default, AgX, PBR Neutral
			static const int numValues = 3;
			static const int values[numValues] = { 0, 1, 2 };
			r_tonemap.SetInteger( AdjustOption( r_tonemap.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_BLOOM:
		{
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_bloom.SetFloat( bloomLevels[ AdjustOption( R_BloomMenuLevel(), values, numValues, adjustAmount ) ] );
			break;
		}
		// RB begin
		case SYSTEM_FIELD_RENDERMODE:
		{
			static const int numValues = 10;
			static const int values[numValues] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
			r_renderMode.SetInteger( AdjustOption( r_renderMode.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_FILMIC_POSTFX:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_useFilmicPostFX.SetInteger( AdjustOption( r_useFilmicPostFX.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_CRT_POSTFX:
		{
			static const int numValues = 4;
			static const int values[numValues] = { 0, 1, 2, 3 };
			r_useCRTPostFX.SetInteger( AdjustOption( r_useCRTPostFX.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		/*
		RB: this should be the texture quality field
		case SYSTEM_FIELD_LODBIAS:
		{
			const float percent = LinearAdjust( r_lodBias.GetFloat(), -1.0f, 1.0f, 0.0f, 100.0f );
			const float adjusted = percent + ( float )adjustAmount * 5.0f;
			const float clamped = idMath::ClampFloat( 0.0f, 100.0f, adjusted );
			r_lodBias.SetFloat( LinearAdjust( clamped, 0.0f, 100.0f, -1.0f, 1.0f ) );
			break;
		}*/
		case SYSTEM_FIELD_SSAO:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_useSSAO.SetInteger( AdjustOption( r_useSSAO.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_BLOOD_REFLECTIONS:
		{
			static const int numValues = 2;
			static const int values[numValues] = { 0, 1 };
			r_useSSR.SetInteger( AdjustOption( r_useSSR.GetInteger(), values, numValues, adjustAmount ) );
			break;
		}
		case SYSTEM_FIELD_AMBIENT_BRIGHTNESS:
		{
			const float percent = LinearAdjust( r_forceAmbient.GetFloat(), 0.0f, 1.0f, 0.0f, 100.0f );
			const float adjusted = percent + ( float )adjustAmount;
			const float clamped = idMath::ClampFloat( 0.0f, 100.0f, adjusted );

			r_forceAmbient.SetFloat( LinearAdjust( clamped, 0.0f, 100.0f, 0.0f, 1.0f ) );
			break;
		}
		// RB end
		case SYSTEM_FIELD_BRIGHTNESS:
		{
			const float percent = LinearAdjust( r_exposure.GetFloat(), 0.0f, 1.0f, 0.0f, 100.0f );
			const float adjusted = percent + ( float )adjustAmount;
			const float clamped = idMath::ClampFloat( 0.0f, 100.0f, adjusted );

			r_exposure.SetFloat( LinearAdjust( clamped, 0.0f, 100.0f, 0.0f, 1.0f ) ); // RB
			r_lightScale.SetFloat( LinearAdjust( clamped, 0.0f, 100.0f, 2.0f, 4.0f ) );
			break;
		}
		case SYSTEM_FIELD_VOLUME:
		{
			const float percent = 100.0f * Square( 1.0f - ( s_volume_dB.GetFloat() / DB_SILENCE ) );
			const float adjusted = percent + ( float )adjustAmount;
			const float clamped = idMath::ClampFloat( 0.0f, 100.0f, adjusted );
			s_volume_dB.SetFloat( DB_SILENCE - ( idMath::Sqrt( clamped / 100.0f ) * DB_SILENCE ) );
			break;
		}
	}
	cvarSystem->ClearModifiedFlags( CVAR_ARCHIVE );
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::GetField
========================
*/
idSWFScriptVar idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::GetField( const int fieldIndex ) const
{
	switch( fieldIndex )
	{
#ifdef _WIN32
		case SYSTEM_FIELD_RENDERAPI:
		{
			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				return "Vulkan";
			}
			else
			{
				return "DirectX 12";
			}
		}
#endif

		case SYSTEM_FIELD_FULLSCREEN:
		{
			const int fullscreen = r_fullscreen.GetInteger();
			const int vidmode = r_vidMode.GetInteger();
			if( fullscreen == 0 )
			{
				return "#str_swf_disabled";
			}
			// SRS - Added support for displaying borderless modes
			else if( fullscreen == -1 )
			{
				return "Borderless Window";
			}
			else if( fullscreen == -2 )
			{
				return "Borderless Fullscreen";
			}
			// SRS end
			if( fullscreen < 0 || vidmode < 0 || vidmode >= modeList.Num() )
			{
				return "???";
			}
			if( modeList[vidmode].displayHz == 60 )
			{
				return va( "%4i x %4i", modeList[vidmode].width, modeList[vidmode].height );
			}
			else
			{
				return va( "%4i x %4i @ %dhz", modeList[vidmode].width, modeList[vidmode].height, modeList[vidmode].displayHz );
			}
		}

		case SYSTEM_FIELD_FRAMERATE:
			return va( "%d FPS", com_engineHz.GetInteger() );

		case SYSTEM_FIELD_VSYNC:
			if( r_swapInterval.GetInteger() == 1 )
			{
				return "#str_swf_smart";
			}
			else if( r_swapInterval.GetInteger() == 2 )
			{
				return "#str_swf_enabled";
			}
			else
			{
				return "#str_swf_disabled";
			}

		case SYSTEM_FIELD_REFLEX:
		{
			if( !R_StreamlineBuilt() )
			{
				return "Not in this build";
			}
			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				return "DirectX 12 only";
			}
			static const char* modes[] = { "#str_swf_disabled", "#str_swf_enabled", "On + Boost" };
			const int mode = idMath::ClampInt( 0, 2, r_reflex.GetInteger() );
			if( mode > 0 && !R_StreamlineActive() )
			{
				return ( mode == 2 ) ? "On + Boost after restart" : "On after restart";
			}
			if( mode == 0 && r_frameGen.GetInteger() >= 2 && R_FrameGenLoaded() )
			{
				return "On for Frame Generation";
			}
			return modes[mode];
		}
		case SYSTEM_FIELD_FRAME_GEN:
		{
			if( !R_StreamlineBuilt() )
			{
				return "Not in this build";
			}
			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				return "DirectX 12 only";
			}
			const int multiplier = r_frameGen.GetInteger();
			if( multiplier < 2 )
			{
				return "#str_swf_disabled";
			}
			if( !R_FrameGenRequested() )
			{
				return va( "%dx after restart", multiplier );
			}
			if( !R_FrameGenLoaded() )
			{
				return "Not available";
			}
			if( r_antiAliasing.GetInteger() != ANTI_ALIASING_TAA )
			{
				return "Needs TAA or DLSS";
			}
			return va( "%dx", multiplier );
		}
		case SYSTEM_FIELD_HDR_OUTPUT:
			if( !idStr::Icmp( r_graphicsAPI.GetString(), "vulkan" ) )
			{
				return "DirectX 12 only";
			}
			if( r_hdrOutput.GetBool() )
			{
				if( R_HDROutput() )
				{
					return "#str_swf_enabled";
				}
				return R_HDRDisplayIsHDR() ? "On after restart" : "Turn on Windows HDR";
			}
			return R_HDROutput() ? "Off after restart" : "#str_swf_disabled";

		case SYSTEM_FIELD_ANTIALIASING:
		{
			if( r_antiAliasing.GetInteger() == 0 )
			{
				return "#str_swf_disabled";
			}

#if ID_MSAA
			static const int numValues = 5;
			static const char* values[numValues] =
			{
				"None",
				"TAA",
				"TAA + SMAA 1X",
				"MSAA 2X",
				"MSAA 4X",
			};

			compile_time_assert( numValues == ( ANTI_ALIASING_MSAA_4X + 1 ) );
#else
			static const int numValues = 3;
			static const char* values[numValues] =
			{
				"None",
				"SMAA",
				"TAA"
			};

			compile_time_assert( numValues == ( ANTI_ALIASING_TAA + 1 ) );
#endif

			return values[ r_antiAliasing.GetInteger() ];
		}
		case SYSTEM_FIELD_DLSS:
		{
			switch( R_DLSSMenuState() )
			{
				case 1:
					return "Not in this build";
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not available";
			}
			if( !r_useDLSS.GetBool() )
			{
				return "#str_swf_disabled";
			}
			static const char* modes[] = { "DLAA", "Quality", "Balanced", "Performance", "Ultra Performance" };
			return modes[ idMath::ClampInt( 0, 4, r_dlssMode.GetInteger() ) ];
		}
		case SYSTEM_FIELD_DLSS_RR:
		{
			switch( R_DLSSRRMenuState() )
			{
				case 1:
					return "Not in this build";
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not available";
			}
			if( !r_useDLSS.GetBool() )
			{
				return "Needs DLSS";
			}
			return r_dlssRR.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_RT_SHADOWS:
		{
			switch( R_RTShadowsMenuState() )
			{
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not supported";
			}
			return r_rtShadows.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_RT_REFLECTIONS:
		{
			switch( R_RTShadowsMenuState() )
			{
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not supported";
			}
			return r_rtReflections.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_RT_AO:
		{
			switch( R_RTShadowsMenuState() )
			{
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not supported";
			}
			return r_rtao.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_RT_GI:
		{
			switch( R_RTShadowsMenuState() )
			{
				case 2:
					return "DirectX 12 only";
				case 3:
					return "Not supported";
			}
			return r_rtgi.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_RT_SHADOW_SOFTNESS:
		{
			const int radius = idMath::Ftoi( r_rtShadowsLightRadius.GetFloat() );
			if( radius <= 0 )
			{
				return "Hard";
			}
			if( radius <= 2 )
			{
				return "Slight";
			}
			if( radius <= 4 )
			{
				return "Soft";
			}
			return "Very Soft";
		}
		case SYSTEM_FIELD_VOLUMETRIC_FOG:
		{
			static const char* levels[] = { "#str_swf_disabled", "Light", "Medium", "Heavy" };
			return levels[ R_VolumetricFogMenuLevel() ];
		}
		case SYSTEM_FIELD_SHADOW_DENOISE:
		{
			return r_rtShadowsDenoise.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_CONTACT_SHADOWS:
		{
			static const char* levels[] = { "#str_swf_disabled", "Short", "Medium", "Long" };
			return levels[ R_ContactShadowsMenuLevel() ];
		}
		case SYSTEM_FIELD_LIGHT_SIZE:
		{
			return ( r_areaLightRadius.GetFloat() != 0.0f ) ? "Match Shadows" : "Point";
		}
		case SYSTEM_FIELD_FOG_VOLUMES:
		{
			if( !r_volumetricFog.GetBool() )
			{
				return "Needs Volumetric Fog";
			}
			static const char* levels[] = { "#str_swf_disabled", "Light", "Medium", "Heavy" };
			return levels[ R_FogVolumesMenuLevel() ];
		}
		case SYSTEM_FIELD_DECAL_DETAIL:
		{
			return r_decalDetail.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_WETNESS:
		{
			static const char* levels[] = { "Dry", "Damp", "Wet", "Soaked" };
			return levels[ R_WetnessMenuLevel() ];
		}
		case SYSTEM_FIELD_CLEAR_COAT:
		{
			return ( r_clearCoat.GetFloat() > 0.0f ) ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_GLASS_REFRACTION:
		{
			return r_glassRefraction.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_AMBIENT_DUST:
		{
			if( !r_volumetricFog.GetBool() )
			{
				return "Needs Volumetric Fog";
			}
			return r_ambientDust.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_SOFT_PARTICLES:
		{
			return r_softParticles.GetBool() ? "#str_swf_enabled" : "#str_swf_disabled";
		}
		case SYSTEM_FIELD_PARTICLE_TINT:
		{
			if( !r_volumetricFog.GetBool() )
			{
				return "Needs Volumetric Fog";
			}
			static const char* levels[] = { "#str_swf_disabled", "Subtle", "Medium", "Strong" };
			return levels[ R_ParticleTintMenuLevel() ];
		}
		case SYSTEM_FIELD_PARALLAX:
		{
			static const char* levels[] = { "#str_swf_disabled", "Subtle", "Normal", "Deep" };
			return levels[ R_ParallaxMenuLevel() ];
		}
		case SYSTEM_FIELD_SPECULAR_AA:
		{
			static const char* levels[] = { "#str_swf_disabled", "Normal", "Strong" };
			return levels[ R_SpecularAAMenuLevel() ];
		}
		case SYSTEM_FIELD_TONEMAP:
		{
			static const char* curves[] = { "Default", "AgX", "Neutral" };
			return curves[ idMath::ClampInt( 0, 2, r_tonemap.GetInteger() ) ];
		}
		case SYSTEM_FIELD_BLOOM:
		{
			static const char* levels[] = { "#str_swf_disabled", "Subtle", "Medium", "Strong" };
			return levels[ R_BloomMenuLevel() ];
		}
		case SYSTEM_FIELD_RENDERMODE:
		{
			static const int numValues = 10;
			static const char* values[numValues] =
			{
				"Doom 3",
				"2-bit",
				"2-bit Hi",
				"Commodore 64",
				"Commodore 64 Hi",
				"Amstrad CPC 6128",
				"Amstrad CPC 6128 Hi",
				"Sega Genesis",
				"Sega Genesis Highres",
				"Sony PSX",
			};

			compile_time_assert( numValues == ( RENDERMODE_PSX + 1 ) );

			return values[ r_renderMode.GetInteger() ];
		}
		case SYSTEM_FIELD_FILMIC_POSTFX:
			if( r_useFilmicPostFX.GetInteger() > 0 )
			{
				return "#str_swf_enabled";
			}
			else
			{
				return "#str_swf_disabled";
			}

		case SYSTEM_FIELD_CRT_POSTFX:
		{
			static const int numValues = 4;
			static const char* values[numValues] =
			{
				"#str_swf_disabled",
				"Mattias",
				"Newpixie",
				"Advanced",
			};

			return values[ r_useCRTPostFX.GetInteger() ];
		}

		//case SYSTEM_FIELD_LODBIAS:
		//	return LinearAdjust( r_lodBias.GetFloat(), -1.0f, 1.0f, 0.0f, 100.0f );

		case SYSTEM_FIELD_SSAO:
			if( r_useSSAO.GetInteger() == 1 )
			{
				return "#str_swf_enabled";
			}
			else
			{
				return "#str_swf_disabled";
			}

		case SYSTEM_FIELD_BLOOD_REFLECTIONS:
			if( r_useSSR.GetInteger() == 1 )
			{
				return "Dynamic (SSR)";
			}
			else
			{
				return "Static";
			}

		case SYSTEM_FIELD_AMBIENT_BRIGHTNESS:
			return LinearAdjust( r_forceAmbient.GetFloat(), 0.0f, 1.0f, 0.0f, 100.0f );

		case SYSTEM_FIELD_BRIGHTNESS:
			return LinearAdjust( r_exposure.GetFloat(), 0.0f, 1.0f, 0.0f, 100.0f );

		case SYSTEM_FIELD_VOLUME:
		{
			return 100.0f * Square( 1.0f - ( s_volume_dB.GetFloat() / DB_SILENCE ) );
		}
	}
	return false;
}

/*
========================
idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::IsDataChanged
========================
*/
bool idMenuScreen_Shell_SystemOptions::idMenuDataSource_SystemSettings::IsDataChanged() const
{
	if( idStr::Icmp( r_graphicsAPI.GetString(), originalRenderAPI ) != 0 )
	{
		return true;
	}

	// fork: the swap chain format is chosen at start up
	if( originalHDROutput != r_hdrOutput.GetInteger() )
	{
		return true;
	}

	if( originalFramerate != com_engineHz.GetInteger() )
	{
		return true;
	}

	if( originalAntialias != r_antiAliasing.GetInteger() )
	{
		return true;
	}

	if( originalVsync != r_swapInterval.GetInteger() )
	{
		return true;
	}

	if( originalRenderMode != r_renderMode.GetInteger() )
	{
		return true;
	}

	if( originalAmbientBrightness != r_forceAmbient.GetFloat() )
	{
		return true;
	}

	if( originalSSAO != r_useSSAO.GetInteger() )
	{
		return true;
	}

	if( originalBloodReflections != r_useSSR.GetInteger() )
	{
		return true;
	}

	if( originalPostProcessing != r_useFilmicPostFX.GetInteger() )
	{
		return true;
	}

	if( originalCRTPostFX != r_useCRTPostFX.GetInteger() )
	{
		return true;
	}

	if( originalUseDLSS != r_useDLSS.GetInteger() || originalDLSSMode != r_dlssMode.GetInteger() || originalDLSSRR != r_dlssRR.GetInteger() ||
			originalRTShadows != r_rtShadows.GetInteger() || originalRTReflections != r_rtReflections.GetInteger() || originalRTAO != r_rtao.GetInteger() || originalRTGI != r_rtgi.GetInteger() || originalHDROutput != r_hdrOutput.GetInteger() || originalRTShadowSoftness != r_rtShadowsLightRadius.GetFloat() ||
			originalVolumetricFog != r_volumetricFog.GetInteger() || originalVolumetricFogDensity != r_volumetricFogDensity.GetFloat() ||
			originalAmbientDust != r_ambientDust.GetInteger() || originalSoftParticles != r_softParticles.GetInteger() ||
			originalParticleTint != r_particleEnvTint.GetFloat() ||
			originalParallax != r_parallaxOcclusion.GetInteger() || originalParallaxScale != r_parallaxDerivedScale.GetFloat() ||
			originalSpecularAA != r_specularAA.GetFloat() ||
			originalTonemap != r_tonemap.GetInteger() || originalBloom != r_bloom.GetFloat() ||
			originalReflex != r_reflex.GetInteger() || originalFrameGen != r_frameGen.GetInteger() ||
			originalShadowDenoise != r_rtShadowsDenoise.GetInteger() || originalContactShadows != r_contactShadows.GetFloat() ||
			originalLightSize != r_areaLightRadius.GetFloat() || originalFogVolumes != r_volumetricFogVolumes.GetFloat() ||
			originalDecalDetail != r_decalDetail.GetInteger() || originalWetness != r_wetness.GetFloat() ||
			originalClearCoat != r_clearCoat.GetFloat() || originalGlassRefraction != r_glassRefraction.GetInteger() )
	{
		return true;
	}

	if( originalBrightness != r_exposure.GetFloat() )
	{
		return true;
	}

	if( originalVolume != s_volume_dB.GetFloat() )
	{
		return true;
	}

	return false;
}

// RB begin
void idMenuWidget_SystemOptionsList::Update()
{
	if( GetSWFObject() == NULL )
	{
		return;
	}

	idSWFScriptObject& root = GetSWFObject()->GetRootObject();

	if( !BindSprite( root ) )
	{
		return;
	}

	//idLib::Printf( "SystemOptionsList::Update( offset = %i )\n", GetViewOffset() );

	// clear old sprites and rebuild the options
	for( int childIndex = 0; childIndex < GetTotalNumberOfOptions(); ++childIndex )
	{
		idMenuWidget& child = GetChildByIndex( childIndex );

		child.ClearSprite();
	}

	for( int optionIndex = 0; optionIndex < GetNumVisibleOptions(); ++optionIndex )
	{
		if( optionIndex >= children.Num() )
		{
			// not enough children
			idSWFSpriteInstance* item = GetSprite()->GetScriptObject()->GetNestedSprite( va( "item%d", optionIndex ) );
			if( item != NULL )
			{
				item->SetVisible( false );
				continue;
			}
		}

		// account view offset and total number of options
		const int childIndex = ( GetViewOffset() + optionIndex ) % GetTotalNumberOfOptions();
		idMenuWidget& child = GetChildByIndex( childIndex );

		child.SetSpritePath( GetSpritePath(), va( "item%d", optionIndex ) );
		if( child.BindSprite( root ) )
		{
			if( optionIndex >= GetTotalNumberOfOptions() )
			{
				child.ClearSprite();
				continue;
			}

			child.Update();

			if( optionIndex == focusIndex )
			{
				child.SetState( WIDGET_STATE_SELECTING );
			}
			else
			{
				child.SetState( WIDGET_STATE_NORMAL );
			}
		}
	}

	idSWFSpriteInstance* const upSprite = GetSprite()->GetScriptObject()->GetSprite( "upIndicator" );
	if( upSprite != NULL )
	{
		upSprite->SetVisible( GetViewOffset() > 0 );
	}

	idSWFSpriteInstance* const downSprite = GetSprite()->GetScriptObject()->GetSprite( "downIndicator" );
	if( downSprite != NULL )
	{
		downSprite->SetVisible( GetViewOffset() + GetNumVisibleOptions() < GetTotalNumberOfOptions() );
	}
}

void idMenuWidget_SystemOptionsList::Scroll( const int scrollAmount, const bool wrapAround )
{
	if( GetTotalNumberOfOptions() == 0 )
	{
		return;
	}

	int newIndex, newOffset;

	// RB: always wrap around
	CalculatePositionFromIndexDelta( newIndex, newOffset, GetViewIndex(), GetViewOffset(), GetNumVisibleOptions(), GetTotalNumberOfOptions(), scrollAmount, IsWrappingAllowed(), true ); //wrapAround );

	//int oldViewIndex = GetViewIndex();
	//int oldViewOffset = GetViewOffset();
	int oldFocusIndex = GetFocusIndex();

	if( newOffset != GetViewOffset() )
	{
		SetViewOffset( newOffset );
		if( menuData != NULL )
		{
			menuData->PlaySound( GUI_SOUND_FOCUS );
		}

		// RB: HACK and I don't like it.
		// focusIndex is used here for the visible state and not for event handling.
		focusIndex = newIndex;
		Update();
		focusIndex = oldFocusIndex;
	}

	if( newIndex != GetViewIndex() )
	{
		SetViewIndex( newIndex );

		// trigger focus/unfocus sprite actions
		SetFocusIndex( newIndex );// - newOffset );
	}

	//idLib::Printf( "scroll = %i, index = %i -> %i, offset = %i -> %i, focus = %i -> %i\n", scrollAmount, oldViewIndex, newIndex, oldViewOffset, newOffset, oldFocusIndex, GetFocusIndex() );
}
// RB end

