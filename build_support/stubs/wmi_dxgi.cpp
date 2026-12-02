//=============================================================================
// MinGW replacement for materialsystem/shaderapidx9/wmi.cpp.
// The original queries Win32_VideoController through WMI using ATL/comdef
// helpers that MinGW doesn't ship. DXGI reports the same dedicated VRAM size.
//=============================================================================
#if defined( _WIN32 )
#include <windows.h>
#include <dxgi.h>
#include <limits.h>

int GetVidMemBytes( void )
{
	static int s_nCached = -1;
	if ( s_nCached >= 0 )
		return s_nCached;
	s_nCached = 0;

	IDXGIFactory *pFactory = NULL;
	if ( FAILED( CreateDXGIFactory( __uuidof( IDXGIFactory ), (void **)&pFactory ) ) || !pFactory )
		return s_nCached;

	IDXGIAdapter *pAdapter = NULL;
	if ( SUCCEEDED( pFactory->EnumAdapters( 0, &pAdapter ) ) && pAdapter )
	{
		DXGI_ADAPTER_DESC desc;
		if ( SUCCEEDED( pAdapter->GetDesc( &desc ) ) )
		{
			SIZE_T vram = desc.DedicatedVideoMemory;
			s_nCached = vram > (SIZE_T)INT_MAX ? INT_MAX : (int)vram; // engine stores this as int
		}
		pAdapter->Release();
	}
	pFactory->Release();
	return s_nCached;
}
#endif
