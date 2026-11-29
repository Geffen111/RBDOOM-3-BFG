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

// Shadow atlas interaction that also traces a shadow ray against the ray traced scene.
// Compiled with shader model 6.5 (inline ray queries) from shaders_rt.cfg; the shader model 6.0
// build of interactionSM.ps.hlsl stays unchanged for everything else.

#define USE_SHADOW_ATLAS 1
#define USE_RAYTRACED_SHADOWS 1

#include "interactionSM.ps.hlsl"
