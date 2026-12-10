//========= Copyright � 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: A redirection tool that allows the DLLs to reside elsewhere.
//
//=====================================================================================//

#if defined( _WIN32 ) && !defined( _X360 )
#include <windows.h>
#include <stdio.h>
#include <assert.h>
#include <direct.h>
#endif
#if defined( _X360 )
#define _XBOX
#include <xtl.h>
#include <xbdm.h>
#undef _XBOX
#include <stdio.h>
#include <assert.h>
#include "xbox\xbox_core.h"
#include "xbox\xbox_launch.h"
#elif defined( SN_TARGET_PS3 )
#include "../public/ps3_pathinfo.h"
#include <stddef.h>
#include <cell/fios/fios_common.h>
#include <cell/fios/fios_memory.h>
#include <cell/fios/fios_configuration.h>
#include <cell/fios/fios_time.h>
#include <sys/tty.h>
#include <sys/ppu_thread.h>
#include <cell/sysmodule.h>
#include <np/common.h>
#include <np/drm.h>
#include "tier0/vprof_sn.h"
#include "errorrenderloop.h"
#if defined( VPROF_SN_LEVEL )
#include "sn/libsntuner.h"
#endif
#endif
#ifdef POSIX
#include <stdio.h>
#include <stdlib.h>
#ifndef SN_TARGET_PS3
#include <dlfcn.h>
#endif // SN_TARGET_PS3
#include <limits.h>
#include <string.h>
#define MAX_PATH PATH_MAX
#endif



#if defined( VPCGAME )
#define _VPCGAME_STRING_HACK2(x) #x
#define _VPCGAME_STRING_HACK1(x) _VPCGAME_STRING_HACK2(x)
#define VPCGAME_STRING _VPCGAME_STRING_HACK1(VPCGAME)
#endif

#ifdef WIN32
typedef int (*LauncherMain_t)( HINSTANCE hInstance, HINSTANCE hPrevInstance, 
							  LPSTR lpCmdLine, int nCmdShow );
#elif POSIX
typedef int (*LauncherMain_t)( int argc, char **argv );
#else
#error
#endif


//-----------------------------------------------------------------------------
// Purpose: Return the directory where this .exe is running from
// Output : char
//-----------------------------------------------------------------------------
#if !defined( _X360 )

#ifdef WIN32

static char *GetBaseDir( const char *pszBuffer )
{
	static char	basedir[ MAX_PATH ];
	char szBuffer[ MAX_PATH ];
	size_t j;
	char *pBuffer = NULL;

	strcpy( szBuffer, pszBuffer );

	pBuffer = strrchr( szBuffer,'\\' );
	if ( pBuffer )
	{
		*(pBuffer+1) = '\0';
	}

	strcpy( basedir, szBuffer );

	j = strlen( basedir );
	if (j > 0)
	{
		if ( ( basedir[ j-1 ] == '\\' ) || 
			 ( basedir[ j-1 ] == '/' ) )
		{
			basedir[ j-1 ] = 0;
		}
	}

	return basedir;
}

#if defined( _WIN64 ) && !defined( _X360 )
//-----------------------------------------------------------------------------
// Crash handler (Win64). On an unhandled exception, writes crash_<time>.txt
// (exception, registers, unwound stack as module+offset with addr2line
// addresses, then the same stack with function names) and crash_<time>.dmp
// (minidump) next to the .exe, then tells the user where they are. Not used
// while a debugger is attached (it gets the exception first). For source lines
// and the objects near a bad address: python build_support/crash_report.py
//-----------------------------------------------------------------------------
#include <dbghelp.h>
#include <stdlib.h>
#if defined( __GNUC__ )
#include <cxxabi.h>
#endif

static char g_szCrashDir[ MAX_PATH ];

// Preferred image base from the module's file on disk; addr2line wants
// addresses relative to that, not to where the DLL actually loaded.
static ULONGLONG CrashGetFileImageBase( const char *pszModule )
{
	ULONGLONG base = 0;
	HANDLE hFile = CreateFileA( pszModule, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
	if ( hFile == INVALID_HANDLE_VALUE )
		return 0;
	unsigned char buf[ 4096 ];
	DWORD nRead = 0;
	if ( ReadFile( hFile, buf, sizeof( buf ), &nRead, NULL ) && nRead >= sizeof( IMAGE_DOS_HEADER ) )
	{
		IMAGE_DOS_HEADER *pDos = (IMAGE_DOS_HEADER *)buf;
		if ( pDos->e_magic == IMAGE_DOS_SIGNATURE && pDos->e_lfanew > 0 && (DWORD)pDos->e_lfanew + sizeof( IMAGE_NT_HEADERS64 ) <= nRead )
		{
			IMAGE_NT_HEADERS64 *pNt = (IMAGE_NT_HEADERS64 *)( buf + pDos->e_lfanew );
			if ( pNt->Signature == IMAGE_NT_SIGNATURE && pNt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC )
				base = pNt->OptionalHeader.ImageBase;
		}
	}
	CloseHandle( hFile );
	return base;
}

static void CrashPrintf( HANDLE hFile, const char *pszFormat, ... )
{
	char buf[ 1024 ];
	va_list args;
	va_start( args, pszFormat );
	int n = _vsnprintf( buf, sizeof( buf ) - 1, pszFormat, args );
	va_end( args );
	if ( n < 0 || n > (int)sizeof( buf ) - 1 )
		n = sizeof( buf ) - 1;
	DWORD nWritten;
	WriteFile( hFile, buf, n, &nWritten, NULL );
}

static void CrashPrintAddress( HANDLE hFile, int iFrame, DWORD64 addr )
{
	HMODULE hModule = NULL;
	char szModule[ MAX_PATH ] = "?";
	if ( GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &hModule ) && hModule )
		GetModuleFileNameA( hModule, szModule, sizeof( szModule ) );
	if ( !hModule )
	{
		CrashPrintf( hFile, "  #%-2d 0x%016llx  ?\r\n", iFrame, (unsigned long long)addr );
		return;
	}
	const DWORD64 rva = addr - (DWORD64)hModule;
	const char *pszName = strrchr( szModule, '\\' );
	pszName = pszName ? pszName + 1 : szModule;
	CrashPrintf( hFile, "  #%-2d %s+0x%llx  (addr2line: 0x%llx)\r\n", iFrame, pszName,
		(unsigned long long)rva, (unsigned long long)( CrashGetFileImageBase( szModule ) + rva ) );
}

static void CrashDemangle( const char *pszRaw, char *pszOut, size_t nOut )
{
#if defined( __GNUC__ )
	int status = -1;
	char *pDemangled = abi::__cxa_demangle( pszRaw, NULL, NULL, &status );
	if ( pDemangled && status == 0 )
	{
		strncpy( pszOut, pDemangled, nOut - 1 );
		pszOut[ nOut - 1 ] = 0;
		free( pDemangled );
		return;
	}
	free( pDemangled );
#endif
	strncpy( pszOut, pszRaw, nOut - 1 );
	pszOut[ nOut - 1 ] = 0;
}

// Function containing rva, from the COFF symbol table that MinGW leaves in the
// module's file (dbghelp can't read GCC's DWARF). The file is mapped, not read.
static bool CrashLookupSymbol( const char *pszModulePath, DWORD64 rva, char *pszName, size_t nNameSize, DWORD64 *pOffset )
{
	bool bFound = false;
	HANDLE hFile = CreateFileA( pszModulePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
	if ( hFile == INVALID_HANDLE_VALUE )
		return false;
	LARGE_INTEGER fileSize;
	HANDLE hMap = NULL;
	const unsigned char *pBase = NULL;
	if ( GetFileSizeEx( hFile, &fileSize ) && fileSize.QuadPart > (LONGLONG)sizeof( IMAGE_DOS_HEADER ) )
	{
		hMap = CreateFileMappingA( hFile, NULL, PAGE_READONLY, 0, 0, NULL );
		if ( hMap )
			pBase = (const unsigned char *)MapViewOfFile( hMap, FILE_MAP_READ, 0, 0, 0 );
	}
	if ( pBase )
	{
		const ULONGLONG nSize = (ULONGLONG)fileSize.QuadPart;
		const IMAGE_DOS_HEADER *pDos = (const IMAGE_DOS_HEADER *)pBase;
		if ( pDos->e_magic == IMAGE_DOS_SIGNATURE && pDos->e_lfanew > 0 && (ULONGLONG)pDos->e_lfanew + sizeof( IMAGE_NT_HEADERS64 ) <= nSize )
		{
			const IMAGE_NT_HEADERS64 *pNt = (const IMAGE_NT_HEADERS64 *)( pBase + pDos->e_lfanew );
			const IMAGE_FILE_HEADER &fh = pNt->FileHeader;
			const IMAGE_SECTION_HEADER *pSections = (const IMAGE_SECTION_HEADER *)( (const unsigned char *)&pNt->OptionalHeader + fh.SizeOfOptionalHeader );
			const ULONGLONG symOfs = fh.PointerToSymbolTable;
			const ULONGLONG nSyms = fh.NumberOfSymbols;
			const ULONGLONG strOfs = symOfs + nSyms * IMAGE_SIZEOF_SYMBOL;
			if ( pNt->Signature == IMAGE_NT_SIGNATURE && symOfs && strOfs + 4 <= nSize &&
				(const unsigned char *)( pSections + fh.NumberOfSections ) <= pBase + nSize )
			{
				const ULONGLONG strSize = *(const DWORD *)( pBase + strOfs );
				ULONGLONG iBest = ~0ull;
				DWORD bestRva = 0;
				for ( ULONGLONG i = 0; i < nSyms; i += 1 + ( (const IMAGE_SYMBOL *)( pBase + symOfs + i * IMAGE_SIZEOF_SYMBOL ) )->NumberOfAuxSymbols )
				{
					const IMAGE_SYMBOL *pSym = (const IMAGE_SYMBOL *)( pBase + symOfs + i * IMAGE_SIZEOF_SYMBOL );
					// Functions only (derived type "function" in bits 4-5 of Type).
					if ( ( pSym->Type & 0x30 ) != 0x20 || pSym->SectionNumber <= 0 || pSym->SectionNumber > fh.NumberOfSections )
						continue;
					const DWORD symRva = pSections[ pSym->SectionNumber - 1 ].VirtualAddress + pSym->Value;
					if ( symRva <= rva && ( iBest == ~0ull || symRva > bestRva ) )
					{
						iBest = i;
						bestRva = symRva;
					}
				}
				if ( iBest != ~0ull )
				{
					const IMAGE_SYMBOL *pSym = (const IMAGE_SYMBOL *)( pBase + symOfs + iBest * IMAGE_SIZEOF_SYMBOL );
					char szRaw[ 1024 ];
					if ( pSym->N.Name.Short )
					{
						memcpy( szRaw, pSym->N.ShortName, 8 );
						szRaw[ 8 ] = 0;
					}
					else
					{
						ULONGLONG o = pSym->N.Name.Long, n = 0;
						while ( o + n < strSize && strOfs + o + n < nSize && n < sizeof( szRaw ) - 1 && pBase[ strOfs + o + n ] )
						{
							szRaw[ n ] = pBase[ strOfs + o + n ];
							++n;
						}
						szRaw[ n ] = 0;
					}
					CrashDemangle( szRaw, pszName, nNameSize );
					*pOffset = rva - bestRva;
					bFound = true;
				}
			}
		}
		UnmapViewOfFile( pBase );
	}
	if ( hMap )
		CloseHandle( hMap );
	CloseHandle( hFile );
	return bFound;
}

// Nearest exported function at or below rva, for modules without symbols (system DLLs).
static bool CrashLookupExport( HMODULE hModule, DWORD64 rva, char *pszName, size_t nNameSize, DWORD64 *pOffset )
{
	const unsigned char *pBase = (const unsigned char *)hModule;
	const IMAGE_DOS_HEADER *pDos = (const IMAGE_DOS_HEADER *)pBase;
	if ( pDos->e_magic != IMAGE_DOS_SIGNATURE )
		return false;
	const IMAGE_NT_HEADERS64 *pNt = (const IMAGE_NT_HEADERS64 *)( pBase + pDos->e_lfanew );
	if ( pNt->Signature != IMAGE_NT_SIGNATURE || pNt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT )
		return false;
	const IMAGE_DATA_DIRECTORY &dir = pNt->OptionalHeader.DataDirectory[ IMAGE_DIRECTORY_ENTRY_EXPORT ];
	if ( !dir.VirtualAddress || !dir.Size )
		return false;
	const IMAGE_EXPORT_DIRECTORY *pExp = (const IMAGE_EXPORT_DIRECTORY *)( pBase + dir.VirtualAddress );
	const DWORD *pNames = (const DWORD *)( pBase + pExp->AddressOfNames );
	const WORD *pOrdinals = (const WORD *)( pBase + pExp->AddressOfNameOrdinals );
	const DWORD *pFunctions = (const DWORD *)( pBase + pExp->AddressOfFunctions );
	const char *pszBest = NULL;
	DWORD bestRva = 0;
	for ( DWORD i = 0; i < pExp->NumberOfNames; ++i )
	{
		if ( pOrdinals[ i ] >= pExp->NumberOfFunctions )
			continue;
		const DWORD funcRva = pFunctions[ pOrdinals[ i ] ];
		if ( funcRva >= dir.VirtualAddress && funcRva < dir.VirtualAddress + dir.Size )
			continue;	// forwarder string, not code
		if ( funcRva <= rva && ( !pszBest || funcRva > bestRva ) )
		{
			pszBest = (const char *)( pBase + pNames[ i ] );
			bestRva = funcRva;
		}
	}
	if ( !pszBest )
		return false;
	CrashDemangle( pszBest, pszName, nNameSize );
	*pOffset = rva - bestRva;
	return true;
}

static void CrashPrintSymbolized( HANDLE hFile, int iFrame, DWORD64 addr )
{
	HMODULE hModule = NULL;
	char szModule[ MAX_PATH ] = "?";
	if ( !GetModuleHandleExA( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &hModule ) || !hModule )
	{
		CrashPrintf( hFile, "  #%-2d 0x%016llx  ?\r\n", iFrame, (unsigned long long)addr );
		return;
	}
	GetModuleFileNameA( hModule, szModule, sizeof( szModule ) );
	const char *pszName = strrchr( szModule, '\\' );
	pszName = pszName ? pszName + 1 : szModule;
	const DWORD64 rva = addr - (DWORD64)hModule;
	// A return address can be the first byte after a call at the very end of a
	// function (noreturn callees), so callers are looked up one byte earlier.
	const DWORD64 lookupRva = iFrame ? rva - 1 : rva;
	char szSymbol[ 768 ];
	DWORD64 offset = 0;
	if ( CrashLookupSymbol( szModule, lookupRva, szSymbol, sizeof( szSymbol ), &offset ) )
		CrashPrintf( hFile, "  #%-2d %s!%s+0x%llx\r\n", iFrame, pszName, szSymbol, (unsigned long long)( offset + rva - lookupRva ) );
	else if ( CrashLookupExport( hModule, lookupRva, szSymbol, sizeof( szSymbol ), &offset ) )
		CrashPrintf( hFile, "  #%-2d %s!%s+0x%llx  (nearest export)\r\n", iFrame, pszName, szSymbol, (unsigned long long)( offset + rva - lookupRva ) );
	else
		CrashPrintf( hFile, "  #%-2d %s+0x%llx\r\n", iFrame, pszName, (unsigned long long)rva );
}

static LONG WINAPI CrashUnhandledExceptionFilter( EXCEPTION_POINTERS *pInfo )
{
	static volatile LONG s_bInHandler = 0;
	if ( InterlockedExchange( &s_bInHandler, 1 ) )
		return EXCEPTION_CONTINUE_SEARCH;

	SYSTEMTIME st;
	GetLocalTime( &st );
	char szBase[ MAX_PATH ], szTxt[ MAX_PATH ], szDmp[ MAX_PATH ];
	_snprintf( szBase, sizeof( szBase ), "%scrash_%04d%02d%02d_%02d%02d%02d", g_szCrashDir,
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond );
	_snprintf( szTxt, sizeof( szTxt ), "%s.txt", szBase );
	_snprintf( szDmp, sizeof( szDmp ), "%s.dmp", szBase );

	DWORD64 frames[ 64 ];
	int nFrames = 0;
	HANDLE hFile = CreateFileA( szTxt, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
	if ( hFile != INVALID_HANDLE_VALUE )
	{
		EXCEPTION_RECORD *pRec = pInfo->ExceptionRecord;
		CONTEXT ctx = *pInfo->ContextRecord;
		CrashPrintf( hFile, "Portal 2 crash: exception 0x%08lx at 0x%016llx, thread %lu\r\n",
			pRec->ExceptionCode, (unsigned long long)(DWORD64)pRec->ExceptionAddress, GetCurrentThreadId() );
		if ( pRec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && pRec->NumberParameters >= 2 )
		{
			CrashPrintf( hFile, "Access violation %s 0x%016llx\r\n",
				pRec->ExceptionInformation[ 0 ] == 0 ? "reading" : ( pRec->ExceptionInformation[ 0 ] == 1 ? "writing" : "executing" ),
				(unsigned long long)pRec->ExceptionInformation[ 1 ] );
		}
		CrashPrintf( hFile, "\r\nrip=%016llx rsp=%016llx rbp=%016llx\r\nrax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\r\n"
			"rsi=%016llx rdi=%016llx r8 =%016llx r9 =%016llx\r\n\r\nStack:\r\n",
			ctx.Rip, ctx.Rsp, ctx.Rbp, ctx.Rax, ctx.Rbx, ctx.Rcx, ctx.Rdx, ctx.Rsi, ctx.Rdi, ctx.R8, ctx.R9 );

		// Unwind with the x64 unwind tables (.pdata), which GCC emits too.
		for ( int iFrame = 0; iFrame < 64 && ctx.Rip; ++iFrame )
		{
			frames[ nFrames++ ] = ctx.Rip;
			CrashPrintAddress( hFile, iFrame, ctx.Rip );
			DWORD64 imageBase = 0;
			PRUNTIME_FUNCTION pFunc = RtlLookupFunctionEntry( ctx.Rip, &imageBase, NULL );
			if ( pFunc )
			{
				PVOID handlerData = NULL;
				DWORD64 establisherFrame = 0;
				RtlVirtualUnwind( UNW_FLAG_NHANDLER, imageBase, ctx.Rip, pFunc, &ctx, &handlerData, &establisherFrame, NULL );
			}
			else
			{
				// Leaf function: the return address is at [rsp].
				if ( IsBadReadPtr( (void *)ctx.Rsp, sizeof( DWORD64 ) ) )
					break;
				ctx.Rip = *(DWORD64 *)ctx.Rsp;
				ctx.Rsp += sizeof( DWORD64 );
			}
		}
		CrashPrintf( hFile, "\r\nResolve a frame: addr2line -f -C -e <game>\\bin\\<module> <addr2line address>\r\n" );
		CloseHandle( hFile );
	}

	// Minidump through dbghelp, loaded at crash time so the launcher doesn't link it.
	typedef BOOL ( WINAPI *MiniDumpWriteDump_t )( HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION );
	HMODULE hDbgHelp = LoadLibraryA( "dbghelp.dll" );
	MiniDumpWriteDump_t pfnWriteDump = hDbgHelp ? (MiniDumpWriteDump_t)GetProcAddress( hDbgHelp, "MiniDumpWriteDump" ) : NULL;
	bool bDump = false;
	if ( pfnWriteDump )
	{
		HANDLE hDump = CreateFileA( szDmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
		if ( hDump != INVALID_HANDLE_VALUE )
		{
			MINIDUMP_EXCEPTION_INFORMATION mei;
			mei.ThreadId = GetCurrentThreadId();
			mei.ExceptionPointers = pInfo;
			mei.ClientPointers = FALSE;
			bDump = !!pfnWriteDump( GetCurrentProcess(), GetCurrentProcessId(), hDump,
				(MINIDUMP_TYPE)( MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules ),
				&mei, NULL, NULL );
			CloseHandle( hDump );
			if ( !bDump )
				DeleteFileA( szDmp );
		}
	}

	// Function names last: they come from each module's file on disk and are
	// demangled on the heap, which can fail if the heap is what broke, so the
	// raw stack and the minidump are written first.
	if ( nFrames )
	{
		HANDLE hAppend = CreateFileA( szTxt, FILE_APPEND_DATA, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
		if ( hAppend != INVALID_HANDLE_VALUE )
		{
			CrashPrintf( hAppend, "\r\nStack with function names:\r\n" );
			for ( int i = 0; i < nFrames; ++i )
				CrashPrintSymbolized( hAppend, i, frames[ i ] );
			CrashPrintf( hAppend, "\r\nSource lines, and the objects near the fault (from the .dmp):\r\n"
				"  python build_support/crash_report.py %s\r\n", bDump ? szDmp : szTxt );
			CloseHandle( hAppend );
		}
	}

	char szMsg[ 1024 ];
	_snprintf( szMsg, sizeof( szMsg ), "Portal 2 crashed (exception 0x%08lx).\n\nReport: %s%s%s",
		pInfo->ExceptionRecord->ExceptionCode, szTxt, bDump ? "\nMinidump: " : "", bDump ? szDmp : "" );
	MessageBoxA( NULL, szMsg, "Portal 2", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND );
	return EXCEPTION_EXECUTE_HANDLER;
}

static void InstallCrashHandler( const char *pszExePath )
{
	strncpy( g_szCrashDir, pszExePath, sizeof( g_szCrashDir ) - 1 );
	char *pSlash = strrchr( g_szCrashDir, '\\' );
	if ( pSlash )
		pSlash[ 1 ] = 0;
	else
		g_szCrashDir[ 0 ] = 0;
	SetUnhandledExceptionFilter( CrashUnhandledExceptionFilter );
}
#endif

int APIENTRY WinMain( HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow )
{
#if defined( _WIN64 ) && !defined( _X360 )
	{
		char szExe[ MAX_PATH ];
		if ( GetModuleFileNameA( hInstance, szExe, sizeof( szExe ) ) )
			InstallCrashHandler( szExe );
	}
#endif

	// Declare DPI awareness before any window exists. A DPI-unaware process gets
	// virtualized (scaled) cursor coordinates: at 200% display scaling, mouselook's
	// GetCursorPos/SetCursorPos recentering rounds small moves (a laptop trackpad's
	// 1-2 pixels per frame) to zero, so the camera doesn't turn. Looked up at run
	// time: SetProcessDPIAware is Vista+.
	{
		typedef BOOL ( WINAPI *SetProcessDPIAware_t )( void );
		HMODULE hUser32 = GetModuleHandleA( "user32.dll" );
		SetProcessDPIAware_t pfnSetProcessDPIAware = hUser32 ? (SetProcessDPIAware_t)GetProcAddress( hUser32, "SetProcessDPIAware" ) : NULL;
		if ( pfnSetProcessDPIAware )
			pfnSetProcessDPIAware();
	}

	// Must add 'bin' to the path....
	char* pPath = getenv("PATH");

	// Use the .EXE name to determine the root directory
	char moduleName[ MAX_PATH ];
	char szBuffer[4096];
	if ( !GetModuleFileName( hInstance, moduleName, MAX_PATH ) )
	{
		MessageBox( 0, "Failed calling GetModuleFileName", "Launcher Error", MB_OK );
		return 0;
	}

	// Get the root directory the .exe is in
	char* pRootDir = GetBaseDir( moduleName );

#ifdef _DEBUG
	int len = 
#endif
	_snprintf( szBuffer, sizeof( szBuffer ), "PATH=%s\\bin\\;%s", pRootDir, pPath );
	szBuffer[sizeof( szBuffer ) - 1] = '\0';
	assert( len < sizeof( szBuffer ) );
	_putenv( szBuffer );

	// Assemble the full path to our "launcher.dll"
	_snprintf( szBuffer, sizeof( szBuffer ), "%s\\bin\\launcher.dll", pRootDir );
	szBuffer[sizeof( szBuffer ) - 1] = '\0';

	// STEAM OK ... filesystem not mounted yet
#if defined(_X360)
	HINSTANCE launcher = LoadLibrary( szBuffer );
#else
	HINSTANCE launcher = LoadLibraryEx( szBuffer, NULL, LOAD_WITH_ALTERED_SEARCH_PATH );
#endif
	if ( !launcher )
	{
		char *pszError;
		FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPTSTR)&pszError, 0, NULL);

		char szBuf[1024];
		_snprintf(szBuf, sizeof( szBuf ), "Failed to load the launcher DLL:\n\n%s", pszError);
		szBuf[sizeof( szBuf ) - 1] = '\0';
		MessageBox( 0, szBuf, "Launcher Error", MB_OK );

		LocalFree(pszError);
		return 0;
	}

	LauncherMain_t main = (LauncherMain_t)GetProcAddress( launcher, "LauncherMain" );
	return main( hInstance, hPrevInstance, lpCmdLine, nCmdShow );
}

#elif defined( SN_TARGET_PS3 )

#if defined( __GCC__ )
#define COMPILER_GCC
#elif defined( __SNC__ )
#define COMPILER_SNC
#endif
#include "../public/tls_ps3.h"
#include "sys/process.h"

// We need to avoid printf before we
// configure our custom memory allocator
#define printf(...) ((void)0)
#include "../common/ps3/ps3_helpers.h"
#include "../common/ps3/ps3_patchdrm_helpers.h"

#ifdef APPCHANGELISTVERSION
// write the changelist number into the executable so that the GUID changes between builds. 
// previously, setting the version number via the SYS_MODULE_INFO was good enough to do
// this, but not after sdk 350. 
volatile unsigned int clnumber = APPCHANGELISTVERSION;
__attribute__ ((noinline)) void DummyFuncForUpdatingGUIDs( char *pOut )
{
	sprintf( pOut, "%x", clnumber );
}
#else // absent appchangelistversion, invent one
volatile unsigned int clnumber = 0;
#define DUMMY_VER_STRING __DATE__ " " __TIME__
volatile char dummyVersionDateString[] = DUMMY_VER_STRING "\n";
__attribute__ ((noinline)) void DummyFuncForUpdatingGUIDs( char *pOut )
{
	sprintf( pOut, DUMMY_VER_STRING );
}
#undef DUMMY_VER_STRING
#endif

// 1 Mb stack is maximum allowed for the main thread
// and we will make good use of it
SYS_PROCESS_PARAM( 1001, 1 * 1024 * 1024 )

/////////////////////////////////////////////////////////////////////////////////////////////////////
// All thread-local storage must reside in the ELF and be exported for PRXes to use it
/////////////////////////////////////////////////////////////////////////////////////////////////////
__thread TLSGlobals gTLSGlobals =
{
	// TLS values/flags
	/*nThreadLocalStateIndex*/		0,
	/*TLSValues*/					{ NULL },
	/*TLSFlags*/					{ false },
	/*bWaitObjectsCreated*/			false,
	/*WaitObjectsSemaphore*/		0,
	/*pCurThread*/					NULL,
	/*nThreadID*/					0,
	
	// Engine TLS data (zip/console/splitslot)
	/*uiEngineZipLastErrorZ*/		0,
	/*bEngineConsoleIsInSpew*/		false,
	/*pEngineSplitSlot*/			NULL,

	// Malloc debugging TLS data
	/*pMallocDbgInfoStack*/			NULL,
	/*nMallocDbgInfoStackDepth*/	0,

	// Filesystem read filename buffer
	/*pFileSystemReadFilename*/		NULL,

	// Material system render context
	/*pMaterialSystemRenderContext*/ NULL,

	// Physics virtual mesh frame locks
	/*pPhysicsVirtualMeshFrameLocks*/ NULL,
	
	/*bNormalQuitRequested*/ false
};
TLSGlobals *GetTLSGlobals_ELF() { return &gTLSGlobals; }

extern CPs3ContentPathInfo g_Ps3GameDataPathInfo;

template< typename BaseStruct >
struct PS3MainParameters : public BaseStruct
{
	PS3MainParameters() { memset( this, 0, sizeof( BaseStruct ) ); BaseStruct::cbSize = sizeof( BaseStruct ); }
};

#ifndef DLL_EXT_STRING
// This is a trick to get the DLL extension off the -D option on the command line.
#define DLLExtTokenPaste(x) #x
#define DLLExtTokenPaste2(x) DLLExtTokenPaste(x)
#define DLL_EXT_STRING DLLExtTokenPaste2( _DLL_EXT )
#endif // ! DLL_EXT_STRING

struct PS3_Launch_t
{
	explicit PS3_Launch_t( char const *szPrxName, PS3_PrxLoadParametersBase_t *pParams, char *buf, int buflen = CELL_GAME_PATH_MAX ) :
		m_pPrxParams( pParams ), m_iResult( -1 )
	{
		if ( g_Ps3GameDataPathInfo.IsPatched() )
		{
			snprintf( buf, buflen, "%s/%s/%s" DLL_EXT_STRING, g_Ps3GameDataPathInfo.GamePatchBasePath(), "bin", szPrxName );
			m_iResult = PS3_PrxLoad( buf, m_pPrxParams );
		}
		if ( m_iResult < CELL_OK )
		{
			snprintf( buf, buflen, "%s/%s" DLL_EXT_STRING, g_Ps3GameDataPathInfo.PrxPath(), szPrxName );
			m_iResult = PS3_PrxLoad( buf, m_pPrxParams );
		}
		if ( m_iResult < CELL_OK )
		{
			printf( "ERROR: %s PRX load failed: 0x%08x\n", szPrxName, m_iResult );
		}
		else
		{
			printf( "Loaded: %s (0x%08x)\n", szPrxName, m_iResult );
		}
	}

	PS3_PrxLoadParametersBase_t *m_pPrxParams;
	int m_iResult;
};

#if defined( SN_TARGET_PS3 )
void TunerMarkerPush( const char * pName )
{
#if defined( VPROF_SN_LEVEL )
	snPushMarker( pName );
#endif
}

void TunerMarkerPop()
{
#if defined( VPROF_SN_LEVEL )
	snPopMarker();
#endif
}

// this is debug-only counter; never use it for anything other than debugging!
uint64_t g_nDebugSwapBufferCount = 0; 
void TunerSwapBufferMarker()
{
	// this dummy function is only required as a patch-through for Tuner that attaches to the game after the game has been started, as a convenience funciton/
	// it must be called at every frame boundary (presumably at/after psglSwap )
	g_nDebugSwapBufferCount++;
}
#endif

PS3_PrxModuleEntry_t *g_pPrxModulesList = NULL;
PS3_PrxModuleEntry_t ** PS3_PrxGetModulesList() { return &g_pPrxModulesList; }


void TestThreadProc( uint64_t id )
{
	printf( "Hello from PPU thread %lld\n", id );
	sys_ppu_thread_exit( id );
}

void TestThreads( int nLevel = 0)
{
	printf("testing threads\n");
	const int numThreads = 20;
	sys_ppu_thread_t id[numThreads];
	for( int i = 0;i < numThreads; ++i )
	{
		if( nLevel > 0 )
			TestThreads( nLevel - 1 );
		if( CELL_OK != sys_ppu_thread_create( &id[i], TestThreadProc, i, 1001, 64*1024, SYS_PPU_THREAD_CREATE_JOINABLE, "SimpleThread" ) )
		{
			printf("ERROR: cannot create thread\n");
			return;
		}
	}
	
	for( int i = 0;i < numThreads; ++i )
	{
		uint64_t res;
		sys_ppu_thread_join( id[i], &res );
		if( res != i )
		{
			printf("ERROR: invalid thread return value\n");
			return;
		}
	}
}


static bool ProcessPatchDrmAsset( Ps3PatchDrm::PatchDrmAsset_t const *p )
{
	if ( !p->uiFlags )
		return true;

	const SceNpDrmKey npdrmkey = PS3_GAME_NPDRM_KLICENSE_KEY;
	char szPath[1024] = {0};
	snprintf( szPath, sizeof( szPath ), "%s/%s", g_Ps3GameDataPathInfo.GamePatchBasePath(), p->szFileName );
	int err = sceNpDrmIsAvailable( &npdrmkey, szPath );
	if ( err )
	{
		printf( "ERROR: SONY DRM check failed on `%s` with err=%d\n", p->szFileName, err );
		return false;
	}
	if( gTLSGlobals.bNormalQuitRequested )
	{
		printf( "QUIT: SONY DRM check on `%s` resulted in QUIT notification\n", p->szFileName );
		return false;
	}
	return true;
}
static bool ProcessPatchDrmAssets()
{
	char const *szAppPatchVer = g_Ps3GameDataPathInfo.GamePatchAppVer();
	Ps3PatchDrm::PatchDrmAsset_t const *p = Ps3PatchDrm::GetPatchDrmAssets( szAppPatchVer );
	if ( !p )
		return true;

	//
	// Init NP
	//

	int ret = cellSysmoduleLoadModule( CELL_SYSMODULE_SYSUTIL_NP );
	if ( ret != CELL_OK )
	{
		printf( "ERROR : cellSysmoduleLoadModule( CELL_SYSMODULE_SYSUTIL_NP ) = 0x%x\n", ret );
		return false;
	}

	int8_t stackpool[ SCE_NP_MIN_POOL_SIZE + 16 ];
	int8_t *pNP_pool = reinterpret_cast<int8_t*>( ( reinterpret_cast<uintptr_t>(stackpool) + 7 )&~7 ); // 8-byte aligned per docs
	ret = sceNpInit( SCE_NP_MIN_POOL_SIZE, pNP_pool );
	if (ret < 0) 
	{
		printf( "ERROR: sceNpInit() failed. ret = 0x%x\n", ret );
		cellSysmoduleUnloadModule( CELL_SYSMODULE_SYSUTIL_NP );
		return false;
	}

	//
	// Perform DRM keys registration
	//

	for ( ; p && p->szFileName; ++ p )
	{
		if ( !ProcessPatchDrmAsset( p ) )
			return false;
	}

	// Stop using NP for now
	sceNpTerm();
	cellSysmoduleUnloadModule( CELL_SYSMODULE_SYSUTIL_NP );

	return true;
}


int MainImpl( int argc, char *argv[] )
{
// #ifdef _CERT // possibly enable it for ship to disable command line cheating?
#if 0
	// Disable command line support for shipping unless -certcmdline specified
	if ( ( argc > 1 ) && !strcmp( argv[1], "-certcmdline" ) )
	{
		argc = 1;
	}
#endif

	// this is the very first timing message, before tier0 is even initialized and we can use any 
	// logging or timing facilities; this is the baseline to measure loading times
	cell::fios::abstime_t fiosLaunchTime = cell::fios::FIOSGetCurrentTime();
	
#ifndef _CERT
	{
		double flTime = cell::fios::FIOSAbstimeToMicroseconds( fiosLaunchTime ) * 1e-6;
		char buffer[4096];
		int nMessageSize = snprintf(buffer, sizeof(buffer), "--------------------------------------\n 0.0000 / %8.4f : launcher_main(", flTime );
		for( int i = 0;i < argc && nMessageSize < sizeof(buffer)-4; ++i )
		{
			// add delimiters
			if( i > 0 )
				buffer[nMessageSize++] = ',';
			nMessageSize += snprintf( buffer + nMessageSize, sizeof(buffer) - nMessageSize, " \"%s\"", argv[i] );
		}																				    
		nMessageSize += snprintf(buffer + nMessageSize, sizeof(buffer) - nMessageSize, " )\n" );
		unsigned wrote;
		sys_tty_write( SYS_TTYP6, buffer, nMessageSize, &wrote );
	}
#endif

	// this is a dummy operation to force the compiler to not elide the
	// changelist GUID. It's really necessary, because otherwise the compiler
	// will notice the function isn't called, and elide it, and the GUID string,
	// altogether. Because the compiler "can't" know what argc will be, it has
	// to compile in the function call here. This is the only way to guarantee
	// that different builds will have different GUIDs, because we don't often
	// change launcher_main between versions, and the PRXes don't get individual
	// GUIDs in the dump. 
	// Don't pass in more than one million commandline 
	// parameters or this will corrupt the one millionth.
	if ( argc > 100000000 )
	{
		DummyFuncForUpdatingGUIDs( argv[100000000] );
	}



	char path[CELL_GAME_PATH_MAX];
	bool bDevHddCfgOnly = false;
	bool bRunLauncherMain = true;
	bool bSupportPathLegacyArgs = true;
	bool bEnableMlaa = true;
	unsigned int uiInitFlags = CPs3ContentPathInfo::INIT_RETAIL_MODE;		// assume that if no arguments are specified we are going to run in retail mode
	
	// uncomment the following in order to allow starting game in /app_home from XMB (shortcutting creating disk image)
	// uiInitFlags = CPs3ContentPathInfo::INIT_PRX_APP_HOME | CPs3ContentPathInfo::INIT_IMAGE_APP_HOME;

	for ( int k = 0; k < argc; ++ k )
	{
		if( !strcmp( "-noMlaa", argv[k] ) )
		{
			bEnableMlaa = false;
		}
		else if ( !strcmp( "-errorrenderloop", argv[k] ) )
		{
			return -1;
		}
		else if ( !strcmp( "-devhddcfgonly", argv[k] ) )
		{
			bDevHddCfgOnly = true;
		}
		else if ( !strcmp( "-nolaunchermain", argv[k] ) )
		{
			bRunLauncherMain = false;
		}
		else if ( !strcmp( "-syscacheclear", argv[k] ) )
		{
			uiInitFlags |= CPs3ContentPathInfo::INIT_SYS_CACHE_CLEAR;
		}
		else if ( !strncmp( "-path_retail", argv[k], 12 ) )
		{
			bSupportPathLegacyArgs = false;
			if ( argv[k][12] )
				uiInitFlags &=~CPs3ContentPathInfo::INIT_RETAIL_MODE;
		}
		else if ( !strncmp( "-path_prx_", argv[k], 10 ) )
		{
			char chPrxPathMode = argv[k][10];
			switch ( chPrxPathMode )
			{
			case 'h': uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_ON_HDD; break;
			case 'b': uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_ON_BDVD; break;
			case 'a': uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_APP_HOME; break;
			}
		}
		else if ( !strncmp( "-path_img_", argv[k], 10 ) )
		{
			char chPrxPathMode = argv[k][10];
			switch ( chPrxPathMode )
			{
			case 'h': uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_ON_HDD; break;
			case 'b': uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_ON_BDVD; break;
			case 'a': uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_APP_HOME; break;
			}
		}
				// LEGACY PARAMETERS because people are used to running with them (need to clean up some time later)
				else if ( bSupportPathLegacyArgs && !strcmp( "-dev", argv[k] ) )
				{
					uiInitFlags &=~CPs3ContentPathInfo::INIT_RETAIL_MODE;
					uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_APP_HOME;
					uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_APP_HOME;
				}
				else if ( bSupportPathLegacyArgs && !strcmp( "-ps3hd", argv[k] ) )
				{
					uiInitFlags &=~CPs3ContentPathInfo::INIT_RETAIL_MODE;
					uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_ON_HDD;
					uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_APP_HOME;
				}
				else if ( bSupportPathLegacyArgs && !strcmp( "-nops3hd", argv[k] ) )
				{
					uiInitFlags &=~CPs3ContentPathInfo::INIT_RETAIL_MODE;
					uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_APP_HOME;
					uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_APP_HOME;
				}
				else if ( bSupportPathLegacyArgs && !strcmp( "-dev_bdvd", argv[k] ) )
				{
					uiInitFlags &=~CPs3ContentPathInfo::INIT_RETAIL_MODE;
					uiInitFlags |= CPs3ContentPathInfo::INIT_IMAGE_ON_BDVD;
					uiInitFlags |= CPs3ContentPathInfo::INIT_PRX_APP_HOME;
				}
				// END LEGACY PARAMETERS
	}

	int iPathInfoInitResult = g_Ps3GameDataPathInfo.Init( uiInitFlags );
	if ( iPathInfoInitResult < 0 )
		return iPathInfoInitResult;

	if ( bDevHddCfgOnly )
		return 0;

	if ( !ProcessPatchDrmAssets() )
		return -1;

	PS3MainParameters< PS3_LoadTier0_Parameters_t > tier0;
	tier0.pfnGetTlsGlobals = GetTLSGlobals_ELF;
	tier0.pPS3PathInfo = &g_Ps3GameDataPathInfo;
	tier0.fiosLaunchTime = fiosLaunchTime;
	tier0.nCLNumber = clnumber;
	tier0.pfnPushMarker = TunerMarkerPush;
	tier0.pfnPopMarker = TunerMarkerPop;
	tier0.pfnSwapBufferMarker = TunerSwapBufferMarker;
	tier0.ppPrxModulesList = PS3_PrxGetModulesList();
	tier0.m_pGcmSharedData = &g_gcmSharedData;
	
	(void)bEnableMlaa; // we'll use it if we need to init GCM and start rendering right away
/*
	g_gcmSharedData.m_nIoMemorySize = bEnableMlaa ? 5 * 1024 * 1024 : 1 * 1024 * 1024;
	sys_addr_t pIoAddress = NULL;
	int nError = sys_memory_allocate( g_gcmSharedData.m_nIoMemorySize, SYS_MEMORY_PAGE_SIZE_1M, &pIoAddress );
	if( CELL_OK != nError || !pIoAddress )
	{
		// cannot allocate IO memory
		return -2;
	}
	
	int32 result = cellGcmInit( m_nCmdSize, m_nIoSize, m_pIoAddress );
	if ( result < CELL_OK )
		return result;

	g_gcmSharedData.m_pIoMemory = ( void* )pIoAddress;
*/
	
	PS3_Launch_t tier0Launch( "tier0", &tier0, path );
	if( tier0Launch.m_iResult < CELL_OK )
	{
		return -1;
	}

	int iAppRetCode = 0;
	PS3MainParameters< PS3_PrxLoadParametersBase_t > vstdlib;
	PS3_Launch_t vstdlibLaunch( "vstdlib", &vstdlib, path );
	if( vstdlibLaunch.m_iResult >= CELL_OK )
	{
		
	#ifndef NO_STEAM
		PS3MainParameters< PS3_PrxLoadParametersBase_t > steamapi;
		PS3_Launch_t steamapiLaunch( "steam_api", &steamapi, path );
		if ( steamapiLaunch.m_iResult >= CELL_OK )
		{
	#endif
			PS3MainParameters< PS3_LoadLauncher_Parameters_t > launcher;
			PS3_Launch_t launcherLaunch( "launcher", &launcher, path );

			if ( launcher.pfnLauncherMain )
			{
				printf( "Launching...\n" );
				iAppRetCode = bRunLauncherMain ? (*launcher.pfnLauncherMain)( argc, argv ) : 0;

				printf( "Shutting down...\n" );
				launcher.pfnLauncherShutdown();
			}
			else
			{
				printf( "ERROR: failed to obtain LauncherMain entry point!\n" );
			}
			PS3_PrxUnload( launcher.sysPrxId );
		
	#ifndef NO_STEAM
			PS3_PrxUnload( steamapi.sysPrxId );
		}
	#endif

		PS3_PrxUnload( vstdlib.sysPrxId );
	}

	// Before tier0 unloads make sure that there are no modules remaining loaded
	#if !defined( _CERT )
	for ( PS3_PrxModuleEntry_t *pEntry = *PS3_PrxGetModulesList(); pEntry; pEntry = pEntry->pNextModule )
	{
		if ( strstr( pEntry->chName, "/tier0" DLL_EXT_STRING ) )
			continue;

		unsigned int dummy;
		char const *szWarnMsg = "EXITING WITH PRX MODULE: ";
		sys_tty_write( SYS_TTYP6, szWarnMsg, strlen( szWarnMsg ), &dummy );
		
		sys_tty_write( SYS_TTYP6, pEntry->chName, strlen( pEntry->chName ), &dummy );
		
		szWarnMsg = "\n";
		sys_tty_write( SYS_TTYP6, szWarnMsg, strlen( szWarnMsg ), &dummy );
	}
	#endif

	tier0.pfnTier0Shutdown();
	PS3_PrxUnload( tier0.sysPrxId );

	return iAppRetCode;
}

void PS3ELF_CellSysutilCallback_Function(
									  uint64_t status,
									  uint64_t param,
									  void *userdata
									  )
{
	switch ( status )
	{
	case CELL_SYSUTIL_REQUEST_EXITGAME:
		gTLSGlobals.bNormalQuitRequested = true; // special flag to prevent the error screen from appearing
		break;
	}
}

int main( int argc, char *argv[] )
{
	int retval = cellSysutilRegisterCallback( 0, PS3ELF_CellSysutilCallback_Function, NULL ); // make sure callback is registered to set normal quit requested flag
	int nReturn = MainImpl( argc, argv );
	if( !gTLSGlobals.bNormalQuitRequested )
	{
		printf("no normal quit requested, starting error render loop\n");
		ErrorRenderLoop loop;
		loop.Run();
		printf("Error render loop finished\n");
	}

#if !defined( _CERT )
	if ( 1 )
	{
		unsigned int dummy;
		char const *szWarnMsg =
			(*PS3_PrxGetModulesList())
			? "------- WARNING: RETURNING FROM MAIN WITH PRX MODULES RUNNING --------\n"
			: "--------------------------------BYE-----------------------------------\n";
		sys_tty_write( SYS_TTYP6, szWarnMsg, strlen( szWarnMsg ), &dummy );
	}
#endif

	return nReturn;
}


#elif defined (POSIX)
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>

#include <sys/ucontext.h>
#include <stdint.h>
#include <dlfcn.h>
static void CrashHandler( int sig, siginfo_t *si, void *uctx )
{
	void *frames[64];
	int n = backtrace( frames, 64 );
	ucontext_t *uc = (ucontext_t *)uctx;
#if defined( OSX ) && ( defined( __aarch64__ ) || defined( __arm64__ ) )
	uintptr_t pc = uc ? (uintptr_t)uc->uc_mcontext->__ss.__pc : 0;
	uintptr_t lr = uc ? (uintptr_t)uc->uc_mcontext->__ss.__lr : 0;
#elif defined( OSX )
	uintptr_t pc = uc ? (uintptr_t)uc->uc_mcontext->__ss.__rip : 0;
	uintptr_t lr = 0;
#elif defined( __x86_64__ )
	uintptr_t pc = uc ? (uintptr_t)uc->uc_mcontext.gregs[REG_RIP] : 0;
	uintptr_t lr = 0;
#elif defined( __aarch64__ )
	uintptr_t pc = uc ? (uintptr_t)uc->uc_mcontext.pc : 0;
	uintptr_t lr = uc ? (uintptr_t)uc->uc_mcontext.regs[30] : 0;
#else
	uintptr_t pc = 0, lr = 0;
#endif
	Dl_info dli = {};
	dladdr( (void *)pc, &dli );
	fprintf( stderr, "\n=== CRASH SIGNAL %d addr=%p pc=%p (%s + %td) lr=%p ===\n",
		sig, si ? si->si_addr : NULL, (void *)pc,
		dli.dli_sname ? dli.dli_sname : "?",
		dli.dli_saddr ? (intptr_t)(pc - (uintptr_t)dli.dli_saddr) : 0,
		(void *)lr );
	fflush( stderr );
	backtrace_symbols_fd( frames, n, STDERR_FILENO );
	_exit( 128 + sig );
}

int main( int argc, char *argv[] )
{
	struct sigaction sa = {};
	sa.sa_sigaction = CrashHandler;
	sa.sa_flags = SA_SIGINFO;
	sigaction( SIGSEGV, &sa, NULL );
	sigaction( SIGBUS, &sa, NULL );
	sigaction( SIGABRT, &sa, NULL );
	sigaction( SIGTRAP, &sa, NULL );
#ifdef LINUX
	void *launcher = dlopen( "bin/launcher.so", RTLD_NOW );
#elif OSX
	void *launcher = dlopen( "bin/launcher.dylib", RTLD_NOW );

#else
#error
#endif
	if ( !launcher )
	{
		fprintf( stderr, "Failed to load the launcher (%s)\n", dlerror() );
		return 0;
	}
	
	LauncherMain_t main = (LauncherMain_t)dlsym( launcher, "LauncherMain" );
	if ( !main )
	{
		fprintf( stderr, "Failed to load the launcher entry proc\n" );
		return 0;
	}

	return main( argc, argv );
}

#else
#error
#endif // WIN32 || POSIX


#else // X360
//-----------------------------------------------------------------------------
// 360 Quick and dirty command line parsing. Returns true if key found,
// false otherwise. Caller can optionally get next argument.
//-----------------------------------------------------------------------------
bool ParseCommandLineArg( const char *pCmdLine, const char* pKey, char* pValueBuff = NULL, int valueBuffSize = 0 )
{
	int keyLen = (int)strlen( pKey );
	const char* pArg = pCmdLine;
	for ( ;; )
	{
		// scan for match
		pArg = strstr( (char*)pArg, pKey );
		if ( !pArg )
		{
			return false;
		}
		
		// found, but could be a substring
		if ( pArg[keyLen] == '\0' || pArg[keyLen] == ' ' )
		{
			// exact match
			break;
		}

		pArg += keyLen;
	}

	if ( pValueBuff )
	{
		// caller wants next token
		// skip past key and whitespace
		pArg += keyLen;
		while ( *pArg == ' ' )
		{
			pArg++;
		}

		int i;
		for ( i=0; i<valueBuffSize; i++ )
		{
			pValueBuff[i] = *pArg;
			if ( *pArg == '\0' || *pArg == ' ' )
				break;
			pArg++;
		}
		pValueBuff[i] = '\0';
	}
	
	return true;
}

//-----------------------------------------------------------------------------
// 360 Quick and dirty command line arg stripping.
//-----------------------------------------------------------------------------
void StripCommandLineArg( const char *pCmdLine, char *pNewCmdLine, const char *pStripArg )
{
	// cannot operate in place
	assert( pCmdLine != pNewCmdLine );

	int numTotal = strlen( pCmdLine ) + 1;
	const char* pArg = strstr( pCmdLine, pStripArg );
	if ( !pArg )
	{
		strcpy( pNewCmdLine, pCmdLine );
		return;
	}

	int numDiscard = strlen( pStripArg );
	while ( pArg[numDiscard] && ( pArg[numDiscard] != '-' && pArg[numDiscard] != '+' ) )
	{
		// eat whitespace up to the next argument
		numDiscard++;
	}

	memcpy( pNewCmdLine, pCmdLine, pArg - pCmdLine );
	memcpy( pNewCmdLine + ( pArg - pCmdLine ), (void*)&pArg[numDiscard], numTotal - ( pArg + numDiscard - pCmdLine  ) );

	// ensure we don't leave any trailing whitespace, occurs if last arg is stripped
	int len = strlen( pNewCmdLine );
	while ( len > 0 &&  pNewCmdLine[len-1] == ' ' )
	{
		len--;
	}
	pNewCmdLine[len] = '\0';
}

//-----------------------------------------------------------------------------
// 360 Conditional spew
//-----------------------------------------------------------------------------
void Spew( const char *pFormat, ... )
{
#if defined( _DEBUG )
	char	msg[2048];
	va_list	argptr;

	va_start( argptr, pFormat );
	vsprintf( msg, pFormat, argptr );
	va_end( argptr );

	OutputDebugString( msg );
#endif
}

//-----------------------------------------------------------------------------
// Get the new entry point and command line
//-----------------------------------------------------------------------------
LauncherMain_t GetLaunchEntryPoint( char *pNewCommandLine )
{
	HMODULE		hModule;
	char		*pCmdLine;

	// determine source of our invocation, internal or external
	// a valid launch payload will have an embedded command line
	// command line could be from internal restart in dev or retail mode
	CXboxLaunch xboxLaunch;
	int payloadSize;
	unsigned int launchID;
	char *pPayload;
	bool bInternalRestart = xboxLaunch.GetLaunchData( &launchID, (void**)&pPayload, &payloadSize );
	if ( !bInternalRestart || !payloadSize || launchID != VALVE_LAUNCH_ID )
	{
		// could be first time, get command line from system
		pCmdLine = GetCommandLine();
		if ( !stricmp( pCmdLine, "\"default.xex\"" ) )
		{
			// matches retail xex and no arguments, mut be first time retail launch
			pCmdLine = "default.xex";
#if defined( _MEMTEST )
			pCmdLine = "default.xex +mat_picmip 2";
#endif
		}
	}
	else
	{
		// get embedded command line from payload
		pCmdLine = pPayload;
	}

	int launchFlags = 0;
	if ( launchID == VALVE_LAUNCH_ID )
	{
		launchFlags = xboxLaunch.GetLaunchFlags();
	}
#if !defined( _CERT )
	if ( launchFlags & LF_ISDEBUGGING )
	{
		while ( !DmIsDebuggerPresent() )
		{
		}

		Sleep( 1000 );
		Spew( "Resuming debug session.\n" );
	}
#endif

	// unforunately, the xbox erases its internal store upon first fetch
	// must re-establish it so the payload that contains other data (past command line) can be accessed by the game
	// the launch data will be owned by tier0 and supplied to game
	if ( launchID == VALVE_LAUNCH_ID )
	{
		xboxLaunch.SetLaunchData( pPayload, payloadSize, launchFlags );
	}
#if defined( _DEMO )
	else if ( pPayload && payloadSize )
	{
		// not our data
		// restore the launch data as expected
		xboxLaunch.SetLaunchData( pPayload, payloadSize, LF_UNKNOWNDATA );
	}
#endif

#if defined( _DEMO )
	// the demo version cannot trust launch environment
	// Kiosk or Magazines launch in unpredictable ways with unknown paths
	// MUST slam the command line!!!
#if !defined( _CERT )
	// take the command line as specified by the debugger
	if ( !DmIsDebuggerPresent() )
	{
		pCmdLine = "default.xex";
	}
#else
	pCmdLine = "default.xex";
#endif
#endif

	// The 360 has no paths and therefore the xex must reside in the same location as the dlls.
	// Only the xex must reside locally, on the box, but the dlls can be mounted from the remote share.
	// Resolve all known implicitly loaded dlls to be explicitly loaded now to allow their remote location.
	const char *pImplicitDLLs[] =
	{
		"tier0_360.dll",
		"vstdlib_360.dll",
		"vxbdm_360.dll",
		"launcher_360.dll",
	};

	// Corresponds to pImplicitDLLs. A dll load failure is only an error if that dll is tagged as required.
	const bool bDllRequired[] = 
	{
		true,	// tier0
		true,	// vstdlib
		false,	// vxbdm
		true,	// ???
	};

	char gameName[32];
	if ( !ParseCommandLineArg( pCmdLine, "-game", gameName, sizeof( gameName ) ) )
	{
#if defined( VPCGAME_STRING )
		strcpy( gameName, VPCGAME_STRING );
#endif
	}
	else
	{
		// sanitize a possible absolute game path back to expected game name
		char *pSlash = strrchr( gameName, '\\' );
		if ( pSlash )
		{
			memcpy( gameName, pSlash+1, strlen( pSlash+1 )+1 );
		}
	}

	// resolve which application gets launched
	// default is to application
	pImplicitDLLs[ARRAYSIZE( pImplicitDLLs )-1] = "launcher_360.dll";

	// the base path is the where the game is predominantly anchored
	// game runs from dvd only
	// this can only be the d: by definition on the xbox
	const char *pBasePath = "d:";

	// load all the dlls specified
	char dllPath[MAX_PATH];
	for ( int i=0; i<ARRAYSIZE( pImplicitDLLs ); i++ )
	{
		hModule = NULL;
		sprintf( dllPath, "%s\\bin\\%s", pBasePath, pImplicitDLLs[i] );
		hModule = LoadLibrary( dllPath );
		if ( !hModule && bDllRequired[i] )
		{
			Spew( "FATAL: Failed to load dll: '%s'\n", dllPath );
			return NULL;
		}
	}

	char cleanCommandLine[1024];
	char tempCommandLine[1024];
	StripCommandLineArg( pCmdLine, tempCommandLine, "-basedir" );
	StripCommandLineArg( tempCommandLine, cleanCommandLine, "-game" );

	// HACK: For ratings build, unlock everything. Remove this for later testing
	const char *pAdditionalArgs = "";
#if defined( RATINGSBUILD )
	pAdditionalArgs = "-dev -unlockchapters mp_mark_all_maps_complete";
#endif

	// set the alternate command line
	sprintf( pNewCommandLine, "%s -basedir %s -game %s\\%s %s", cleanCommandLine, pBasePath, pBasePath, gameName, pAdditionalArgs );

	// the 'main' export is guaranteed to be at ordinal 1
	// the library is already loaded, this just causes a lookup that will resolve against the shortname
	const char *pLaunchDllName = pImplicitDLLs[ARRAYSIZE( pImplicitDLLs )-1];
	hModule = LoadLibrary( pLaunchDllName );
	LauncherMain_t main = (LauncherMain_t)GetProcAddress( hModule, (LPSTR)1 );
	if ( !main )
	{
		Spew( "FATAL: 'LauncherMain' entry point not found in %s\n", pLaunchDllName );
		return NULL;
	}

	return main;
}

//-----------------------------------------------------------------------------
// 360 Application Entry Point.
//-----------------------------------------------------------------------------
VOID __cdecl main()
{
	char newCmdLine[1024];
	LauncherMain_t newMain = GetLaunchEntryPoint( newCmdLine );
	if ( newMain )
	{
		// 360 has no concept of instances, spoof one 
		newMain( (HINSTANCE)1, (HINSTANCE)0, (LPSTR)newCmdLine, 0 );
	}
}
#endif
