//========= Portal 2 port: optional Vulkan (DXVK-native) renderer for togl =========//
//
// togl normally runs Direct3D 9 on OpenGL. When built with DXVK_BRIDGE (Linux build.py,
// see AGENTS.md), it can instead forward D3D9 calls to DXVK-native (libdxvk_d3d9.so), which
// renders with Vulkan. The SDL window (appframework/sdlmgr.cpp), togl (dxabstract.cpp) and the
// engine window title all ask this function, so they always agree.
//
//   -vulkan   use Vulkan
//   -opengl   force OpenGL (overrides renderer.txt)
//   otherwise the first line of portal2/cfg/renderer.txt ("vulkan" / "opengl", relative to
//   the game directory) decides; OpenGL is the default.
//
//==================================================================================//
#ifndef TOGL_VULKANRENDERER_H
#define TOGL_VULKANRENDERER_H

#ifdef DXVK_BRIDGE
#include <stdio.h>
#include <string.h>
#include "tier0/icommandline.h"
#endif

inline bool TOGL_UseVulkanRenderer()
{
#ifdef DXVK_BRIDGE
	if ( CommandLine()->FindParm( "-vulkan" ) )
		return true;
	if ( CommandLine()->FindParm( "-opengl" ) )
		return false;
	bool bVulkan = false;
	if ( FILE *f = fopen( "portal2/cfg/renderer.txt", "r" ) )
	{
		char buf[32] = {};
		bVulkan = ( fgets( buf, sizeof( buf ), f ) && strncmp( buf, "vulkan", 6 ) == 0 );
		fclose( f );
	}
	return bVulkan;
#else
	return false;
#endif
}

#endif // TOGL_VULKANRENDERER_H
