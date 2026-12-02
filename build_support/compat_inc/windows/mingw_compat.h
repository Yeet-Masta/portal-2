// Force-included into every MinGW-w64 translation unit (build.py --platform windows).
//
// The retail Windows build used MSVC precompiled headers, so <windows.h> came
// first in practically every file. That matters: windows.h renames identifiers
// such as SendMessage/PostMessage/GetClassName/MessageBox to their ...A forms,
// and Source reuses those names for its own methods. Including it first
// everywhere keeps declarations and call sites renamed consistently.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef OEMRESOURCE
#define OEMRESOURCE	// OCR_* cursor ids (inputsystem)
#endif
#ifdef __cplusplus	// C sources (lua, bzip2, ...) include windows.h themselves when needed
#include <winsock2.h>
#include <windows.h>

// Win32 A/W macros whose names Source reuses for its own classes and methods.
// Valve's headers #undef these individually (vgui/ipanel.h, vgui_controls/panel.h,
// threadtools.h, ...), which only works when windows.h came first; undefining
// them once here keeps every declaration and call site in agreement.
#undef PostMessage
#undef SendMessage
#undef GetClassName
#undef PropertySheet
#undef CreateFont
#undef Yield
#undef GetCurrentTime
#undef AddJob
#undef GetJob
#undef SetPort
#undef GetCharABCWidths
#undef GetObject	// IPhysicsPlayerController::GetObject and friends
#undef UnlockResource	// CDataManager::UnlockResource (datacache, bonesetup)
// MessageBox stays a windows.h macro (-> MessageBoxA): vgui_controls/messagebox.h
// #undefs it for the vgui::MessageBox class, exactly as in the MSVC build.
#endif // __cplusplus

#if defined( STDSHADER_DX9_DLL_EXPORT )
#undef OPAQUE	// wingdi.h; stdshaders use OPAQUE as a shader parameter name
#endif

#ifdef __cplusplus
// Win32 code still calls these as plain API functions (::PostMessage, MessageBox,
// ...). The retail build was ANSI, so forward to the ...A entry points. Free
// functions don't collide with Source's member functions of the same name.
inline BOOL PostMessage( HWND h, UINT m, WPARAM w, LPARAM l ) { return PostMessageA( h, m, w, l ); }
inline LRESULT SendMessage( HWND h, UINT m, WPARAM w, LPARAM l ) { return SendMessageA( h, m, w, l ); }
inline int GetClassName( HWND h, LPSTR name, int n ) { return GetClassNameA( h, name, n ); }
inline HFONT CreateFont( int h, int w, int esc, int orient, int weight, DWORD italic, DWORD underline, DWORD strike,
						 DWORD charset, DWORD outPrec, DWORD clipPrec, DWORD quality, DWORD pitch, LPCSTR face )
{
	return CreateFontA( h, w, esc, orient, weight, italic, underline, strike, charset, outPrec, clipPrec, quality, pitch, face );
}
inline BOOL GetCharABCWidths( HDC dc, UINT first, UINT last, LPABC abc ) { return GetCharABCWidthsA( dc, first, last, abc ); }
inline DWORD GetCurrentTime() { return GetTickCount(); }
inline int GetObject( HANDLE h, int c, LPVOID pv ) { return GetObjectA( h, c, pv ); }
#endif

#ifndef _declspec
#define _declspec( x ) __declspec( x )	// MSVC accepts the single-underscore spelling
#endif
#ifndef __pragma
#define __pragma( x ) _Pragma( #x )
#endif
#ifndef __int8
#define __int8 char
#endif
#ifndef __int16
#define __int16 short
#endif
#ifndef __int32
#define __int32 int
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
// Pull in the standard headers that would break under min/max macros, so
// their include guards are already set when Source code defines the macros.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>
#endif

// MSVC's windows.h provided min/max macros, and Source's Win32 code relies on
// them. Targets written in modern C++ (Jolt) define SOURCE_NO_MINMAX_MACROS.
#ifndef SOURCE_NO_MINMAX_MACROS
#ifndef min
#define min( a, b ) ( ( ( a ) < ( b ) ) ? ( a ) : ( b ) )
#endif
#ifndef max
#define max( a, b ) ( ( ( a ) > ( b ) ) ? ( a ) : ( b ) )
#endif
#endif
