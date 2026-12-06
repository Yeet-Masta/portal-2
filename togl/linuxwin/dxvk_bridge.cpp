// Compiles against DXVK-native's d3d9.h in its own translation unit so there are
// zero header/type collisions with Valve's togl/dxabstract.h.

#include "dxvk_bridge.h"

#include <d3d9.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <string>

typedef ::IDirect3D9 *(*PFN_Direct3DCreate9)(UINT);
typedef void (*PFN_DxvkGetCompilerProgress)(void *, uint64_t *, uint64_t *);

static void *s_dxvkLib = nullptr;
static PFN_Direct3DCreate9 s_pfnDirect3DCreate9 = nullptr;
// Optional: only exported by a patched DXVK (the macOS fork's precompile screen).
// Stock DXVK-native lacks it; the bridge then skips DXVK_PRECOMPILE_SCREEN.
static PFN_DxvkGetCompilerProgress s_pfnGetCompilerProgress = nullptr;

static bool EnsureDxvkLoaded() {
	if ( s_pfnDirect3DCreate9 )
		return true;

#ifdef __APPLE__
	// Ensure MoltenVK/DXVK defaults match start-vulkan.sh when launched from Portal 2.app or start-test.sh
	setenv( "VK_ICD_FILENAMES", "/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json", 0 );
	setenv( "MVK_CONFIG_USE_MTLHEAP", "0", 0 );
	setenv( "MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION", "1", 0 );
#endif
	// togl hands DXVK an SDL_Window* as the HWND, so DXVK-native must use its SDL2 WSI
	// (a DXVK built with several WSI backends would otherwise pick one itself).
	setenv( "DXVK_WSI_DRIVER", "SDL2", 0 );
	setenv( "DXVK_LOG_LEVEL", "warn", 0 );
	setenv( "DXVK_LOG_PATH", "none", 0 );

	// Look next to libtogl first (game/bin/), then relative to the game directory (cwd).
	std::string selfDir;
	Dl_info info;
	if ( dladdr( reinterpret_cast<void *>( &EnsureDxvkLoaded ), &info ) && info.dli_fname ) {
		selfDir = info.dli_fname;
		size_t slash = selfDir.rfind( '/' );
		selfDir = ( slash == std::string::npos ) ? std::string() : selfDir.substr( 0, slash + 1 );
	}
	const std::string candidates[] = {
		selfDir.empty() ? std::string() : selfDir + DXVK_BRIDGE_LIBNAME,
		"bin/" DXVK_BRIDGE_LIBNAME,
		"./bin/" DXVK_BRIDGE_LIBNAME,
		DXVK_BRIDGE_LIBNAME,
#ifndef __APPLE__
		"libdxvk_d3d9.so.0",
#endif
	};
	for ( const std::string &path : candidates ) {
		if ( path.empty() )
			continue;
		s_dxvkLib = dlopen( path.c_str(), RTLD_NOW );
		if ( s_dxvkLib ) {
			fprintf( stderr, "[DXVK-Bridge] Loaded %s\n", path.c_str() );
			break;
		}
	}
	if ( !s_dxvkLib ) {
		fprintf( stderr, "[DXVK-Bridge] Failed to dlopen " DXVK_BRIDGE_LIBNAME ": %s\n", dlerror() );
		return false;
	}
	s_pfnDirect3DCreate9 = reinterpret_cast<PFN_Direct3DCreate9>( dlsym( s_dxvkLib, "Direct3DCreate9" ) );
	if ( !s_pfnDirect3DCreate9 ) {
		fprintf( stderr, "[DXVK-Bridge] dlsym(Direct3DCreate9) failed: %s\n", dlerror() );
		return false;
	}
	s_pfnGetCompilerProgress = reinterpret_cast<PFN_DxvkGetCompilerProgress>( dlsym( s_dxvkLib, "DxvkGetCompilerProgress" ) );
	if ( !s_pfnGetCompilerProgress )
		dlerror(); // optional export: clear the error
	return true;
}

static inline RECT ToVkRect( const DxvkRect &r ) {
	RECT out;
	out.left = r.left;
	out.top = r.top;
	out.right = r.right;
	out.bottom = r.bottom;
	return out;
}

static inline D3DBOX ToVkBox( const DxvkBox &b ) {
	D3DBOX out;
	out.Left = b.left;
	out.Top = b.top;
	out.Right = b.right;
	out.Bottom = b.bottom;
	out.Front = b.front;
	out.Back = b.back;
	return out;
}

// Bidirectional D3DFORMAT translation between Valve's POSIX/togl enum (imageformat_declarations.h)
// and standard DirectX 9 / DXVK D3DFORMAT values.
static D3DFORMAT ToglFmtToVk( uint32_t f ) {
	switch ( f ) {
		case 0:  return D3DFMT_INDEX16;
		case 1:  return D3DFMT_D16;
		case 2:  return D3DFMT_D24S8;
		case 3:  return D3DFMT_A8R8G8B8;
		case 4:  return D3DFMT_A4R4G4B4;
		case 5:  return D3DFMT_X8R8G8B8;
		case 6:  return D3DFMT_R5G6B5;
		case 7:  return D3DFMT_X1R5G5B5;
		case 8:  return D3DFMT_A1R5G5B5;
		case 9:  return D3DFMT_L8;
		case 10: return D3DFMT_A8L8;
		case 11: return D3DFMT_A8;
		case 12: return D3DFMT_DXT1;
		case 13: return D3DFMT_DXT3;
		case 14: return D3DFMT_DXT5;
		case 15: return D3DFMT_V8U8;
		case 16: return D3DFMT_Q8W8V8U8;
		case 17: return D3DFMT_X8L8V8U8;
		case 18: return D3DFMT_A16B16G16R16F;
		case 19: return D3DFMT_A16B16G16R16;
		case 20: return D3DFMT_R32F;
		case 21: return D3DFMT_A32B32G32R32F;
		case 22: return D3DFMT_R8G8B8;
		case 23: return D3DFMT_D24X4S4;
		case 24: return D3DFMT_A8;
		case 25: return D3DFMT_R5G6B5;
		case 26: return D3DFMT_D15S1;
		case 27: return D3DFMT_D24X8;
		case 28: return D3DFMT_VERTEXDATA;
		case 29: return D3DFMT_INDEX32;
		case 30: return D3DFMT_D24FS8;
		case 31: return D3DFMT_A8B8G8R8;
		case 32: return D3DFMT_P8;
		case 33: return D3DFMT_G16R16F;
		case 34: return D3DFMT_G32R32F;
		case 35: return D3DFMT_X8B8G8R8;
		case 36: return D3DFMT_A2B10G10R10;
		case 37: return D3DFMT_A2R10G10B10;
		case 38: return D3DFMT_R16F;
		case 39: return D3DFMT_D32;
		case 0x5a544e49: return static_cast<D3DFORMAT>( 0x5a544e49 ); // INTZ
		case 0x5a574152: return static_cast<D3DFORMAT>( 0x5a574152 ); // RAWZ
		case 0x4c4c554e: return static_cast<D3DFORMAT>( 0x4c4c554e ); // NULL
		case 0x36314644: return static_cast<D3DFORMAT>( 0x36314644 ); // DF16
		case 0x34324644: return static_cast<D3DFORMAT>( 0x34324644 ); // DF24
		case 0x32495441: return static_cast<D3DFORMAT>( 0x32495441 ); // ATI2
		case 0x31495441: return static_cast<D3DFORMAT>( 0x31495441 ); // ATI1
		case 0x31495442: return D3DFMT_UNKNOWN;
		default: return static_cast<D3DFORMAT>( f );
	}
}

static uint32_t VkFmtToTogl( D3DFORMAT f ) {
	switch ( static_cast<uint32_t>( f ) ) {
		case D3DFMT_INDEX16:         return 0;
		case D3DFMT_D16:             return 1;
		case D3DFMT_D24S8:           return 2;
		case D3DFMT_A8R8G8B8:        return 3;
		case D3DFMT_A4R4G4B4:        return 4;
		case D3DFMT_X8R8G8B8:        return 5;
		case D3DFMT_R5G6B5:          return 25;
		case D3DFMT_X1R5G5B5:        return 7;
		case D3DFMT_A1R5G5B5:        return 8;
		case D3DFMT_L8:              return 9;
		case D3DFMT_A8L8:            return 10;
		case D3DFMT_DXT1:            return 12;
		case D3DFMT_DXT3:            return 13;
		case D3DFMT_DXT5:            return 14;
		case D3DFMT_V8U8:            return 15;
		case D3DFMT_Q8W8V8U8:        return 16;
		case D3DFMT_X8L8V8U8:        return 17;
		case D3DFMT_A16B16G16R16F:   return 18;
		case D3DFMT_A16B16G16R16:    return 19;
		case D3DFMT_R32F:            return 20;
		case D3DFMT_A32B32G32R32F:   return 21;
		case D3DFMT_R8G8B8:          return 22;
		case D3DFMT_D24X4S4:         return 23;
		case D3DFMT_A8:              return 24;
		case D3DFMT_D15S1:           return 26;
		case D3DFMT_D24X8:           return 27;
		case D3DFMT_VERTEXDATA:      return 28;
		case D3DFMT_INDEX32:         return 29;
		case D3DFMT_D24FS8:          return 30;
		case D3DFMT_A8B8G8R8:        return 31;
		case D3DFMT_P8:              return 32;
		case D3DFMT_G16R16F:         return 33;
		case D3DFMT_G32R32F:         return 34;
		case D3DFMT_X8B8G8R8:        return 35;
		case D3DFMT_A2B10G10R10:     return 36;
		case D3DFMT_A2R10G10B10:     return 37;
		case D3DFMT_R16F:            return 38;
		case D3DFMT_D32:             return 39;
		case D3DFMT_UNKNOWN:         return 0x31495442;
		default: return static_cast<uint32_t>( f );
	}
}

static inline uint32_t ToglAddressToVk( uint32_t v ) {
	switch ( v ) {
		case 0: return D3DTADDRESS_WRAP;
		case 1: return D3DTADDRESS_CLAMP;
		case 2: return D3DTADDRESS_BORDER;
		default: return v;
	}
}

static inline D3DPRESENT_PARAMETERS ToVkPP( const DxvkPresentParams &p ) {
	D3DPRESENT_PARAMETERS out = {};
	out.BackBufferWidth = p.backBufferWidth;
	out.BackBufferHeight = p.backBufferHeight;
	out.BackBufferFormat = ToglFmtToVk( p.backBufferFormat );
	out.BackBufferCount = p.backBufferCount;
	out.MultiSampleType = static_cast<D3DMULTISAMPLE_TYPE>( p.multiSampleType );
	out.MultiSampleQuality = p.multiSampleQuality;
	out.SwapEffect = static_cast<D3DSWAPEFFECT>( p.swapEffect );
	out.hDeviceWindow = static_cast<HWND>( p.hDeviceWindow );
	out.Windowed = p.windowed ? TRUE : FALSE;
	out.EnableAutoDepthStencil = p.enableAutoDepthStencil ? TRUE : FALSE;
	out.AutoDepthStencilFormat = ToglFmtToVk( p.autoDepthStencilFormat );
	out.Flags = p.flags;
	out.FullScreen_RefreshRateInHz = p.fullScreenRefreshRate;
	out.PresentationInterval = p.presentationInterval;
	return out;
}

static inline uint32_t SanitizeUsage( uint32_t usage ) {
	// Strip Valve's togl-only fake D3DUSAGE_TEXTURE_SRGB (0x80000000)
	return usage & ~0x80000000u;
}

extern "C" {

void *DxvkBridge_Create9( uint32_t sdkVersion ) {
	if ( !EnsureDxvkLoaded() )
		return nullptr;
	return s_pfnDirect3DCreate9( sdkVersion ? sdkVersion : D3D_SDK_VERSION );
}

void DxvkBridge_AddRef( void *pObj ) {
	if ( pObj )
		static_cast<::IUnknown *>( pObj )->AddRef();
}

uint32_t DxvkBridge_Release( void *pObj ) {
	if ( !pObj )
		return 0;
	return static_cast<::IUnknown *>( pObj )->Release();
}

uint32_t DxvkBridge_GetAdapterCount( void *pD3D9 ) {
	return static_cast<::IDirect3D9 *>( pD3D9 )->GetAdapterCount();
}

static void CopyCaps( const D3DCAPS9 &c, DxvkCaps *o ) {
	o->DeviceType = static_cast<uint32_t>( c.DeviceType );
	o->Caps = c.Caps;
	o->Caps2 = c.Caps2;
	o->CursorCaps = c.CursorCaps;
	o->DevCaps = c.DevCaps;
	o->PrimitiveMiscCaps = c.PrimitiveMiscCaps;
	o->RasterCaps = c.RasterCaps;
	o->TextureCaps = c.TextureCaps;
	o->TextureFilterCaps = c.TextureFilterCaps;
	o->MaxTextureWidth = c.MaxTextureWidth;
	o->MaxTextureHeight = c.MaxTextureHeight;
	o->MaxVolumeExtent = c.MaxVolumeExtent;
	o->MaxTextureAspectRatio = c.MaxTextureAspectRatio;
	o->MaxAnisotropy = c.MaxAnisotropy;
	o->TextureOpCaps = c.TextureOpCaps;
	o->MaxTextureBlendStages = c.MaxTextureBlendStages;
	o->MaxSimultaneousTextures = c.MaxSimultaneousTextures;
	o->VertexProcessingCaps = c.VertexProcessingCaps;
	o->MaxActiveLights = c.MaxActiveLights;
	o->MaxUserClipPlanes = c.MaxUserClipPlanes;
	o->MaxVertexBlendMatrices = c.MaxVertexBlendMatrices;
	o->MaxVertexBlendMatrixIndex = c.MaxVertexBlendMatrixIndex;
	o->MaxPrimitiveCount = c.MaxPrimitiveCount;
	o->MaxStreams = c.MaxStreams;
	o->VertexShaderVersion = c.VertexShaderVersion;
	o->MaxVertexShaderConst = c.MaxVertexShaderConst;
	o->PixelShaderVersion = c.PixelShaderVersion;
	o->DevCaps2 = c.DevCaps2;
	o->PS20Caps_Caps = c.PS20Caps.Caps;
	o->PS20Caps_DynamicFlowControlDepth = c.PS20Caps.DynamicFlowControlDepth;
	o->PS20Caps_NumTemps = c.PS20Caps.NumTemps;
	o->PS20Caps_StaticFlowControlDepth = c.PS20Caps.StaticFlowControlDepth;
	o->PS20Caps_NumInstructionSlots = c.PS20Caps.NumInstructionSlots;
	o->NumSimultaneousRTs = c.NumSimultaneousRTs;
	o->MaxVertexShader30InstructionSlots = c.MaxVertexShader30InstructionSlots;
	o->MaxPixelShader30InstructionSlots = c.MaxPixelShader30InstructionSlots;
}

int32_t DxvkBridge_GetDeviceCaps( void *pD3D9, uint32_t adapter, uint32_t devType, DxvkCaps *pOut ) {
	D3DCAPS9 caps = {};
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->GetDeviceCaps( adapter, static_cast<D3DDEVTYPE>( devType ), &caps );
	if ( SUCCEEDED( hr ) && pOut )
		CopyCaps( caps, pOut );
	return hr;
}

int32_t DxvkBridge_DevGetDeviceCaps( void *pDev, DxvkCaps *pOut ) {
	D3DCAPS9 caps = {};
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->GetDeviceCaps( &caps );
	if ( SUCCEEDED( hr ) && pOut )
		CopyCaps( caps, pOut );
	return hr;
}

int32_t DxvkBridge_GetAdapterIdentifier( void *pD3D9, uint32_t adapter, uint32_t flags, DxvkAdapterIdent *pOut ) {
	D3DADAPTER_IDENTIFIER9 id = {};
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->GetAdapterIdentifier( adapter, flags, &id );
	if ( SUCCEEDED( hr ) && pOut ) {
		memcpy( pOut->driver, id.Driver, sizeof( pOut->driver ) );
		memcpy( pOut->description, id.Description, sizeof( pOut->description ) );
		memcpy( pOut->deviceName, id.DeviceName, sizeof( pOut->deviceName ) );
		pOut->driverVersionLow = id.DriverVersion.LowPart;
		pOut->driverVersionHigh = id.DriverVersion.HighPart;
		pOut->vendorId = id.VendorId;
		pOut->deviceId = id.DeviceId;
		pOut->subSysId = id.SubSysId;
		pOut->revision = id.Revision;
	}
	return hr;
}

int32_t DxvkBridge_CheckDeviceFormat( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t usage, uint32_t rtype, uint32_t checkFmt ) {
#ifdef __APPLE__
	// Reject NVIDIA NULL format (0x4c4c554e) on MoltenVK/Apple Silicon:
	// depth-only render passes with rt0=NULL + D16_UNORM fault Apple M1 GPU (0x10d).
	if ( checkFmt == 0x4c4c554e )
		return D3DERR_NOTAVAILABLE;
#endif
	return static_cast<::IDirect3D9 *>( pD3D9 )->CheckDeviceFormat(
		adapter, static_cast<D3DDEVTYPE>( devType ), ToglFmtToVk( adapterFmt ),
		SanitizeUsage( usage ), static_cast<D3DRESOURCETYPE>( rtype ), ToglFmtToVk( checkFmt ) );
}

uint32_t DxvkBridge_GetAdapterModeCount( void *pD3D9, uint32_t adapter, uint32_t fmt ) {
	return static_cast<::IDirect3D9 *>( pD3D9 )->GetAdapterModeCount( adapter, ToglFmtToVk( fmt ) );
}

int32_t DxvkBridge_EnumAdapterModes( void *pD3D9, uint32_t adapter, uint32_t fmt, uint32_t mode, DxvkDisplayMode *pOut ) {
	D3DDISPLAYMODE dm = {};
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->EnumAdapterModes( adapter, ToglFmtToVk( fmt ), mode, &dm );
	if ( SUCCEEDED( hr ) && pOut ) {
		pOut->width = dm.Width;
		pOut->height = dm.Height;
		pOut->refreshRate = dm.RefreshRate;
		pOut->format = VkFmtToTogl( dm.Format );
	}
	return hr;
}

int32_t DxvkBridge_CheckDeviceType( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t backFmt, int32_t windowed ) {
	return static_cast<::IDirect3D9 *>( pD3D9 )->CheckDeviceType(
		adapter, static_cast<D3DDEVTYPE>( devType ), ToglFmtToVk( adapterFmt ),
		ToglFmtToVk( backFmt ), windowed ? TRUE : FALSE );
}

int32_t DxvkBridge_GetAdapterDisplayMode( void *pD3D9, uint32_t adapter, DxvkDisplayMode *pOut ) {
	D3DDISPLAYMODE dm = {};
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->GetAdapterDisplayMode( adapter, &dm );
	if ( SUCCEEDED( hr ) && pOut ) {
		pOut->width = dm.Width;
		pOut->height = dm.Height;
		pOut->refreshRate = dm.RefreshRate;
		pOut->format = VkFmtToTogl( dm.Format );
	}
	return hr;
}

int32_t DxvkBridge_CheckDepthStencilMatch( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t rtFmt, uint32_t dsFmt ) {
	return static_cast<::IDirect3D9 *>( pD3D9 )->CheckDepthStencilMatch(
		adapter, static_cast<D3DDEVTYPE>( devType ), ToglFmtToVk( adapterFmt ),
		ToglFmtToVk( rtFmt ), ToglFmtToVk( dsFmt ) );
}

int32_t DxvkBridge_CheckDeviceMultiSampleType( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t surfFmt, int32_t windowed, uint32_t msType, uint32_t *pQualityLevels ) {
	DWORD q = 0;
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->CheckDeviceMultiSampleType(
		adapter, static_cast<D3DDEVTYPE>( devType ), ToglFmtToVk( surfFmt ),
		windowed ? TRUE : FALSE, static_cast<D3DMULTISAMPLE_TYPE>( msType ), pQualityLevels ? &q : nullptr );
	if ( pQualityLevels )
		*pQualityLevels = q;
	return hr;
}

int32_t DxvkBridge_CreateDevice( void *pD3D9, uint32_t adapter, uint32_t devType, void *hFocusWindow, uint32_t behaviorFlags, DxvkPresentParams *pPP, void **ppOutDev ) {
	D3DPRESENT_PARAMETERS pp = ToVkPP( *pPP );
	::IDirect3DDevice9 *dev = nullptr;
	HRESULT hr = static_cast<::IDirect3D9 *>( pD3D9 )->CreateDevice(
		adapter, static_cast<D3DDEVTYPE>( devType ), static_cast<HWND>( hFocusWindow ),
		// Source's queued renderer (mat_queue_mode, "Multicore Rendering") calls D3D from the main
		// thread and the render thread. togl serialises those through GL context ownership, which
		// Vulkan mode bypasses, so let DXVK lock instead; without it a font-page upload can race a
		// text draw (random black-box glyphs, blank console lines).
		behaviorFlags | D3DCREATE_MULTITHREADED, &pp, &dev );
	if ( SUCCEEDED( hr ) ) {
		pPP->backBufferWidth = pp.BackBufferWidth;
		pPP->backBufferHeight = pp.BackBufferHeight;
		pPP->backBufferFormat = VkFmtToTogl( pp.BackBufferFormat );
		*ppOutDev = dev;
	}
	return hr;
}

int32_t DxvkBridge_Reset( void *pDev, DxvkPresentParams *pPP ) {
	D3DPRESENT_PARAMETERS pp = ToVkPP( *pPP );
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->Reset( &pp );
	if ( SUCCEEDED( hr ) ) {
		pPP->backBufferWidth = pp.BackBufferWidth;
		pPP->backBufferHeight = pp.BackBufferHeight;
	}
	return hr;
}

int32_t DxvkBridge_SetViewport( void *pDev, const DxvkViewport *pVp ) {
	D3DVIEWPORT9 vp = { pVp->x, pVp->y, pVp->width, pVp->height, pVp->minZ, pVp->maxZ };
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetViewport( &vp );
}

int32_t DxvkBridge_GetViewport( void *pDev, DxvkViewport *pVp ) {
	D3DVIEWPORT9 vp = {};
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->GetViewport( &vp );
	if ( SUCCEEDED( hr ) && pVp ) {
		pVp->x = vp.X; pVp->y = vp.Y; pVp->width = vp.Width; pVp->height = vp.Height;
		pVp->minZ = vp.MinZ; pVp->maxZ = vp.MaxZ;
	}
	return hr;
}

int32_t DxvkBridge_BeginScene( void *pDev ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->BeginScene();
}

int32_t DxvkBridge_EndScene( void *pDev ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->EndScene();
}

int32_t DxvkBridge_Clear( void *pDev, uint32_t count, const DxvkRect *pRects, uint32_t flags, uint32_t color, float z, uint32_t stencil ) {
	D3DRECT stackRects[16];
	D3DRECT *vkRects = nullptr;
	if ( count > 0 && pRects ) {
		uint32_t n = count < 16 ? count : 16;
		for ( uint32_t i = 0; i < n; ++i ) {
			stackRects[i].x1 = pRects[i].left;
			stackRects[i].y1 = pRects[i].top;
			stackRects[i].x2 = pRects[i].right;
			stackRects[i].y2 = pRects[i].bottom;
		}
		vkRects = stackRects;
		count = n;
	}
	return static_cast<::IDirect3DDevice9 *>( pDev )->Clear( count, vkRects, flags, color, z, stencil );
}

int32_t DxvkBridge_Present( void *pDev, const DxvkRect *pSrc, const DxvkRect *pDst, void *hDestWindow ) {
	static const char *s_precompileEnv = getenv( "DXVK_PRECOMPILE_SCREEN" );
	static const bool s_precompileEnabled = ( s_precompileEnv && s_precompileEnv[0] != '\0' && s_precompileEnv[0] != '0' );
	if ( s_precompileEnabled && s_pfnGetCompilerProgress ) {
		uint64_t done = 0, total = 0;
		s_pfnGetCompilerProgress( pDev, &done, &total );
		if ( total > 0 && done < total ) {
			::IDirect3DDevice9 *dev = static_cast<::IDirect3DDevice9 *>( pDev );
			::IDirect3DSurface9 *bb = nullptr;
			D3DSURFACE_DESC desc = {};
			if ( SUCCEEDED( dev->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb ) ) && bb ) {
				bb->GetDesc( &desc );
				bb->Release();
			}
			int w = desc.Width ? (int)desc.Width : 1280;
			int h = desc.Height ? (int)desc.Height : 720;
			int barW = ( w * 50 ) / 100;
			int barH = ( h * 2 ) / 100;
			if ( barH < 14 ) barH = 14;
			int barX = ( w - barW ) / 2;
			int barY = ( h - barH ) / 2;
			int pad = 4;

			DWORD prevScissor = 0;
			dev->GetRenderState( D3DRS_SCISSORTESTENABLE, &prevScissor );
			dev->SetRenderState( D3DRS_SCISSORTESTENABLE, FALSE );

			fprintf( stderr, "[DXVK-Precompile] Compiling shaders (%llu/%llu)...\n",
				(unsigned long long)done, (unsigned long long)total );
			int idleTicks = 0;
			uint64_t lastLogged = 0;
			while ( true ) {
				s_pfnGetCompilerProgress( pDev, &done, &total );
				if ( total > 0 && done >= total ) {
					if ( ++idleTicks >= 6 ) // ~180ms grace period for newly queued state-cache tasks
						break;
				} else {
					idleTicks = 0;
				}
				if ( done - lastLogged >= 25 || done == total ) {
					lastLogged = done;
					double pct = total ? ( 100.0 * (double)done / (double)total ) : 100.0;
					fprintf( stderr, "[DXVK-Precompile] Shaders: %llu/%llu (%.1f%%)\n",
						(unsigned long long)done, (unsigned long long)total, pct );
				}
				// Dark Portal 2 background + subtle frame + Aperture cyan progress bar
				D3DRECT bgRect = { 0, 0, w, h };
				D3DRECT borderRect = { barX - pad, barY - pad, barX + barW + pad, barY + barH + pad };
				D3DRECT trackRect = { barX, barY, barX + barW, barY + barH };
				int fillW = total ? (int)( ( (uint64_t)barW * done ) / total ) : barW;
				if ( fillW > barW ) fillW = barW;
				D3DRECT fillRect = { barX, barY, barX + fillW, barY + barH };

				dev->Clear( 1, &bgRect, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 14, 18, 24 ), 1.0f, 0 );
				dev->Clear( 1, &borderRect, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 45, 60, 75 ), 1.0f, 0 );
				dev->Clear( 1, &trackRect, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 22, 28, 36 ), 1.0f, 0 );
				if ( fillW > 0 )
					dev->Clear( 1, &fillRect, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 0, 178, 255 ), 1.0f, 0 );
				dev->Present( nullptr, nullptr, static_cast<HWND>( hDestWindow ), nullptr );
				usleep( 30000 );
			}
			dev->SetRenderState( D3DRS_SCISSORTESTENABLE, prevScissor );
			fprintf( stderr, "[DXVK-Precompile] Done! (%llu/%llu pipelines ready)\n",
				(unsigned long long)done, (unsigned long long)total );
		}
	}
	RECT sr, dr;
	const RECT *psr = pSrc ? ( sr = ToVkRect( *pSrc ), &sr ) : nullptr;
	const RECT *pdr = pDst ? ( dr = ToVkRect( *pDst ), &dr ) : nullptr;
	return static_cast<::IDirect3DDevice9 *>( pDev )->Present( psr, pdr, static_cast<HWND>( hDestWindow ), nullptr );
}

int32_t DxvkBridge_TestCooperativeLevel( void *pDev ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->TestCooperativeLevel();
}

int32_t DxvkBridge_ValidateDevice( void *pDev, uint32_t *pNumPasses ) {
	DWORD n = 1;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->ValidateDevice( &n );
	if ( pNumPasses ) *pNumPasses = n;
	return hr;
}

int32_t DxvkBridge_EvictManagedResources( void *pDev ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->EvictManagedResources();
}

int32_t DxvkBridge_SetScissorRect( void *pDev, const DxvkRect *pRect ) {
	RECT r = ToVkRect( *pRect );
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetScissorRect( &r );
}

int32_t DxvkBridge_SetClipPlane( void *pDev, uint32_t index, const float *pPlane ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetClipPlane( index, pPlane );
}

void DxvkBridge_SetGammaRamp( void *pDev, uint32_t iSwapChain, uint32_t flags, const void *pRamp ) {
	static_cast<::IDirect3DDevice9 *>( pDev )->SetGammaRamp( iSwapChain, flags, static_cast<const D3DGAMMARAMP *>( pRamp ) );
}

int32_t DxvkBridge_CreateTexture( void *pDev, uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex ) {
	::IDirect3DTexture9 *tex = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateTexture(
		w, h, levels, SanitizeUsage( usage ), ToglFmtToVk( fmt ), static_cast<D3DPOOL>( pool ), &tex, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutTex = tex;
	return hr;
}

int32_t DxvkBridge_CreateCubeTexture( void *pDev, uint32_t edge, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex ) {
	::IDirect3DCubeTexture9 *tex = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateCubeTexture(
		edge, levels, SanitizeUsage( usage ), ToglFmtToVk( fmt ), static_cast<D3DPOOL>( pool ), &tex, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutTex = tex;
	return hr;
}

int32_t DxvkBridge_CreateVolumeTexture( void *pDev, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex ) {
	::IDirect3DVolumeTexture9 *tex = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateVolumeTexture(
		w, h, d, levels, SanitizeUsage( usage ), ToglFmtToVk( fmt ), static_cast<D3DPOOL>( pool ), &tex, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutTex = tex;
	return hr;
}

int32_t DxvkBridge_SetTexture( void *pDev, uint32_t stage, void *pTex ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetTexture( stage, static_cast<::IDirect3DBaseTexture9 *>( pTex ) );
}

uint32_t DxvkBridge_TexGetLevelCount( void *pBaseTex ) {
	return static_cast<::IDirect3DBaseTexture9 *>( pBaseTex )->GetLevelCount();
}

int32_t DxvkBridge_TexLockRect( void *pTex, uint32_t level, DxvkLockedRect *pLocked, const DxvkRect *pRect, uint32_t flags ) {
	D3DLOCKED_RECT lr = {};
	RECT r;
	const RECT *pr = pRect ? ( r = ToVkRect( *pRect ), &r ) : nullptr;
	HRESULT hr = static_cast<::IDirect3DTexture9 *>( pTex )->LockRect( level, &lr, pr, flags );
	if ( SUCCEEDED( hr ) && pLocked ) {
		pLocked->pitch = lr.Pitch;
		pLocked->pBits = lr.pBits;
	}
	return hr;
}

int32_t DxvkBridge_TexUnlockRect( void *pTex, uint32_t level ) {
	return static_cast<::IDirect3DTexture9 *>( pTex )->UnlockRect( level );
}

int32_t DxvkBridge_TexGetSurfaceLevel( void *pTex, uint32_t level, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DTexture9 *>( pTex )->GetSurfaceLevel( level, &surf );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_CubeGetSurface( void *pCubeTex, uint32_t face, uint32_t level, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DCubeTexture9 *>( pCubeTex )->GetCubeMapSurface( static_cast<D3DCUBEMAP_FACES>( face ), level, &surf );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_VolLockBox( void *pVolTex, uint32_t level, DxvkLockedBox *pLocked, const DxvkBox *pBox, uint32_t flags ) {
	D3DLOCKED_BOX lb = {};
	D3DBOX b;
	const D3DBOX *pb = pBox ? ( b = ToVkBox( *pBox ), &b ) : nullptr;
	HRESULT hr = static_cast<::IDirect3DVolumeTexture9 *>( pVolTex )->LockBox( level, &lb, pb, flags );
	if ( SUCCEEDED( hr ) && pLocked ) {
		pLocked->rowPitch = lb.RowPitch;
		pLocked->slicePitch = lb.SlicePitch;
		pLocked->pBits = lb.pBits;
	}
	return hr;
}

int32_t DxvkBridge_VolUnlockBox( void *pVolTex, uint32_t level ) {
	return static_cast<::IDirect3DVolumeTexture9 *>( pVolTex )->UnlockBox( level );
}

int32_t DxvkBridge_SurfLockRect( void *pSurf, DxvkLockedRect *pLocked, const DxvkRect *pRect, uint32_t flags ) {
	D3DLOCKED_RECT lr = {};
	RECT r;
	const RECT *pr = pRect ? ( r = ToVkRect( *pRect ), &r ) : nullptr;
	HRESULT hr = static_cast<::IDirect3DSurface9 *>( pSurf )->LockRect( &lr, pr, flags );
	if ( SUCCEEDED( hr ) && pLocked ) {
		pLocked->pitch = lr.Pitch;
		pLocked->pBits = lr.pBits;
	}
	return hr;
}

int32_t DxvkBridge_SurfUnlockRect( void *pSurf ) {
	return static_cast<::IDirect3DSurface9 *>( pSurf )->UnlockRect();
}

int32_t DxvkBridge_SurfGetDesc( void *pSurf, DxvkSurfaceDesc *pOut ) {
	D3DSURFACE_DESC d = {};
	HRESULT hr = static_cast<::IDirect3DSurface9 *>( pSurf )->GetDesc( &d );
	if ( SUCCEEDED( hr ) && pOut ) {
		pOut->format = VkFmtToTogl( d.Format );
		pOut->type = static_cast<uint32_t>( d.Type );
		pOut->usage = d.Usage;
		pOut->pool = static_cast<uint32_t>( d.Pool );
		pOut->multiSampleType = static_cast<uint32_t>( d.MultiSampleType );
		pOut->multiSampleQuality = d.MultiSampleQuality;
		pOut->width = d.Width;
		pOut->height = d.Height;
	}
	return hr;
}

int32_t DxvkBridge_CreateRenderTarget( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t lockable, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateRenderTarget(
		w, h, ToglFmtToVk( fmt ), static_cast<D3DMULTISAMPLE_TYPE>( msType ), msQual, lockable ? TRUE : FALSE, &surf, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_SetRenderTarget( void *pDev, uint32_t idx, void *pSurf ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetRenderTarget( idx, static_cast<::IDirect3DSurface9 *>( pSurf ) );
}

int32_t DxvkBridge_GetRenderTarget( void *pDev, uint32_t idx, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->GetRenderTarget( idx, &surf );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_CreateOffscreenPlainSurface( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pool, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateOffscreenPlainSurface(
		w, h, ToglFmtToVk( fmt ), static_cast<D3DPOOL>( pool ), &surf, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_CreateDepthStencilSurface( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t discard, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateDepthStencilSurface(
		w, h, ToglFmtToVk( fmt ), static_cast<D3DMULTISAMPLE_TYPE>( msType ), msQual, discard ? TRUE : FALSE, &surf, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_SetDepthStencilSurface( void *pDev, void *pSurf ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetDepthStencilSurface( static_cast<::IDirect3DSurface9 *>( pSurf ) );
}

int32_t DxvkBridge_GetDepthStencilSurface( void *pDev, void **ppOutSurf ) {
	::IDirect3DSurface9 *surf = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->GetDepthStencilSurface( &surf );
	if ( SUCCEEDED( hr ) ) *ppOutSurf = surf;
	return hr;
}

int32_t DxvkBridge_GetRenderTargetData( void *pDev, void *pRT, void *pDst ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->GetRenderTargetData(
		static_cast<::IDirect3DSurface9 *>( pRT ), static_cast<::IDirect3DSurface9 *>( pDst ) );
}

int32_t DxvkBridge_GetFrontBufferData( void *pDev, uint32_t iSwapChain, void *pDst ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->GetFrontBufferData( iSwapChain, static_cast<::IDirect3DSurface9 *>( pDst ) );
}

int32_t DxvkBridge_StretchRect( void *pDev, void *pSrc, const DxvkRect *pSrcRect, void *pDst, const DxvkRect *pDstRect, uint32_t filter ) {
	RECT sr, dr;
	const RECT *psr = pSrcRect ? ( sr = ToVkRect( *pSrcRect ), &sr ) : nullptr;
	const RECT *pdr = pDstRect ? ( dr = ToVkRect( *pDstRect ), &dr ) : nullptr;
	return static_cast<::IDirect3DDevice9 *>( pDev )->StretchRect(
		static_cast<::IDirect3DSurface9 *>( pSrc ), psr,
		static_cast<::IDirect3DSurface9 *>( pDst ), pdr,
		static_cast<D3DTEXTUREFILTERTYPE>( filter ) );
}

int32_t DxvkBridge_CreatePixelShader( void *pDev, const uint32_t *pFunc, void **ppOutPS ) {
	::IDirect3DPixelShader9 *ps = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreatePixelShader( reinterpret_cast<const DWORD *>( pFunc ), &ps );
	if ( SUCCEEDED( hr ) ) *ppOutPS = ps;
	return hr;
}

int32_t DxvkBridge_SetPixelShader( void *pDev, void *pPS ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetPixelShader( static_cast<::IDirect3DPixelShader9 *>( pPS ) );
}

int32_t DxvkBridge_SetPixelShaderConstantF( void *pDev, uint32_t startReg, const float *pData, uint32_t vec4Count ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetPixelShaderConstantF( startReg, pData, vec4Count );
}

int32_t DxvkBridge_SetPixelShaderConstantB( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t boolCount ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetPixelShaderConstantB( startReg, reinterpret_cast<const BOOL *>( pData ), boolCount );
}

int32_t DxvkBridge_SetPixelShaderConstantI( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t vec4Count ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetPixelShaderConstantI( startReg, pData, vec4Count );
}

int32_t DxvkBridge_CreateVertexShader( void *pDev, const uint32_t *pFunc, void **ppOutVS ) {
	::IDirect3DVertexShader9 *vs = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateVertexShader( reinterpret_cast<const DWORD *>( pFunc ), &vs );
	if ( SUCCEEDED( hr ) ) *ppOutVS = vs;
	return hr;
}

int32_t DxvkBridge_SetVertexShader( void *pDev, void *pVS ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetVertexShader( static_cast<::IDirect3DVertexShader9 *>( pVS ) );
}

int32_t DxvkBridge_SetVertexShaderConstantF( void *pDev, uint32_t startReg, const float *pData, uint32_t vec4Count ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetVertexShaderConstantF( startReg, pData, vec4Count );
}

int32_t DxvkBridge_SetVertexShaderConstantB( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t boolCount ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetVertexShaderConstantB( startReg, reinterpret_cast<const BOOL *>( pData ), boolCount );
}

int32_t DxvkBridge_SetVertexShaderConstantI( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t vec4Count ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetVertexShaderConstantI( startReg, pData, vec4Count );
}

int32_t DxvkBridge_CreateVertexDeclaration( void *pDev, const DxvkVertexElement *pElems, void **ppOutDecl ) {
	D3DVERTEXELEMENT9 vkElems[65];
	int n = 0;
	for ( ; n < 64; ++n ) {
		vkElems[n].Stream = pElems[n].stream;
		vkElems[n].Offset = pElems[n].offset;
		// Source Engine with DX_TO_GL_ABSTRACTION defines OPENGL_SWAP_COLORS (imesh.h, l_studio.cpp),
		// pre-swapping R<->B in vertex buffers for all D3DDECLTYPE_D3DCOLOR attributes (colors,
		// static prop lighting, and BLENDINDICES bone indices) because togl's OpenGL path binds
		// D3DCOLOR as unswapped GL_UNSIGNED_BYTE RGBA. Map D3DCOLOR -> UBYTE4N (VK_FORMAT_R8G8B8A8_UNORM)
		// so DXVK doesn't swap R<->B a second time (which broke bone index 0<->2 and vertex colors).
		vkElems[n].Type = ( pElems[n].stream != 0xFF && pElems[n].type == D3DDECLTYPE_D3DCOLOR )
			? D3DDECLTYPE_UBYTE4N
			: pElems[n].type;
		vkElems[n].Method = pElems[n].method;
		vkElems[n].Usage = pElems[n].usage;
		vkElems[n].UsageIndex = pElems[n].usageIndex;
		if ( pElems[n].stream == 0xFF )
			break;
	}
	if ( n == 64 ) {
		vkElems[64] = D3DDECL_END();
	}
	::IDirect3DVertexDeclaration9 *decl = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateVertexDeclaration( vkElems, &decl );
	if ( SUCCEEDED( hr ) ) *ppOutDecl = decl;
	return hr;
}

int32_t DxvkBridge_SetVertexDeclaration( void *pDev, void *pDecl ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetVertexDeclaration( static_cast<::IDirect3DVertexDeclaration9 *>( pDecl ) );
}

int32_t DxvkBridge_SetFVF( void *pDev, uint32_t fvf ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetFVF( fvf );
}

int32_t DxvkBridge_CreateVertexBuffer( void *pDev, uint32_t len, uint32_t usage, uint32_t fvf, uint32_t pool, void **ppOutVB ) {
	::IDirect3DVertexBuffer9 *vb = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateVertexBuffer( len, SanitizeUsage( usage ), fvf, static_cast<D3DPOOL>( pool ), &vb, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutVB = vb;
	return hr;
}

int32_t DxvkBridge_VBLock( void *pVB, uint32_t offset, uint32_t size, void **ppData, uint32_t flags ) {
	return static_cast<::IDirect3DVertexBuffer9 *>( pVB )->Lock( offset, size, ppData, flags );
}

int32_t DxvkBridge_VBUnlock( void *pVB ) {
	return static_cast<::IDirect3DVertexBuffer9 *>( pVB )->Unlock();
}

int32_t DxvkBridge_SetStreamSource( void *pDev, uint32_t stream, void *pVB, uint32_t offset, uint32_t stride ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetStreamSource( stream, static_cast<::IDirect3DVertexBuffer9 *>( pVB ), offset, stride );
}

int32_t DxvkBridge_CreateIndexBuffer( void *pDev, uint32_t len, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutIB ) {
	::IDirect3DIndexBuffer9 *ib = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateIndexBuffer( len, SanitizeUsage( usage ), ToglFmtToVk( fmt ), static_cast<D3DPOOL>( pool ), &ib, nullptr );
	if ( SUCCEEDED( hr ) ) *ppOutIB = ib;
	return hr;
}

int32_t DxvkBridge_IBLock( void *pIB, uint32_t offset, uint32_t size, void **ppData, uint32_t flags ) {
	return static_cast<::IDirect3DIndexBuffer9 *>( pIB )->Lock( offset, size, ppData, flags );
}

int32_t DxvkBridge_IBUnlock( void *pIB ) {
	return static_cast<::IDirect3DIndexBuffer9 *>( pIB )->Unlock();
}

int32_t DxvkBridge_SetIndices( void *pDev, void *pIB ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetIndices( static_cast<::IDirect3DIndexBuffer9 *>( pIB ) );
}

int32_t DxvkBridge_SetRenderState( void *pDev, uint32_t state, uint32_t value ) {
	if ( state == D3DRS_DEPTHBIAS && value != 0 ) {
		// Portal 2's POSIX mat_depthbias_decal defaults to -0.25 (glPolygonOffset units)
		// instead of D3D9 normalized depth units (-0.0000038 = -0.25 / 65536).
		float f = 0.0f;
		memcpy( &f, &value, sizeof( f ) );
		if ( f <= -0.01f || f >= 0.01f ) {
			f /= 65536.0f;
			memcpy( &value, &f, sizeof( value ) );
		}
	}
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetRenderState( static_cast<D3DRENDERSTATETYPE>( state ), value );
}

int32_t DxvkBridge_SetSamplerState( void *pDev, uint32_t sampler, uint32_t type, uint32_t value ) {
	// Skip togl-only D3DSAMP_SHADOWFILTER (value 14, > D3DSAMP_DMAPOFFSET=13)
	if ( type > 13 )
		return S_OK;
	if ( type == D3DSAMP_ADDRESSU || type == D3DSAMP_ADDRESSV || type == D3DSAMP_ADDRESSW )
		value = ToglAddressToVk( value );
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetSamplerState( sampler, static_cast<D3DSAMPLERSTATETYPE>( type ), value );
}

int32_t DxvkBridge_SetTextureStageState( void *pDev, uint32_t stage, uint32_t type, uint32_t value ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetTextureStageState( stage, static_cast<D3DTEXTURESTAGESTATETYPE>( type ), value );
}

int32_t DxvkBridge_SetTransform( void *pDev, uint32_t state, const float *pMatrix4x4 ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->SetTransform( static_cast<D3DTRANSFORMSTATETYPE>( state ), reinterpret_cast<const D3DMATRIX *>( pMatrix4x4 ) );
}

int32_t DxvkBridge_DrawPrimitive( void *pDev, uint32_t primType, uint32_t startVertex, uint32_t primCount ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->DrawPrimitive( static_cast<D3DPRIMITIVETYPE>( primType ), startVertex, primCount );
}

int32_t DxvkBridge_DrawIndexedPrimitive( void *pDev, uint32_t primType, int32_t baseVertex, uint32_t minVertex, uint32_t numVertices, uint32_t startIndex, uint32_t primCount ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->DrawIndexedPrimitive(
		static_cast<D3DPRIMITIVETYPE>( primType ), baseVertex, minVertex, numVertices, startIndex, primCount );
}

int32_t DxvkBridge_DrawIndexedPrimitiveUP( void *pDev, uint32_t primType, uint32_t minVertex, uint32_t numVertices, uint32_t primCount, const void *pIndexData, uint32_t indexFmt, const void *pVertexData, uint32_t stride ) {
	return static_cast<::IDirect3DDevice9 *>( pDev )->DrawIndexedPrimitiveUP(
		static_cast<D3DPRIMITIVETYPE>( primType ), minVertex, numVertices, primCount, pIndexData, ToglFmtToVk( indexFmt ), pVertexData, stride );
}

int32_t DxvkBridge_CreateQuery( void *pDev, uint32_t type, void **ppOutQuery ) {
	::IDirect3DQuery9 *q = nullptr;
	HRESULT hr = static_cast<::IDirect3DDevice9 *>( pDev )->CreateQuery( static_cast<D3DQUERYTYPE>( type ), &q );
	if ( SUCCEEDED( hr ) ) *ppOutQuery = q;
	return hr;
}

int32_t DxvkBridge_QueryIssue( void *pQuery, uint32_t flags ) {
	return static_cast<::IDirect3DQuery9 *>( pQuery )->Issue( flags );
}

int32_t DxvkBridge_QueryGetData( void *pQuery, void *pData, uint32_t size, uint32_t flags ) {
	return static_cast<::IDirect3DQuery9 *>( pQuery )->GetData( pData, size, flags );
}

} // extern "C"
