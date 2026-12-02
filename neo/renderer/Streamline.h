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

#ifndef __RENDERER_STREAMLINE_H__
#define __RENDERER_STREAMLINE_H__

/*
fork: NVIDIA Reflex and DLSS Frame Generation through NVIDIA Streamline (DX12 only).

Optional twice over: the engine is built with it only when USE_STREAMLINE points CMake at the
user's own Streamline SDK (sys/win32/win_streamline.cpp is the only file that sees its headers;
none of it is in this repository), and Streamline is loaded at run time only when r_reflex or
r_frameGen asks for it, from signed DLLs next to the executable.

Frame tracking. Streamline matches everything about a frame by its index: Reflex and latency
markers, camera constants, tagged images and the present. The game simulates frame N on the
game thread while the main thread renders the commands frame N-1 built (com_smp 1), so:
	SL_SimulationStart / SL_SimulationEnd	frame N, around the game frame
	SL_CommandsTaken						the commands about to be rendered belong to frame N-1
											(com_smp 1) or N (com_smp 0)
	SL_RenderStart / SL_RenderEnd			around the back end, which tags that frame's images
	SL_PresentStart / SL_PresentEnd			around the swap chain present of the last rendered frame
*/

struct ID3D12Device;
namespace nvrhi
{
class ICommandList;
class ITexture;
}

// the main view's frame generation inputs, all for the frame being rendered
struct slViewInputs_t
{
	nvrhi::ITexture*	depth = nullptr;			// standard depth, 0 = near
	nvrhi::ITexture*	motionVectors = nullptr;	// current to previous, in render pixels (the DLSS convention)
	nvrhi::ITexture*	hudless = nullptr;			// the final image before any GUI, like the back buffer
	int					renderX = 0;				// the 3D view's area in the depth and motion vector images
	int					renderY = 0;
	int					renderWidth = 0;
	int					renderHeight = 0;
	float				viewToClip[16];				// unjittered, OpenGL layout (= Streamline's row-major)
	float				clipToPrevClip[16];			// row-major, row vectors
	float				jitterX = 0.0f;				// in render pixels, DLSS convention
	float				jitterY = 0.0f;
	float				cameraPos[3];
	float				cameraUp[3];
	float				cameraRight[3];
	float				cameraForward[3];
	float				zNear = 1.0f;
	float				zFar = 100000.0f;
	float				fovY = 1.0f;				// radians
	float				aspect = 1.0f;
	bool				reset = false;				// no history: a cut, teleport or first frame
};

#if defined( USE_STREAMLINE )

bool		SL_Init();								// before the D3D12 device and swap chain exist
void		SL_Shutdown();							// before they are destroyed
bool		SL_IsActive();
bool		SL_FrameGenLoaded();					// the swap chain must go through Streamline's
bool		SL_FrameGenRequested();					// r_frameGen was on at startup (loaded, or this GPU lacks it)
bool		SL_UpgradeInterface( void** iface );	// factory or device -> Streamline proxy
bool		SL_GetNativeInterface( void* proxy, void** native );
void		SL_SetDevice( ID3D12Device* device );
void		SL_BeforeSwapChainChange();				// frame generation off before a resize or mode switch
void		SL_PauseFrameGen( int presents );		// off for the next presents (a screenshot's extra ones)

void		SL_SimulationStart();
void		SL_SimulationEnd();
void		SL_CommandsTaken( bool smp );
void		SL_RenderStart();
void		SL_RenderEnd();
void		SL_SetViewInputs( nvrhi::ICommandList* commandList, const slViewInputs_t& inputs );
void		SL_PresentStart();
void		SL_PresentEnd();

bool		SL_IsPCLatencyPing( unsigned int msg );
void		SL_PCLatencyPing();
int			SL_FrameGenMultiplier();				// frames shown per rendered frame now, 1 = off

#else

inline bool	SL_Init()
{
	return false;
}
inline void	SL_Shutdown() {}
inline bool	SL_IsActive()
{
	return false;
}
inline bool	SL_FrameGenLoaded()
{
	return false;
}
inline bool	SL_FrameGenRequested()
{
	return false;
}
inline bool	SL_UpgradeInterface( void** )
{
	return false;
}
inline bool	SL_GetNativeInterface( void*, void** )
{
	return false;
}
inline void	SL_SetDevice( ID3D12Device* ) {}
inline void	SL_BeforeSwapChainChange() {}
inline void	SL_PauseFrameGen( int ) {}
inline void	SL_SimulationStart() {}
inline void	SL_SimulationEnd() {}
inline void	SL_CommandsTaken( bool ) {}
inline void	SL_RenderStart() {}
inline void	SL_RenderEnd() {}
inline void	SL_SetViewInputs( nvrhi::ICommandList*, const slViewInputs_t& ) {}
inline void	SL_PresentStart() {}
inline void	SL_PresentEnd() {}
inline bool	SL_IsPCLatencyPing( unsigned int )
{
	return false;
}
inline void	SL_PCLatencyPing() {}
inline int	SL_FrameGenMultiplier()
{
	return 1;
}

#endif

#endif // !__RENDERER_STREAMLINE_H__
