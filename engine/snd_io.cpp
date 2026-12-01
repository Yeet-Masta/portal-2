//===== Copyright 1996-2005, Valve Corporation, All rights reserved. ======//
#include "tier2/riff.h"
#include "snd_io.h"
#include "filesystem.h"
#include "filesystem_engine.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"
#include "tier0/threadtools.h"
#include "tier0/memdbgon.h"

#ifdef PLATFORM_64BITS
static CThreadFastMutex s_SndIOMutex;
static CUtlVector<FileHandle_t> s_SndIOHandles;
static int RegisterSndIOHandle( FileHandle_t h )
{
	if ( !h ) return 0;
	AUTO_LOCK( s_SndIOMutex );
	for ( int i = 0; i < s_SndIOHandles.Count(); ++i )
	{
		if ( !s_SndIOHandles[i] ) { s_SndIOHandles[i] = h; return i + 1; }
	}
	return s_SndIOHandles.AddToTail( h ) + 1;
}
static FileHandle_t LookupSndIOHandle( int idx )
{
	AUTO_LOCK( s_SndIOMutex );
	if ( idx <= 0 || idx > s_SndIOHandles.Count() ) return NULL;
	return s_SndIOHandles[idx - 1];
}
static void ReleaseSndIOHandle( int idx )
{
	AUTO_LOCK( s_SndIOMutex );
	if ( idx > 0 && idx <= s_SndIOHandles.Count() ) s_SndIOHandles[idx - 1] = NULL;
}
#endif

class COM_IOReadBinary : public IFileReadBinary
{
public:
	int open( const char *pFileName );
	int read( void *pOutput, int size, int file );
	void seek( int file, int pos );
	unsigned int tell( int file );
	unsigned int size( int file );
	void close( int file );
};

int COM_IOReadBinary::open( const char *pFileName )
{
	char namebuffer[512];
	Q_strncpy( namebuffer, "sound", sizeof( namebuffer ) );
	if ( pFileName[0] != '/' && pFileName[0] != '\\' ) Q_strncat( namebuffer, "/", sizeof( namebuffer ), COPY_ALL_CHARACTERS );
	Q_strncat( namebuffer, pFileName, sizeof( namebuffer ), COPY_ALL_CHARACTERS );
	FileHandle_t hFile = g_pFileSystem->Open( namebuffer, "rb", "GAME" );
#ifdef PLATFORM_64BITS
	return RegisterSndIOHandle( hFile );
#else
	return (int)hFile;
#endif
}
int COM_IOReadBinary::read( void *pOutput, int size, int file )
{
	if ( !file ) return 0;
#ifdef PLATFORM_64BITS
	return g_pFileSystem->Read( pOutput, size, LookupSndIOHandle( file ) );
#else
	return g_pFileSystem->Read( pOutput, size, (FileHandle_t)file );
#endif
}
void COM_IOReadBinary::seek( int file, int pos )
{
	if ( !file ) return;
#ifdef PLATFORM_64BITS
	g_pFileSystem->Seek( LookupSndIOHandle( file ), pos, FILESYSTEM_SEEK_HEAD );
#else
	g_pFileSystem->Seek( (FileHandle_t)file, pos, FILESYSTEM_SEEK_HEAD );
#endif
}
unsigned int COM_IOReadBinary::tell( int file )
{
	if ( !file ) return 0;
#ifdef PLATFORM_64BITS
	return g_pFileSystem->Tell( LookupSndIOHandle( file ) );
#else
	return g_pFileSystem->Tell( (FileHandle_t)file );
#endif
}
unsigned int COM_IOReadBinary::size( int file )
{
	if ( !file ) return 0;
#ifdef PLATFORM_64BITS
	return g_pFileSystem->Size( LookupSndIOHandle( file ) );
#else
	return g_pFileSystem->Size( (FileHandle_t)file );
#endif
}
void COM_IOReadBinary::close( int file )
{
	if ( !file ) return;
#ifdef PLATFORM_64BITS
	g_pFileSystem->Close( LookupSndIOHandle( file ) );
	ReleaseSndIOHandle( file );
#else
	g_pFileSystem->Close( (FileHandle_t)file );
#endif
}
static COM_IOReadBinary io;
IFileReadBinary *g_pSndIO = &io;
