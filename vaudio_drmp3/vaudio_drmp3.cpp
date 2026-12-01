// Native open-source replacement for vaudio_miles.dylib (VAudio002) using dr_mp3.

#include "tier1/interface.h"
#include "vaudio/ivaudio.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

#include <string.h>

class CDrMP3AudioStream : public IAudioStream
{
public:
	CDrMP3AudioStream()
		: m_pEventHandler( nullptr )
		, m_nReadOffset( 0 )
		, m_nOutputBytesPos( 0 )
		, m_bInitialized( false )
	{
		memset( &m_mp3, 0, sizeof( m_mp3 ) );
	}

	~CDrMP3AudioStream() override
	{
		if ( m_bInitialized )
		{
			drmp3_uninit( &m_mp3 );
			m_bInitialized = false;
		}
	}

	bool Init( IAudioStreamEvent *pEventHandler )
	{
		m_pEventHandler = pEventHandler;
		m_nReadOffset = 0;
		m_nOutputBytesPos = 0;

		if ( !drmp3_init( &m_mp3, &OnRead, &OnSeek, &OnTell, nullptr, this, nullptr ) )
		{
			return false;
		}

		m_bInitialized = true;
		return ( m_mp3.channels > 0 && m_mp3.sampleRate > 0 );
	}

	int Decode( void *pBuffer, unsigned int bufferSize ) override
	{
		if ( !m_bInitialized || !pBuffer || bufferSize == 0 || m_mp3.channels == 0 )
			return 0;

		const unsigned int bytesPerFrame = m_mp3.channels * sizeof( drmp3_int16 );
		const drmp3_uint64 framesToRead = bufferSize / bytesPerFrame;
		if ( framesToRead == 0 )
			return 0;

		const drmp3_uint64 framesRead = drmp3_read_pcm_frames_s16( &m_mp3, framesToRead, static_cast<drmp3_int16 *>( pBuffer ) );
		const unsigned int bytesDecoded = static_cast<unsigned int>( framesRead * bytesPerFrame );
		m_nOutputBytesPos += bytesDecoded;
		return static_cast<int>( bytesDecoded );
	}

	int GetOutputBits() override
	{
		return 16;
	}

	int GetOutputRate() override
	{
		return static_cast<int>( m_mp3.sampleRate );
	}

	int GetOutputChannels() override
	{
		return static_cast<int>( m_mp3.channels );
	}

	unsigned int GetPosition() override
	{
		return m_nOutputBytesPos;
	}

	void SetPosition( unsigned int position ) override
	{
		if ( !m_bInitialized || m_mp3.channels == 0 )
			return;

		const unsigned int bytesPerFrame = m_mp3.channels * sizeof( drmp3_int16 );
		const drmp3_uint64 targetFrame = position / bytesPerFrame;
		if ( drmp3_seek_to_pcm_frame( &m_mp3, targetFrame ) )
		{
			m_nOutputBytesPos = static_cast<unsigned int>( targetFrame * bytesPerFrame );
		}
	}

private:
	static size_t OnRead( void *pUserData, void *pBufferOut, size_t bytesToRead )
	{
		CDrMP3AudioStream *pSelf = static_cast<CDrMP3AudioStream *>( pUserData );
		if ( !pSelf || !pSelf->m_pEventHandler || bytesToRead == 0 )
			return 0;

		int nRead = pSelf->m_pEventHandler->StreamRequestData( pBufferOut, static_cast<int>( bytesToRead ), pSelf->m_nReadOffset );
		if ( nRead <= 0 )
			return 0;

		pSelf->m_nReadOffset += nRead;
		return static_cast<size_t>( nRead );
	}

	static drmp3_bool32 OnSeek( void *pUserData, int offset, drmp3_seek_origin origin )
	{
		CDrMP3AudioStream *pSelf = static_cast<CDrMP3AudioStream *>( pUserData );
		if ( !pSelf )
			return DRMP3_FALSE;

		if ( origin == DRMP3_SEEK_SET )
		{
			if ( offset < 0 )
				return DRMP3_FALSE;
			pSelf->m_nReadOffset = offset;
			return DRMP3_TRUE;
		}
		else if ( origin == DRMP3_SEEK_CUR )
		{
			int nextOffset = pSelf->m_nReadOffset + offset;
			if ( nextOffset < 0 )
				return DRMP3_FALSE;
			pSelf->m_nReadOffset = nextOffset;
			return DRMP3_TRUE;
		}

		// DRMP3_SEEK_END is not supported by IAudioStreamEvent
		return DRMP3_FALSE;
	}

	static drmp3_bool32 OnTell( void *pUserData, drmp3_int64 *pCursor )
	{
		CDrMP3AudioStream *pSelf = static_cast<CDrMP3AudioStream *>( pUserData );
		if ( !pSelf || !pCursor )
			return DRMP3_FALSE;

		*pCursor = pSelf->m_nReadOffset;
		return DRMP3_TRUE;
	}

	drmp3				m_mp3;
	IAudioStreamEvent	*m_pEventHandler;
	int					m_nReadOffset;
	unsigned int		m_nOutputBytesPos;
	bool				m_bInitialized;
};

class CVAudioDrMP3 : public IVAudio
{
public:
	IAudioStream *CreateMP3StreamDecoder( IAudioStreamEvent *pEventHandler ) override
	{
		CDrMP3AudioStream *pStream = new CDrMP3AudioStream();
		if ( !pStream->Init( pEventHandler ) )
		{
			delete pStream;
			return nullptr;
		}
		return pStream;
	}

	void DestroyMP3StreamDecoder( IAudioStream *pDecoder ) override
	{
		delete pDecoder;
	}

	void *CreateMilesAudioEngine() override
	{
		return nullptr;
	}

	void DestroyMilesAudioEngine( void *pEngine ) override
	{
		(void)pEngine;
	}
};

// S_Shutdown() calls `delete vaudio`, so expose a heap-allocated instance via EXPOSE_INTERFACE.
EXPOSE_INTERFACE( CVAudioDrMP3, IVAudio, VAUDIO_INTERFACE_VERSION );
