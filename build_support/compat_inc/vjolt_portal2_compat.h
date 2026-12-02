// Force-included into the VPhysics-Jolt wrapper when building against the
// Portal 2 tier0/tier1 headers, which predate these SDK-2013/CS:GO helpers.
#pragma once

#include <cctype>
#include <optional>

#ifdef __cplusplus
template < class T > inline T Min( T a, T b ) { return a < b ? a : b; }
template < class T > inline T Max( T a, T b ) { return a > b ? a : b; }
template < class T > inline T Clamp( T val, T lo, T hi ) { return val < lo ? lo : ( val > hi ? hi : val ); }
inline bool V_isdigit( char c ) { return isdigit( (unsigned char)c ) != 0; }
#endif

// Newer tier0 API names used by vjolt_interface.cpp (expanded at use site,
// after tier0/memalloc.h and tier0/dbg.h have been included by cbase.h).
#define MemAlloc_Free( p ) g_pMemAlloc->Free( p )
#define AssertMsg_Internal( exp, line, file, msg ) \
	do { if ( !( exp ) ) Warning( "[Jolt] Assertion failed %s:%d: %s\n", (const char *)( file ), (int)( line ), (const char *)( msg ) ); } while ( 0 )
