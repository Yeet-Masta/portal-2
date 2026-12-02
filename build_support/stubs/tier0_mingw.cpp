//=============================================================================
// MinGW-w64 replacements for tier0 pieces that the MSVC build gets from
// MASM (cpuid64.asm) or from the P4/K8 PME code (excluded on MinGW).
//=============================================================================
#if defined( _WIN32 ) && defined( __GNUC__ )

#include <cpuid.h>
#include "tier0/platform.h"
#include "tier0/l2cache.h"

// Same contract as cpuid64.asm: argsPtr points at { eax, ebx, ecx, edx }
// (32-bit each); eax/ecx are inputs (leaf/subleaf), all four are outputs.
extern "C" void Cpuid64( void *argsPtr )
{
	unsigned int *regs = (unsigned int *)argsPtr;
	unsigned int a, b, c, d;
	__cpuid_count( regs[0], regs[2], a, b, c, d );
	regs[0] = a;
	regs[1] = b;
	regs[2] = c;
	regs[3] = d;
}

// L2 cache-miss sampling relied on P4 performance counters; report zero.
CL2Cache::CL2Cache() : m_nID( 0 ), m_pL2CacheEvent( NULL ), m_i64Start( 0 ), m_i64End( 0 ), m_iL2CacheMissCount( 0 ) {}
CL2Cache::~CL2Cache() {}
void CL2Cache::Start( void ) {}
void CL2Cache::End( void ) { m_iL2CacheMissCount = 0; }

#endif

#if defined( _WIN32 ) && defined( __GNUC__ )
// pme.cpp (P4/K8 performance-monitoring counters) is MSVC inline asm only and
// is not built on MinGW; keep the exports so engine.dll links.
#include "tier0/platform.h"
PLATFORM_INTERFACE void InitPME() {}
PLATFORM_INTERFACE void ShutdownPME() {}
#endif
