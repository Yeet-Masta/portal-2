// Shim for Mapbase's console message groups, used by the ResponseRules runtime
// fetched from Mapbase. Portal 2 has no console groups: route to DevMsg.
#pragma once
#include "tier0/dbg.h"
#define CON_GROUP_RESPONSE_SYSTEM 0
#define CGMsg( level, group, ... ) DevMsg( level, __VA_ARGS__ )
#define CGWarning( level, group, ... ) DevWarning( level, __VA_ARGS__ )
