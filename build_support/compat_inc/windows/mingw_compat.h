// Force-included into every MinGW-w64 translation unit (build.py --platform windows).
// Supplies the handful of MSVC spellings the Source tree uses unconditionally on _WIN32.
#pragma once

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
// __int64 is provided by MinGW's _mingw.h

#include <ctype.h>
