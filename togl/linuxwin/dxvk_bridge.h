// Bridge between Valve's togl (dxabstract.h) and DXVK-native (libdxvk_d3d9.so on Linux,
// libdxvk_d3d9.dylib on macOS). Only built with DXVK_BRIDGE (see build.py, `-vulkan`).
// Pure C-compatible POD types to avoid header/ABI conflicts between togl and DXVK d3d9.h.
#ifndef TOGL_DXVK_BRIDGE_H
#define TOGL_DXVK_BRIDGE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __APPLE__
#define DXVK_BRIDGE_LIBNAME "libdxvk_d3d9.dylib"
#else
#define DXVK_BRIDGE_LIBNAME "libdxvk_d3d9.so"
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct DxvkRect {
	int32_t left, top, right, bottom;
};

struct DxvkBox {
	uint32_t left, top, right, bottom, front, back;
};

struct DxvkViewport {
	uint32_t x, y, width, height;
	float minZ, maxZ;
};

struct DxvkLockedRect {
	int32_t pitch;
	void *pBits;
};

struct DxvkLockedBox {
	int32_t rowPitch;
	int32_t slicePitch;
	void *pBits;
};

struct DxvkDisplayMode {
	uint32_t width;
	uint32_t height;
	uint32_t refreshRate;
	uint32_t format;
};

struct DxvkSurfaceDesc {
	uint32_t format;
	uint32_t type;
	uint32_t usage;
	uint32_t pool;
	uint32_t multiSampleType;
	uint32_t multiSampleQuality;
	uint32_t width;
	uint32_t height;
};

struct DxvkPresentParams {
	uint32_t backBufferWidth;
	uint32_t backBufferHeight;
	uint32_t backBufferFormat;
	uint32_t backBufferCount;
	uint32_t multiSampleType;
	uint32_t multiSampleQuality;
	uint32_t swapEffect;
	void *hDeviceWindow;
	int32_t windowed;
	int32_t enableAutoDepthStencil;
	uint32_t autoDepthStencilFormat;
	uint32_t flags;
	uint32_t fullScreenRefreshRate;
	uint32_t presentationInterval;
};

struct DxvkVertexElement {
	uint16_t stream;
	uint16_t offset;
	uint8_t type;
	uint8_t method;
	uint8_t usage;
	uint8_t usageIndex;
};

struct DxvkAdapterIdent {
	char driver[512];
	char description[512];
	char deviceName[32];
	uint32_t driverVersionLow;
	uint32_t driverVersionHigh;
	uint32_t vendorId;
	uint32_t deviceId;
	uint32_t subSysId;
	uint32_t revision;
};

struct DxvkCaps {
	uint32_t DeviceType;
	uint32_t Caps;
	uint32_t Caps2;
	uint32_t CursorCaps;
	uint32_t DevCaps;
	uint32_t PrimitiveMiscCaps;
	uint32_t RasterCaps;
	uint32_t TextureCaps;
	uint32_t TextureFilterCaps;
	uint32_t MaxTextureWidth, MaxTextureHeight;
	uint32_t MaxVolumeExtent;
	uint32_t MaxTextureAspectRatio;
	uint32_t MaxAnisotropy;
	uint32_t TextureOpCaps;
	uint32_t MaxTextureBlendStages;
	uint32_t MaxSimultaneousTextures;
	uint32_t VertexProcessingCaps;
	uint32_t MaxActiveLights;
	uint32_t MaxUserClipPlanes;
	uint32_t MaxVertexBlendMatrices;
	uint32_t MaxVertexBlendMatrixIndex;
	uint32_t MaxPrimitiveCount;
	uint32_t MaxStreams;
	uint32_t VertexShaderVersion;
	uint32_t MaxVertexShaderConst;
	uint32_t PixelShaderVersion;
	uint32_t DevCaps2;
	uint32_t PS20Caps_Caps;
	int32_t  PS20Caps_DynamicFlowControlDepth;
	int32_t  PS20Caps_NumTemps;
	int32_t  PS20Caps_StaticFlowControlDepth;
	int32_t  PS20Caps_NumInstructionSlots;
	uint32_t NumSimultaneousRTs;
	uint32_t MaxVertexShader30InstructionSlots;
	uint32_t MaxPixelShader30InstructionSlots;
};

// Lifecycle
void *DxvkBridge_Create9( uint32_t sdkVersion );
void  DxvkBridge_AddRef( void *pObj );
uint32_t DxvkBridge_Release( void *pObj );

// IDirect3D9
uint32_t DxvkBridge_GetAdapterCount( void *pD3D9 );
int32_t  DxvkBridge_GetDeviceCaps( void *pD3D9, uint32_t adapter, uint32_t devType, DxvkCaps *pOut );
int32_t  DxvkBridge_DevGetDeviceCaps( void *pDev, DxvkCaps *pOut );
int32_t  DxvkBridge_GetAdapterIdentifier( void *pD3D9, uint32_t adapter, uint32_t flags, DxvkAdapterIdent *pOut );
int32_t  DxvkBridge_CheckDeviceFormat( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t usage, uint32_t rtype, uint32_t checkFmt );
uint32_t DxvkBridge_GetAdapterModeCount( void *pD3D9, uint32_t adapter, uint32_t fmt );
int32_t  DxvkBridge_EnumAdapterModes( void *pD3D9, uint32_t adapter, uint32_t fmt, uint32_t mode, DxvkDisplayMode *pOut );
int32_t  DxvkBridge_CheckDeviceType( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t backFmt, int32_t windowed );
int32_t  DxvkBridge_GetAdapterDisplayMode( void *pD3D9, uint32_t adapter, DxvkDisplayMode *pOut );
int32_t  DxvkBridge_CheckDepthStencilMatch( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t rtFmt, uint32_t dsFmt );
int32_t  DxvkBridge_CheckDeviceMultiSampleType( void *pD3D9, uint32_t adapter, uint32_t devType, uint32_t surfFmt, int32_t windowed, uint32_t msType, uint32_t *pQualityLevels );
int32_t  DxvkBridge_CreateDevice( void *pD3D9, uint32_t adapter, uint32_t devType, void *hFocusWindow, uint32_t behaviorFlags, DxvkPresentParams *pPP, void **ppOutDev );

// IDirect3DDevice9 basics
int32_t  DxvkBridge_Reset( void *pDev, DxvkPresentParams *pPP );
int32_t  DxvkBridge_SetViewport( void *pDev, const DxvkViewport *pVp );
int32_t  DxvkBridge_GetViewport( void *pDev, DxvkViewport *pVp );
int32_t  DxvkBridge_BeginScene( void *pDev );
int32_t  DxvkBridge_EndScene( void *pDev );
int32_t  DxvkBridge_Clear( void *pDev, uint32_t count, const DxvkRect *pRects, uint32_t flags, uint32_t color, float z, uint32_t stencil );
int32_t  DxvkBridge_Present( void *pDev, const DxvkRect *pSrc, const DxvkRect *pDst, void *hDestWindow );
int32_t  DxvkBridge_TestCooperativeLevel( void *pDev );
int32_t  DxvkBridge_ValidateDevice( void *pDev, uint32_t *pNumPasses );
int32_t  DxvkBridge_EvictManagedResources( void *pDev );
int32_t  DxvkBridge_SetScissorRect( void *pDev, const DxvkRect *pRect );
int32_t  DxvkBridge_SetClipPlane( void *pDev, uint32_t index, const float *pPlane );
void     DxvkBridge_SetGammaRamp( void *pDev, uint32_t iSwapChain, uint32_t flags, const void *pRamp );

// Textures & Surfaces
int32_t  DxvkBridge_CreateTexture( void *pDev, uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex );
int32_t  DxvkBridge_CreateCubeTexture( void *pDev, uint32_t edge, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex );
int32_t  DxvkBridge_CreateVolumeTexture( void *pDev, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutTex );
int32_t  DxvkBridge_SetTexture( void *pDev, uint32_t stage, void *pTex );
uint32_t DxvkBridge_TexGetLevelCount( void *pBaseTex );
int32_t  DxvkBridge_TexLockRect( void *pTex, uint32_t level, DxvkLockedRect *pLocked, const DxvkRect *pRect, uint32_t flags );
int32_t  DxvkBridge_TexUnlockRect( void *pTex, uint32_t level );
int32_t  DxvkBridge_TexGetSurfaceLevel( void *pTex, uint32_t level, void **ppOutSurf );
int32_t  DxvkBridge_CubeGetSurface( void *pCubeTex, uint32_t face, uint32_t level, void **ppOutSurf );
int32_t  DxvkBridge_VolLockBox( void *pVolTex, uint32_t level, DxvkLockedBox *pLocked, const DxvkBox *pBox, uint32_t flags );
int32_t  DxvkBridge_VolUnlockBox( void *pVolTex, uint32_t level );
int32_t  DxvkBridge_SurfLockRect( void *pSurf, DxvkLockedRect *pLocked, const DxvkRect *pRect, uint32_t flags );
int32_t  DxvkBridge_SurfUnlockRect( void *pSurf );
int32_t  DxvkBridge_SurfGetDesc( void *pSurf, DxvkSurfaceDesc *pOut );

// Render targets & blits
int32_t  DxvkBridge_CreateRenderTarget( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t lockable, void **ppOutSurf );
int32_t  DxvkBridge_SetRenderTarget( void *pDev, uint32_t idx, void *pSurf );
int32_t  DxvkBridge_GetRenderTarget( void *pDev, uint32_t idx, void **ppOutSurf );
int32_t  DxvkBridge_CreateOffscreenPlainSurface( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pool, void **ppOutSurf );
int32_t  DxvkBridge_CreateDepthStencilSurface( void *pDev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t discard, void **ppOutSurf );
int32_t  DxvkBridge_SetDepthStencilSurface( void *pDev, void *pSurf );
int32_t  DxvkBridge_GetDepthStencilSurface( void *pDev, void **ppOutSurf );
int32_t  DxvkBridge_GetRenderTargetData( void *pDev, void *pRT, void *pDst );
int32_t  DxvkBridge_GetFrontBufferData( void *pDev, uint32_t iSwapChain, void *pDst );
int32_t  DxvkBridge_StretchRect( void *pDev, void *pSrc, const DxvkRect *pSrcRect, void *pDst, const DxvkRect *pDstRect, uint32_t filter );

// Shaders & constants
int32_t  DxvkBridge_CreatePixelShader( void *pDev, const uint32_t *pFunc, void **ppOutPS );
int32_t  DxvkBridge_SetPixelShader( void *pDev, void *pPS );
int32_t  DxvkBridge_SetPixelShaderConstantF( void *pDev, uint32_t startReg, const float *pData, uint32_t vec4Count );
int32_t  DxvkBridge_SetPixelShaderConstantB( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t boolCount );
int32_t  DxvkBridge_SetPixelShaderConstantI( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t vec4Count );
int32_t  DxvkBridge_CreateVertexShader( void *pDev, const uint32_t *pFunc, void **ppOutVS );
int32_t  DxvkBridge_SetVertexShader( void *pDev, void *pVS );
int32_t  DxvkBridge_SetVertexShaderConstantF( void *pDev, uint32_t startReg, const float *pData, uint32_t vec4Count );
int32_t  DxvkBridge_SetVertexShaderConstantB( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t boolCount );
int32_t  DxvkBridge_SetVertexShaderConstantI( void *pDev, uint32_t startReg, const int32_t *pData, uint32_t vec4Count );

// Vertex decls, VBs, IBs
int32_t  DxvkBridge_CreateVertexDeclaration( void *pDev, const DxvkVertexElement *pElems, void **ppOutDecl );
int32_t  DxvkBridge_SetVertexDeclaration( void *pDev, void *pDecl );
int32_t  DxvkBridge_SetFVF( void *pDev, uint32_t fvf );
int32_t  DxvkBridge_CreateVertexBuffer( void *pDev, uint32_t len, uint32_t usage, uint32_t fvf, uint32_t pool, void **ppOutVB );
int32_t  DxvkBridge_VBLock( void *pVB, uint32_t offset, uint32_t size, void **ppData, uint32_t flags );
int32_t  DxvkBridge_VBUnlock( void *pVB );
int32_t  DxvkBridge_SetStreamSource( void *pDev, uint32_t stream, void *pVB, uint32_t offset, uint32_t stride );
int32_t  DxvkBridge_CreateIndexBuffer( void *pDev, uint32_t len, uint32_t usage, uint32_t fmt, uint32_t pool, void **ppOutIB );
int32_t  DxvkBridge_IBLock( void *pIB, uint32_t offset, uint32_t size, void **ppData, uint32_t flags );
int32_t  DxvkBridge_IBUnlock( void *pIB );
int32_t  DxvkBridge_SetIndices( void *pDev, void *pIB );

// States & Draw
int32_t  DxvkBridge_SetRenderState( void *pDev, uint32_t state, uint32_t value );
int32_t  DxvkBridge_SetSamplerState( void *pDev, uint32_t sampler, uint32_t type, uint32_t value );
int32_t  DxvkBridge_SetTextureStageState( void *pDev, uint32_t stage, uint32_t type, uint32_t value );
int32_t  DxvkBridge_SetTransform( void *pDev, uint32_t state, const float *pMatrix4x4 );
int32_t  DxvkBridge_DrawPrimitive( void *pDev, uint32_t primType, uint32_t startVertex, uint32_t primCount );
int32_t  DxvkBridge_DrawIndexedPrimitive( void *pDev, uint32_t primType, int32_t baseVertex, uint32_t minVertex, uint32_t numVertices, uint32_t startIndex, uint32_t primCount );
int32_t  DxvkBridge_DrawIndexedPrimitiveUP( void *pDev, uint32_t primType, uint32_t minVertex, uint32_t numVertices, uint32_t primCount, const void *pIndexData, uint32_t indexFmt, const void *pVertexData, uint32_t stride );

// Queries
int32_t  DxvkBridge_CreateQuery( void *pDev, uint32_t type, void **ppOutQuery );
int32_t  DxvkBridge_QueryIssue( void *pQuery, uint32_t flags );
int32_t  DxvkBridge_QueryGetData( void *pQuery, void *pData, uint32_t size, uint32_t flags );

#ifdef __cplusplus
}
#endif

#endif // TOGL_DXVK_BRIDGE_H
