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

// fork: Streamline's own check that sl.interposer.dll is signed by NVIDIA (a Windows signature and
// NVIDIA's embedded certificate), from the user's Streamline SDK. It is built on its own, without the
// engine's precompiled header, because sl_security.h switches Windows to its UNICODE API.

#include <sl_security.h>

#pragma comment( lib, "wintrust.lib" )
#pragma comment( lib, "crypt32.lib" )

bool SL_VerifySignature( const wchar_t* path )
{
	return sl::security::verifyEmbeddedSignature( path );
}
