//=============================================================================
// localize.so/.dll replacement for the port.
//
// The retail localize module isn't part of this source tree, so this is a
// small self-contained ILocalize implementation:
//   * loads resource token files ("lang" { "Tokens" { "KEY" "Value" } }),
//     UTF-16LE (with BOM, as shipped by Valve) or UTF-8,
//   * substitutes "%language%" in file names (-language <lang>, default english),
//   * formats "%s1".."%s9" from varargs and "%name%" from KeyValues.
// wchar_t is 4 bytes on Linux and 2 on Windows; everything here goes through
// wchar_t so both work.
//=============================================================================

#include "localize/ilocalize.h"
#include "tier0/icommandline.h"
#include "tier1/interface.h"
#include "tier1/keyvalues.h"
#include "tier1/strtools.h"
#include "tier1/utlbuffer.h"
#include "tier1/utldict.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"
#include "filesystem.h"

#include <stdarg.h>
#include <wchar.h>

#include "tier0/memdbgon.h"

#ifndef INVALID_LOCALIZE_STRING_INDEX
#define INVALID_LOCALIZE_STRING_INDEX ( (LocalizeStringIndex_t)-1 )
#endif

namespace
{

struct LocEntry_t
{
	CUtlString name;
	CUtlVector< wchar_t > value;	// NUL-terminated
	CUtlString utf8;
	int fileIndex;
};

struct LocFile_t
{
	CUtlString name;		// as passed to AddFile (may contain %language%)
	CUtlString pathID;
	bool includeFallbacks;
};

// Decode a token file to UTF-8 text so KeyValues can parse it.
void DecodeToUTF8( const unsigned char *pData, int nSize, CUtlBuffer &out )
{
	bool bUTF16 = nSize >= 2 && pData[0] == 0xFF && pData[1] == 0xFE;
	if ( !bUTF16 )
	{
		int start = ( nSize >= 3 && pData[0] == 0xEF && pData[1] == 0xBB && pData[2] == 0xBF ) ? 3 : 0;
		out.Put( pData + start, nSize - start );
		out.PutChar( 0 );
		return;
	}

	for ( int i = 2; i + 1 < nSize; i += 2 )
	{
		uint32 cp = pData[i] | ( pData[i + 1] << 8 );
		if ( cp >= 0xD800 && cp <= 0xDBFF && i + 3 < nSize )
		{
			uint32 lo = pData[i + 2] | ( pData[i + 3] << 8 );
			if ( lo >= 0xDC00 && lo <= 0xDFFF )
			{
				cp = 0x10000 + ( ( cp - 0xD800 ) << 10 ) + ( lo - 0xDC00 );
				i += 2;
			}
		}
		if ( cp < 0x80 )
			out.PutChar( (char)cp );
		else if ( cp < 0x800 )
		{
			out.PutChar( (char)( 0xC0 | ( cp >> 6 ) ) );
			out.PutChar( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
		else if ( cp < 0x10000 )
		{
			out.PutChar( (char)( 0xE0 | ( cp >> 12 ) ) );
			out.PutChar( (char)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ) );
			out.PutChar( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
		else
		{
			out.PutChar( (char)( 0xF0 | ( cp >> 18 ) ) );
			out.PutChar( (char)( 0x80 | ( ( cp >> 12 ) & 0x3F ) ) );
			out.PutChar( (char)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ) );
			out.PutChar( (char)( 0x80 | ( cp & 0x3F ) ) );
		}
	}
	out.PutChar( 0 );
}

// Small growable output buffer bounded by the caller's byte size.
template < typename T >
struct BoundedWriter
{
	T *pOut;
	int nMax;	// in characters, including the terminator
	int nLen;

	BoundedWriter( T *p, int nBytes ) : pOut( p ), nMax( nBytes / (int)sizeof( T ) ), nLen( 0 ) { if ( nMax > 0 ) pOut[0] = 0; }
	void Put( T c ) { if ( nLen + 1 < nMax ) { pOut[nLen++] = c; pOut[nLen] = 0; } }
	void Put( const T *s ) { while ( s && *s ) Put( *s++ ); }
};

template < typename T > inline bool IsDigitT( T c ) { return c >= '0' && c <= '9'; }

template < typename T >
void FormatVArgs( T *pOut, int nOutBytes, const T *pFmt, int nParams, va_list args )
{
	BoundedWriter< T > w( pOut, nOutBytes );
	if ( !pFmt )
		return;

	const T *params[10] = {};
	for ( int i = 0; i < nParams && i < 10; ++i )
		params[i] = va_arg( args, const T * );

	for ( const T *p = pFmt; *p; ++p )
	{
		if ( p[0] == '%' && p[1] == 's' && IsDigitT( p[2] ) )
		{
			int idx = p[2] - '1';
			if ( idx >= 0 && idx < nParams && idx < 10 )
				w.Put( params[idx] );
			p += 2;
			continue;
		}
		w.Put( *p );
	}
}

} // namespace


class CLocalize : public CBaseAppSystem< ILocalize >
{
public:
	CLocalize() : m_pFS( NULL ), m_pTextQuery( NULL ) {}

	// IAppSystem
	virtual bool Connect( CreateInterfaceFn factory )
	{
		if ( factory )
			m_pFS = (IFileSystem *)factory( FILESYSTEM_INTERFACE_VERSION, NULL );
		return true;
	}
	virtual void Disconnect() { m_pFS = NULL; }
	virtual void *QueryInterface( const char *pInterfaceName )
	{
		if ( !V_strcmp( pInterfaceName, LOCALIZE_INTERFACE_VERSION ) )
			return (ILocalize *)this;
		return NULL;
	}
	virtual void Shutdown() { RemoveAll(); }

	// ILocalize
	virtual bool AddFile( const char *fileName, const char *pPathID, bool bIncludeFallbackSearchPaths )
	{
		if ( !fileName || !*fileName )
			return false;

		int fileIndex = -1;
		for ( int i = 0; i < m_Files.Count(); ++i )
		{
			if ( !V_stricmp( m_Files[i].name, fileName ) )
			{
				fileIndex = i;
				break;
			}
		}
		if ( fileIndex < 0 )
		{
			fileIndex = m_Files.AddToTail();
			m_Files[fileIndex].name = fileName;
			m_Files[fileIndex].pathID = pPathID ? pPathID : "";
			m_Files[fileIndex].includeFallbacks = bIncludeFallbackSearchPaths;
		}

		// Always load english first so tokens missing from a translation still resolve.
		bool bOk = false;
		if ( V_stristr( fileName, "%language%" ) && V_stricmp( GetLanguage(), "english" ) )
			bOk |= LoadFile( fileName, "english", pPathID, fileIndex );
		bOk |= LoadFile( fileName, GetLanguage(), pPathID, fileIndex );
		return bOk;
	}

	virtual void RemoveAll()
	{
		m_Lookup.RemoveAll();
		m_Entries.RemoveAll();
		m_Files.RemoveAll();
	}

	virtual wchar_t *Find( const char *tokenName )
	{
		LocalizeStringIndex_t i = FindIndex( tokenName );
		return i == INVALID_LOCALIZE_STRING_INDEX ? NULL : m_Entries[i].value.Base();
	}

	virtual const wchar_t *FindSafe( const char *tokenName )
	{
		const wchar_t *p = Find( tokenName );
		return p ? p : L"";
	}

	virtual int ConvertANSIToUnicode( const char *ansi, wchar_t *unicode, int unicodeBufferSizeInBytes )
	{
		return V_UTF8ToUnicode( ansi, unicode, unicodeBufferSizeInBytes );
	}

	virtual int ConvertUnicodeToANSI( const wchar_t *unicode, char *ansi, int ansiBufferSize )
	{
		return V_UnicodeToUTF8( unicode, ansi, ansiBufferSize );
	}

	virtual LocalizeStringIndex_t FindIndex( const char *tokenName )
	{
		if ( !tokenName )
			return INVALID_LOCALIZE_STRING_INDEX;
		if ( tokenName[0] == '#' )
			++tokenName;
		int i = m_Lookup.Find( tokenName );
		return m_Lookup.IsValidIndex( i ) ? (LocalizeStringIndex_t)m_Lookup[i] : INVALID_LOCALIZE_STRING_INDEX;
	}

	virtual const char *GetNameByIndex( LocalizeStringIndex_t index )
	{
		return IsValid( index ) ? m_Entries[index].name.Get() : "";
	}

	virtual wchar_t *GetValueByIndex( LocalizeStringIndex_t index )
	{
		return IsValid( index ) ? m_Entries[index].value.Base() : NULL;
	}

	virtual LocalizeStringIndex_t GetFirstStringIndex()
	{
		return m_Entries.Count() ? 0 : INVALID_LOCALIZE_STRING_INDEX;
	}

	virtual LocalizeStringIndex_t GetNextStringIndex( LocalizeStringIndex_t index )
	{
		return IsValid( index + 1 ) ? index + 1 : INVALID_LOCALIZE_STRING_INDEX;
	}

	virtual void AddString( const char *tokenName, wchar_t *unicodeString, const char *fileName )
	{
		int fileIndex = -1;
		for ( int i = 0; fileName && i < m_Files.Count(); ++i )
		{
			if ( !V_stricmp( m_Files[i].name, fileName ) )
				fileIndex = i;
		}
		SetString( tokenName, unicodeString, fileIndex );
	}

	virtual void SetValueByIndex( LocalizeStringIndex_t index, wchar_t *newValue )
	{
		if ( IsValid( index ) )
			SetValue( m_Entries[index], newValue );
	}

	virtual bool SaveToFile( const char *fileName ) { return false; }
	virtual int GetLocalizationFileCount() { return m_Files.Count(); }
	virtual const char *GetLocalizationFileName( int index )
	{
		return m_Files.IsValidIndex( index ) ? m_Files[index].name.Get() : "";
	}
	virtual const char *GetFileNameByIndex( LocalizeStringIndex_t index )
	{
		if ( !IsValid( index ) || !m_Files.IsValidIndex( m_Entries[index].fileIndex ) )
			return "";
		return m_Files[m_Entries[index].fileIndex].name.Get();
	}

	virtual void ReloadLocalizationFiles()
	{
		CUtlVector< LocFile_t > files;
		files.CopyArray( m_Files.Base(), m_Files.Count() );
		RemoveAll();
		for ( int i = 0; i < files.Count(); ++i )
			AddFile( files[i].name, files[i].pathID.IsEmpty() ? NULL : files[i].pathID.Get(), files[i].includeFallbacks );
		for ( int i = 0; i < m_Callbacks.Count(); ++i )
			m_Callbacks[i]->OnLocalizationChanged();
	}

	virtual void ConstructString( wchar_t *unicodeOutput, int unicodeBufferSizeInBytes, const char *tokenName, KeyValues *localizationVariables )
	{
		const wchar_t *fmt = Find( tokenName );
		if ( !fmt )
		{
			V_UTF8ToUnicode( tokenName ? tokenName : "", unicodeOutput, unicodeBufferSizeInBytes );
			return;
		}
		ConstructStringKeyValuesInternal( unicodeOutput, unicodeBufferSizeInBytes, fmt, localizationVariables );
	}

	virtual void ConstructString( wchar_t *unicodeOutput, int unicodeBufferSizeInBytes, LocalizeStringIndex_t unlocalizedTextSymbol, KeyValues *localizationVariables )
	{
		const wchar_t *fmt = GetValueByIndex( unlocalizedTextSymbol );
		if ( !fmt )
		{
			if ( unicodeBufferSizeInBytes >= (int)sizeof( wchar_t ) )
				unicodeOutput[0] = 0;
			return;
		}
		ConstructStringKeyValuesInternal( unicodeOutput, unicodeBufferSizeInBytes, fmt, localizationVariables );
	}

	virtual void SetTextQuery( ILocalizeTextQuery *pQuery ) { m_pTextQuery = pQuery; }
	virtual void InstallChangeCallback( ILocalizationChangeCallback *pCallback )
	{
		if ( m_Callbacks.Find( pCallback ) < 0 )
			m_Callbacks.AddToTail( pCallback );
	}
	virtual void RemoveChangeCallback( ILocalizationChangeCallback *pCallback ) { m_Callbacks.FindAndRemove( pCallback ); }
	virtual wchar_t *GetAsianFrequencySequence( const char *pLanguage ) { return NULL; }

	virtual const char *FindAsUTF8( const char *pchTokenName )
	{
		LocalizeStringIndex_t i = FindIndex( pchTokenName );
		return i == INVALID_LOCALIZE_STRING_INDEX ? pchTokenName : m_Entries[i].utf8.Get();
	}

protected:
	virtual void ConstructStringVArgsInternal( char *out, int outBytes, const char *fmt, int nParams, va_list args )
	{
		FormatVArgs( out, outBytes, fmt, nParams, args );
	}
	virtual void ConstructStringVArgsInternal( wchar_t *out, int outBytes, const wchar_t *fmt, int nParams, va_list args )
	{
		FormatVArgs( out, outBytes, fmt, nParams, args );
	}

	virtual void ConstructStringKeyValuesInternal( char *out, int outBytes, const char *fmt, KeyValues *vars )
	{
		BoundedWriter< char > w( out, outBytes );
		for ( const char *p = fmt; p && *p; ++p )
		{
			const char *end = ( *p == '%' ) ? strchr( p + 1, '%' ) : NULL;
			if ( end && end - p > 1 && end - p < 64 )
			{
				char name[64];
				V_strncpy( name, p + 1, (int)( end - p ) );
				const char *val = vars ? vars->GetString( name, NULL ) : NULL;
				if ( val )
				{
					// Values may themselves be "#token" references
					w.Put( val[0] == '#' ? FindAsUTF8( val ) : val );
					p = end;
					continue;
				}
			}
			w.Put( *p );
		}
	}

	virtual void ConstructStringKeyValuesInternal( wchar_t *out, int outBytes, const wchar_t *fmt, KeyValues *vars )
	{
		BoundedWriter< wchar_t > w( out, outBytes );
		for ( const wchar_t *p = fmt; p && *p; ++p )
		{
			const wchar_t *end = ( *p == L'%' ) ? wcschr( p + 1, L'%' ) : NULL;
			if ( end && end - p > 1 && end - p < 64 && vars )
			{
				char name[64];
				int n = 0;
				for ( const wchar_t *q = p + 1; q < end && n < 63; ++q )
					name[n++] = ( *q < 128 ) ? (char)*q : '?';
				name[n] = 0;

				KeyValues *pKey = vars->FindKey( name );
				if ( pKey )
				{
					const char *s = pKey->GetString();
					if ( s && s[0] == '#' && Find( s ) )
						w.Put( Find( s ) );
					else
						w.Put( pKey->GetWString() );
					p = end;
					continue;
				}
			}
			w.Put( *p );
		}
	}

private:
	bool IsValid( LocalizeStringIndex_t i ) const { return i != INVALID_LOCALIZE_STRING_INDEX && (int)i < m_Entries.Count(); }

	static const char *GetLanguage()
	{
		const char *lang = CommandLine()->ParmValue( "-language", (const char *)NULL );
		return ( lang && *lang ) ? lang : "english";
	}

	void SetValue( LocEntry_t &e, const wchar_t *value )
	{
		int len = value ? (int)wcslen( value ) : 0;
		e.value.SetCount( len + 1 );
		if ( len )
			memcpy( e.value.Base(), value, len * sizeof( wchar_t ) );
		e.value[len] = 0;

		int cub = len * 4 + 1;
		char *tmp = (char *)stackalloc( cub );
		V_UnicodeToUTF8( e.value.Base(), tmp, cub );
		e.utf8 = tmp;
	}

	void SetString( const char *token, const wchar_t *value, int fileIndex )
	{
		if ( !token || !*token )
			return;
		if ( token[0] == '#' )
			++token;
		int i = m_Lookup.Find( token );
		int entry;
		if ( m_Lookup.IsValidIndex( i ) )
		{
			entry = m_Lookup[i];
		}
		else
		{
			entry = m_Entries.AddToTail();
			m_Entries[entry].name = token;
			m_Lookup.Insert( token, entry );
		}
		m_Entries[entry].fileIndex = fileIndex;
		SetValue( m_Entries[entry], value );
	}

	bool LoadFile( const char *fileName, const char *language, const char *pPathID, int fileIndex )
	{
		if ( !m_pFS )
			return false;

		char path[MAX_PATH];
		V_StrSubst( fileName, "%language%", language, path, sizeof( path ) );

		CUtlBuffer raw;
		if ( !m_pFS->ReadFile( path, pPathID, raw ) )
			return false;

		CUtlBuffer text( 0, 0, CUtlBuffer::TEXT_BUFFER );
		DecodeToUTF8( (const unsigned char *)raw.Base(), raw.TellPut(), text );

		KeyValues *kv = new KeyValues( "lang" );
		KeyValues::AutoDelete autoDelete( kv );
		// Token files use C escapes (\n, \", \\) like Valve's own parser expects.
		kv->UsesEscapeSequences( true );
		// Keep whatever parsed even if the file is malformed: retail
		// portal2_dlc2/resource/basemodui_english.txt lacks its final '}', which
		// Valve's lenient parser accepts but KeyValues reports as an error.
		kv->LoadFromBuffer( path, (const char *)text.Base() );

		KeyValues *tokens = kv->FindKey( "Tokens" );
		if ( !tokens )
			return false;

		CUtlVector< wchar_t > wide;
		for ( KeyValues *t = tokens->GetFirstSubKey(); t; t = t->GetNextKey() )
		{
			const char *name = t->GetName();
			// Skip "[english]KEY" reference strings that translations carry
			if ( !name || name[0] == '[' )
				continue;
			const char *val = t->GetString();
			int cub = ( (int)strlen( val ) + 1 ) * (int)sizeof( wchar_t );
			wide.SetCount( cub / sizeof( wchar_t ) );
			V_UTF8ToUnicode( val, wide.Base(), cub );
			SetString( name, wide.Base(), fileIndex );
		}
		return true;
	}

	IFileSystem *m_pFS;
	ILocalizeTextQuery *m_pTextQuery;
	CUtlVector< LocEntry_t > m_Entries;
	CUtlDict< int, int > m_Lookup;		// case-insensitive token -> entry
	CUtlVector< LocFile_t > m_Files;
	CUtlVector< ILocalizationChangeCallback * > m_Callbacks;
};

static CLocalize g_Localize;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CLocalize, ILocalize, LOCALIZE_INTERFACE_VERSION, g_Localize );
