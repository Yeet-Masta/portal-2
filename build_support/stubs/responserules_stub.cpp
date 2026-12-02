//=============================================================================
// Minimal ResponseRules runtime for the port.
//
// Retail Portal 2 links a prebuilt responserules_runtime.lib (Windows only);
// its source is not in this tree. This provides the pieces server.so/.dll
// actually references: concept symbols, criteria sets and response objects.
// Rule matching itself lives in the game's own CResponseSystem code.
//=============================================================================
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "tier1/utlsymbol.h"
#include "responserules/response_types.h"
#include "responserules/rr_speechconcept.h"
#include "responserules/response_host_interface.h"
#include "../../common/responserules/response_types_internal.h"
#include "../../common/responserules/response_system.h"
#include "soundflags.h"

#include "tier0/memdbgon.h"

ConVar rr_debugresponses( "rr_debugresponses", "0", FCVAR_NONE, "Show verbose response-rule matching output." );

namespace ResponseRules
{

//-----------------------------------------------------------------------------
// CRR_Concept
//-----------------------------------------------------------------------------
static CUtlSymbolTable &ConceptTable()
{
	static CUtlSymbolTable s_Table( 0, 32, true );	// case-insensitive
	return s_Table;
}

CRR_Concept::CRR_Concept( const char *fromString )
{
	m_iConcept = ConceptTable().AddString( fromString ? fromString : "" );
}

CRR_Concept &CRR_Concept::operator=( const char *fromString )
{
	m_iConcept = ConceptTable().AddString( fromString ? fromString : "" );
	return *this;
}

const char *CRR_Concept::GetStringConcept() const
{
	return m_iConcept.IsValid() ? ConceptTable().String( m_iConcept ) : "";
}

const char *CRR_Concept::GetStringForGenericId( tGenericId genericId )
{
	return genericId.IsValid() ? ConceptTable().String( genericId ) : "";
}

bool CRR_Concept::operator==( const char *pszConcept )
{
	return pszConcept && !V_stricmp( GetStringConcept(), pszConcept );
}

//-----------------------------------------------------------------------------
// CriteriaSet
//-----------------------------------------------------------------------------
CUtlSymbolTable CriteriaSet::sm_CriteriaSymbols( 1024, 1024, true );

CriteriaSet::CriteriaSet()
	: m_Lookup( 0, 0, CritEntry_t::LessFunc ), m_nNumPrefixedContexts( 0 ), m_bOverrideOnAppend( true )
{
}

CriteriaSet::CriteriaSet( const CriteriaSet &src )
	: m_Lookup( 0, 0, CritEntry_t::LessFunc ), m_nNumPrefixedContexts( src.m_nNumPrefixedContexts ), m_bOverrideOnAppend( src.m_bOverrideOnAppend )
{
	for ( int i = src.m_Lookup.FirstInorder(); src.m_Lookup.IsValidIndex( i ); i = src.m_Lookup.NextInorder( i ) )
		m_Lookup.Insert( src.m_Lookup[i] );
}

CriteriaSet::CriteriaSet( const char *criteria, const char *value )
	: m_Lookup( 0, 0, CritEntry_t::LessFunc ), m_nNumPrefixedContexts( 0 ), m_bOverrideOnAppend( true )
{
	AppendCriteria( criteria, value );
}

CriteriaSet::CritSymbol_t CriteriaSet::ComputeCriteriaSymbol( const char *criteria )
{
	return sm_CriteriaSymbols.AddString( criteria );
}

void CriteriaSet::AppendCriteria( CritSymbol_t criteria, const char *value, float weight )
{
	CritEntry_t search;
	search.criterianame = criteria;
	int idx = m_Lookup.Find( search );
	if ( m_Lookup.IsValidIndex( idx ) )
	{
		if ( !m_bOverrideOnAppend )
			return;
	}
	else
	{
		idx = m_Lookup.Insert( search );
		const char *name = sm_CriteriaSymbols.String( criteria );
		if ( name && name[0] == kAPPLYTOWORLDPREFIX )
			++m_nNumPrefixedContexts;
	}
	m_Lookup[idx].SetValue( value );
	m_Lookup[idx].weight = weight;
}

void CriteriaSet::AppendCriteria( const char *criteria, const char *value, float weight )
{
	if ( criteria && *criteria )
		AppendCriteria( ComputeCriteriaSymbol( criteria ), value, weight );
}

void CriteriaSet::AppendCriteria( const char *criteria, float value, float weight )
{
	char buf[32];
	V_snprintf( buf, sizeof( buf ), "%f", value );
	AppendCriteria( criteria, buf, weight );
}

void CriteriaSet::RemoveCriteria( const char *criteria )
{
	int idx = FindCriterionIndex( criteria );
	if ( m_Lookup.IsValidIndex( idx ) )
		RemoveCriteria( idx, true );
}

void CriteriaSet::RemoveCriteria( int idx, bool bTestForPrefix )
{
	if ( bTestForPrefix )
	{
		const char *name = GetName( idx );
		if ( name && name[0] == kAPPLYTOWORLDPREFIX )
			--m_nNumPrefixedContexts;
	}
	m_Lookup.RemoveAt( idx );
}

int CriteriaSet::GetCount() const { return m_Lookup.Count(); }

int CriteriaSet::FindCriterionIndex( CritSymbol_t criteria ) const
{
	CritEntry_t search;
	search.criterianame = criteria;
	return m_Lookup.Find( search );
}

int CriteriaSet::FindCriterionIndex( const char *name ) const
{
	CritSymbol_t sym = sm_CriteriaSymbols.Find( name );
	return sym.IsValid() ? FindCriterionIndex( sym ) : m_Lookup.InvalidIndex();
}

const char *CriteriaSet::GetName( int index ) const
{
	return m_Lookup.IsValidIndex( index ) ? sm_CriteriaSymbols.String( m_Lookup[index].criterianame ) : "";
}

const char *CriteriaSet::GetValue( int index ) const
{
	return m_Lookup.IsValidIndex( index ) ? m_Lookup[index].value : "";
}

float CriteriaSet::GetWeight( int index ) const
{
	return m_Lookup.IsValidIndex( index ) ? m_Lookup[index].weight : 1.0f;
}

void CriteriaSet::Merge( const CriteriaSet *other )
{
	if ( !other )
		return;
	for ( int i = other->m_Lookup.FirstInorder(); other->m_Lookup.IsValidIndex( i ); i = other->m_Lookup.NextInorder( i ) )
		AppendCriteria( other->m_Lookup[i].criterianame, other->m_Lookup[i].value, other->m_Lookup[i].weight );
}

// "key:value,key2:value2"
void CriteriaSet::Merge( const char *modifiers )
{
	if ( !modifiers )
		return;
	char buf[1024];
	V_strncpy( buf, modifiers, sizeof( buf ) );
	for ( char *tok = strtok( buf, "," ); tok; tok = strtok( NULL, "," ) )
	{
		char *colon = strchr( tok, ':' );
		if ( !colon )
			continue;
		*colon = 0;
		AppendCriteria( tok, colon + 1 );
	}
}

void CriteriaSet::Describe() const
{
	for ( int i = m_Lookup.FirstInorder(); m_Lookup.IsValidIndex( i ); i = m_Lookup.NextInorder( i ) )
		Msg( "  %20s = '%s' (weight %.2f)\n", GetName( i ), GetValue( i ), GetWeight( i ) );
}

void CriteriaSet::Reset()
{
	m_Lookup.Purge();
	m_nNumPrefixedContexts = 0;
}

//-----------------------------------------------------------------------------
// CRR_Response
//-----------------------------------------------------------------------------
CRR_Response::CRR_Response()
	: m_Type( 0 ), m_fMatchScore( 0.0f ), m_szContext( NULL ), m_bApplyContextToWorld( false )
{
	m_szResponseName[0] = 0;
	m_szMatchingRule[0] = 0;
}

CRR_Response::CRR_Response( const CRR_Response &from )
	: m_szContext( NULL )
{
	*this = from;
}

CRR_Response &CRR_Response::operator=( const CRR_Response &from )
{
	if ( this == &from )
		return *this;
	m_Type = from.m_Type;
	V_strncpy( m_szResponseName, from.m_szResponseName, sizeof( m_szResponseName ) );
	V_strncpy( m_szMatchingRule, from.m_szMatchingRule, sizeof( m_szMatchingRule ) );
	m_Params = from.m_Params;
	m_fMatchScore = from.m_fMatchScore;
	delete[] m_szContext;
	m_szContext = NULL;
	if ( from.m_szContext )
	{
		int len = V_strlen( from.m_szContext ) + 1;
		m_szContext = new char[len];
		V_strncpy( m_szContext, from.m_szContext, len );
	}
	m_bApplyContextToWorld = from.m_bApplyContextToWorld;
	return *this;
}

CRR_Response::~CRR_Response()
{
	delete[] m_szContext;
}

void CRR_Response::GetResponse( char *buf, size_t buflen ) const
{
	V_strncpy( buf, m_szResponseName, (int)buflen );
}
soundlevel_t CRR_Response::GetSoundLevel() const { return SNDLVL_TALKING; }
float CRR_Response::GetWeaponDelay() const { return 0.0f; }
bool CRR_Response::ShouldntUseScene() const { return false; }
float CRR_Response::GetDelay() const { return 0.0f; }

void CriteriaSet::WriteToEntity( CBaseEntity *pEntity ) {}
int CriteriaSet::InterceptWorldSetContexts( CriteriaSet *RESTRICT pFrom, CriteriaSet *RESTRICT pSetOnWorld ) { return 0; }

IEngineEmulator *IEngineEmulator::Get() { return s_pSingleton; }

ParserResponse::~ParserResponse() {}
Criteria::~Criteria() {}
ResponseRulePartition::ResponseRulePartition() {}
ResponseRulePartition::~ResponseRulePartition() {}

float CRR_Response::GetRespeakDelay() const { return 0.0f; }
bool CRR_Response::GetSpeakOnce() const { return false; }
bool CRR_Response::ShouldBreakOnNonIdle( void ) const { return false; }
float CRR_Response::GetPreDelay() const { return 0.0f; }
void CRR_Response::Invalidate()
{
	m_Type = 0;
	m_szResponseName[0] = 0;
	m_szMatchingRule[0] = 0;
	m_fMatchScore = 0.0f;
	delete[] m_szContext;
	m_szContext = NULL;
	m_bApplyContextToWorld = false;
}

//-----------------------------------------------------------------------------
// CResponseSystem: the rule-script parser/matcher ships only as a prebuilt
// Windows library. Without it no rules are loaded, so concept-driven "talker"
// lines never match; scripted/choreographed dialogue is unaffected.
//-----------------------------------------------------------------------------
CResponseSystem::CResponseSystem() : m_bParseRuleValid( false ), m_bUnget( false ), m_bCustomManagable( false ) {}
CResponseSystem::~CResponseSystem() {}
bool CResponseSystem::FindBestResponse( const CriteriaSet &set, CRR_Response &response, IResponseFilter *pFilter ) { return false; }
void CResponseSystem::GetAllResponses( CUtlVector< CRR_Response > *pResponses ) {}
void CResponseSystem::DumpRules() { Msg( "Response rules runtime not available in this build.\n" ); }
void CResponseSystem::Clear() {}
void CResponseSystem::LoadRuleSet( const char *setname ) {}
void CResponseSystem::ResetResponseGroups() {}
float CResponseSystem::LookForCriteria( const CriteriaSet &criteriaSet, int iCriteria ) { return 0.0f; }
void CResponseSystem::CopyRuleFrom( Rule *pSrcRule, ResponseRulePartition::tIndex iRule, CResponseSystem *pCustomSystem ) {}

} // namespace ResponseRules

//-----------------------------------------------------------------------------
// Parses one "key:value[:duration]" context entry (entries are comma separated).
// Returns a pointer just past the entry, or NULL at the end of the string.
//-----------------------------------------------------------------------------
const char *SplitContext( const char *raw, char *key, int keylen, char *value, int valuelen, float *duration, const char *entireContext )
{
	if ( duration )
		*duration = 0.0f;
	if ( key && keylen > 0 )
		key[0] = 0;
	if ( value && valuelen > 0 )
		value[0] = 0;
	if ( !raw || !*raw )
		return NULL;

	const char *end = strchr( raw, ',' );
	int len = end ? (int)( end - raw ) : V_strlen( raw );

	char entry[512];
	V_strncpy( entry, raw, MIN( len + 1, (int)sizeof( entry ) ) );

	char *colon = strchr( entry, ':' );
	if ( !colon )
	{
		Warning( "SplitContext: missing ':' in context '%s'\n", entireContext ? entireContext : raw );
		return end ? end + 1 : NULL;
	}
	*colon = 0;
	char *val = colon + 1;
	char *colon2 = strchr( val, ':' );
	if ( colon2 )
	{
		*colon2 = 0;
		if ( duration )
			*duration = (float)atof( colon2 + 1 );
	}
	if ( key )
		V_strncpy( key, entry, keylen );
	if ( value )
		V_strncpy( value, val, valuelen );
	return end ? end + 1 : NULL;
}
