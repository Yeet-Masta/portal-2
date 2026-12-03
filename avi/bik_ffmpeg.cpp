// IBik ("VBik001") implementation backed by FFmpeg (libavformat/libavcodec/libswscale/libswresample).
// Decodes Portal 2 Bink (.bik) videos (main menu backgrounds, elevator screens, monitors, cutscenes)
// into procedural BGRA8888 materialsystem textures. Written for the native macOS port.
//
// Movie audio goes to:
//   Windows: its own waveOut stream
//   Linux:   the engine's SDL mixer (IBik::SetSDLDevice / IBik::SDLMixerAudioCallback)
//   macOS:   its own SDL audio device

#include "avi/ibik.h"
#include "tier0/platform.h"
#include "tier0/dbg.h"
#include "tier1/tier1.h"
#include "tier1/strtools.h"
#include "tier1/keyvalues.h"
#include "tier1/interface.h"
#include "tier1/convar.h"
#include "tier2/tier2.h"
#include "filesystem.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/itexture.h"
#include "vtf/vtf.h"
#include "pixelwriter.h"

#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <cstring>
#include <cmath>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

#if defined( _WIN32 )
#include <mmsystem.h>
#elif !defined( LINUX )
#include <SDL.h>
#endif

// Movie audio is read this far ahead of the picture, so the output never runs dry between
// video frames; video packets read meanwhile are parked until the decoder needs them.
static const double BIK_AUDIO_LEAD_SECONDS = 0.25;
static const size_t BIK_MAX_PARKED_VIDEO_PACKETS = 64;

// Guards the movie audio buffers and the material table against the engine's audio thread (Linux).
static std::mutex g_BikAudioMutex;

#if defined( LINUX )
// Rate of the engine's SDL audio device, from IBik::SetSDLDevice (0 = no device: movies are silent).
static int g_nBikMixRate = 0;
#endif

//-----------------------------------------------------------------------------
// Movie audio output: interleaved signed 16-bit stereo.
//-----------------------------------------------------------------------------
class CBikAudioOut
{
public:
	~CBikAudioOut() { Close(); }

	// The rate decoded audio has to be resampled to (0 = no audio output).
	static int OutputRate( int nMovieRate )
	{
#if defined( LINUX )
		return g_nBikMixRate;
#else
		return nMovieRate;
#endif
	}

	bool Open( int nRate )
	{
		Close();
		if ( nRate <= 0 )
			return false;
#if defined( _WIN32 )
		WAVEFORMATEX wf = {};
		wf.wFormatTag = WAVE_FORMAT_PCM;
		wf.nChannels = 2;
		wf.nSamplesPerSec = nRate;
		wf.wBitsPerSample = 16;
		wf.nBlockAlign = 4;
		wf.nAvgBytesPerSec = nRate * 4;
		if ( waveOutOpen( &m_hWaveOut, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL ) != MMSYSERR_NOERROR )
		{
			m_hWaveOut = NULL;
			return false;
		}
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		m_Ring.assign( (size_t)nRate * 2 * 2, 0 );	// two seconds
		m_nRead = m_nCount = 0;
#else
		if ( !( SDL_WasInit( SDL_INIT_AUDIO ) & SDL_INIT_AUDIO ) )
			SDL_InitSubSystem( SDL_INIT_AUDIO );
		SDL_AudioSpec want = {};
		want.freq = nRate;
		want.format = AUDIO_S16SYS;
		want.channels = 2;
		want.samples = 1024;
		m_Dev = SDL_OpenAudioDevice( nullptr, 0, &want, nullptr, 0 );
		if ( !m_Dev )
			return false;
		SDL_PauseAudioDevice( m_Dev, 0 );
#endif
		m_nRate = nRate;
		m_bPaused = false;
		m_bOpen = true;
		return true;
	}

	bool IsOpen() const { return m_bOpen; }

	void Queue( const int16_t *pSamples, int nFrames )
	{
		if ( !m_bOpen || nFrames <= 0 )
			return;
#if defined( _WIN32 )
		Reclaim( false );
		const DWORD nBytes = (DWORD)nFrames * 4;
		WAVEHDR *pHdr = (WAVEHDR *)calloc( 1, sizeof( WAVEHDR ) + nBytes );
		if ( !pHdr )
			return;
		pHdr->lpData = (LPSTR)( pHdr + 1 );
		pHdr->dwBufferLength = nBytes;
		memcpy( pHdr->lpData, pSamples, nBytes );
		if ( waveOutPrepareHeader( m_hWaveOut, pHdr, sizeof( WAVEHDR ) ) != MMSYSERR_NOERROR )
		{
			free( pHdr );
			return;
		}
		if ( waveOutWrite( m_hWaveOut, pHdr, sizeof( WAVEHDR ) ) != MMSYSERR_NOERROR )
		{
			waveOutUnprepareHeader( m_hWaveOut, pHdr, sizeof( WAVEHDR ) );
			free( pHdr );
			return;
		}
		m_Headers.push_back( pHdr );
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		const size_t nCap = m_Ring.size();
		size_t nSamples = (size_t)nFrames * 2;
		if ( nSamples > nCap )
		{
			pSamples += nSamples - nCap;
			nSamples = nCap;
		}
		if ( m_nCount + nSamples > nCap )
		{
			// Full: drop the oldest audio.
			const size_t nDrop = m_nCount + nSamples - nCap;
			m_nRead = ( m_nRead + nDrop ) % nCap;
			m_nCount -= nDrop;
		}
		size_t nWrite = ( m_nRead + m_nCount ) % nCap;
		for ( size_t i = 0; i < nSamples; ++i )
		{
			m_Ring[nWrite] = pSamples[i];
			if ( ++nWrite == nCap )
				nWrite = 0;
		}
		m_nCount += nSamples;
#else
		SDL_QueueAudio( m_Dev, pSamples, (Uint32)nFrames * 4 );
#endif
	}

	// Seconds of audio queued and not yet played.
	double QueuedSeconds()
	{
		if ( !m_bOpen )
			return 0.0;
#if defined( _WIN32 )
		Reclaim( false );
		size_t nBytes = 0;
		for ( WAVEHDR *pHdr : m_Headers )
			nBytes += pHdr->dwBufferLength;
		return (double)nBytes / ( m_nRate * 4.0 );
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		return (double)m_nCount / ( m_nRate * 2.0 );
#else
		return (double)SDL_GetQueuedAudioSize( m_Dev ) / ( m_nRate * 4.0 );
#endif
	}

	void Clear()
	{
		if ( !m_bOpen )
			return;
#if defined( _WIN32 )
		waveOutReset( m_hWaveOut );
		Reclaim( true );
		if ( m_bPaused )
			waveOutPause( m_hWaveOut );
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		m_nRead = m_nCount = 0;
#else
		SDL_ClearQueuedAudio( m_Dev );
#endif
	}

	void SetPaused( bool bPaused )
	{
		if ( !m_bOpen )
			return;
#if defined( _WIN32 )
		if ( bPaused )
			waveOutPause( m_hWaveOut );
		else
			waveOutRestart( m_hWaveOut );
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
#else
		SDL_PauseAudioDevice( m_Dev, bPaused ? 1 : 0 );
#endif
		m_bPaused = bPaused;
	}

	void Close()
	{
		if ( !m_bOpen )
			return;
#if defined( _WIN32 )
		waveOutReset( m_hWaveOut );
		Reclaim( true );
		waveOutClose( m_hWaveOut );
		m_hWaveOut = NULL;
#elif defined( LINUX )
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		m_Ring.clear();
		m_nRead = m_nCount = 0;
#else
		SDL_CloseAudioDevice( m_Dev );
		m_Dev = 0;
#endif
		m_bOpen = false;
	}

#if defined( LINUX )
	// Adds queued audio into an S16 stereo buffer of nSamples samples. Caller holds g_BikAudioMutex.
	bool MixLocked( int16_t *pOut, size_t nSamples )
	{
		if ( !m_bOpen || m_bPaused || !m_nCount )
			return false;
		const size_t nCap = m_Ring.size();
		const size_t n = ( nSamples < m_nCount ) ? nSamples : m_nCount;
		for ( size_t i = 0; i < n; ++i )
		{
			const int v = pOut[i] + m_Ring[m_nRead];
			pOut[i] = (int16_t)( v > 32767 ? 32767 : ( v < -32768 ? -32768 : v ) );
			if ( ++m_nRead == nCap )
				m_nRead = 0;
		}
		m_nCount -= n;
		return true;
	}
#endif

private:
#if defined( _WIN32 )
	// Frees buffers waveOut has finished with (all of them after a waveOutReset).
	void Reclaim( bool bAll )
	{
		for ( size_t i = 0; i < m_Headers.size(); )
		{
			WAVEHDR *pHdr = m_Headers[i];
			if ( bAll || ( pHdr->dwFlags & WHDR_DONE ) )
			{
				waveOutUnprepareHeader( m_hWaveOut, pHdr, sizeof( WAVEHDR ) );
				free( pHdr );
				m_Headers.erase( m_Headers.begin() + i );
			}
			else
			{
				++i;
			}
		}
	}

	HWAVEOUT m_hWaveOut = NULL;
	std::vector<WAVEHDR *> m_Headers;
#elif defined( LINUX )
	std::vector<int16_t> m_Ring;
	size_t m_nRead = 0;
	size_t m_nCount = 0;	// samples (two per stereo frame)
#else
	SDL_AudioDeviceID m_Dev = 0;
#endif
	int m_nRate = 0;
	bool m_bOpen = false;
	bool m_bPaused = false;
};

//-----------------------------------------------------------------------------
// Single playing Bink video instance
//-----------------------------------------------------------------------------
class CFFmpegBikMaterial;

class CFFmpegBikRegenerator final : public ITextureRegenerator
{
public:
	CFFmpegBikMaterial *m_pOwner = nullptr;
	void RegenerateTextureBits( ITexture *pTexture, IVTFTexture *pVTFTexture, Rect_t *pRect ) override;
	void Release() override {}
};

class CFFmpegBikMaterial
{
public:
	AVFormatContext *m_pFmtCtx = nullptr;
	AVCodecContext *m_pCodecCtx = nullptr;
	SwsContext *m_pSwsCtx = nullptr;
	AVFrame *m_pFrame = nullptr;
	AVPacket *m_pPacket = nullptr;
	int m_nVideoStream = -1;
	std::deque<AVPacket *> m_ParkedVideo;	// video packets read ahead while filling the audio lead
	bool m_bReadEOF = false;				// demuxer reached the end of the file

	AVCodecContext *m_pAudioCodecCtx = nullptr;
	SwrContext *m_pSwrCtx = nullptr;
	AVFrame *m_pAudioFrame = nullptr;
	int m_nAudioStream = -1;
	CBikAudioOut m_Audio;
	std::vector<int16_t> m_AudioBuf;
	float m_flVolume = 1.0f;

	int m_nWidth = 0;
	int m_nHeight = 0;
	double m_flFps = 30.0;
	int m_nFrameCount = 0;
	int m_nCurFrame = 0;
	int m_nFlags = 0;
	bool m_bPaused = false;
	bool m_bEOF = false;
	double m_flLastFrameTime = 0.0;

	std::vector<uint8_t> m_BGRA;
	ITexture *m_pTexture = nullptr;
	IMaterial *m_pMaterial = nullptr;
	CFFmpegBikRegenerator m_Regen;

	~CFFmpegBikMaterial()
	{
		Shutdown();
	}

	void Shutdown()
	{
		if ( m_pMaterial )
		{
			m_pMaterial->DecrementReferenceCount();
			m_pMaterial->DeleteIfUnreferenced();
			m_pMaterial = nullptr;
		}
		if ( m_pTexture )
		{
			m_pTexture->SetTextureRegenerator( nullptr );
			m_pTexture->DecrementReferenceCount();
			m_pTexture->DeleteIfUnreferenced();
			m_pTexture = nullptr;
		}
		m_Audio.Close();
		if ( m_pSwrCtx ) { swr_free( &m_pSwrCtx ); }
		if ( m_pAudioFrame ) { av_frame_free( &m_pAudioFrame ); }
		if ( m_pAudioCodecCtx ) { avcodec_free_context( &m_pAudioCodecCtx ); }
		m_AudioBuf.clear();
		FreeParkedVideo();
		if ( m_pSwsCtx ) { sws_freeContext( m_pSwsCtx ); m_pSwsCtx = nullptr; }
		if ( m_pPacket ) { av_packet_free( &m_pPacket ); }
		if ( m_pFrame ) { av_frame_free( &m_pFrame ); }
		if ( m_pCodecCtx ) { avcodec_free_context( &m_pCodecCtx ); }
		if ( m_pFmtCtx ) { avformat_close_input( &m_pFmtCtx ); }
		m_BGRA.clear();
	}

	void RefreshVolume()
	{
		if ( g_pCVar )
		{
			if ( ConVar *pVol = g_pCVar->FindVar( "volume" ) )
			{
				float v = pVol->GetFloat();
				m_flVolume = ( v < 0.0f ) ? 0.0f : ( ( v > 1.0f ) ? 1.0f : v );
			}
		}
	}

	void FreeParkedVideo()
	{
		for ( AVPacket *pPkt : m_ParkedVideo )
			av_packet_free( &pPkt );
		m_ParkedVideo.clear();
	}

	// Back to the first frame. A seamless loop keeps the queued audio; a seek drops it.
	void Rewind( bool bClearAudio )
	{
		av_seek_frame( m_pFmtCtx, -1, 0, AVSEEK_FLAG_BACKWARD );
		avcodec_flush_buffers( m_pCodecCtx );
		if ( m_pAudioCodecCtx )
			avcodec_flush_buffers( m_pAudioCodecCtx );
		FreeParkedVideo();
		m_bReadEOF = false;
		m_nCurFrame = 0;
		if ( bClearAudio )
			m_Audio.Clear();
	}

	void DecodeAudioPacket( AVPacket *pkt )
	{
		if ( !m_pAudioCodecCtx || !m_pSwrCtx || !m_Audio.IsOpen() )
			return;
		if ( avcodec_send_packet( m_pAudioCodecCtx, pkt ) < 0 )
			return;
		while ( avcodec_receive_frame( m_pAudioCodecCtx, m_pAudioFrame ) == 0 )
		{
			int maxOut = swr_get_out_samples( m_pSwrCtx, m_pAudioFrame->nb_samples );
			if ( maxOut > 0 )
			{
				m_AudioBuf.resize( (size_t)maxOut * 2 );
				uint8_t *outPlanes[1] = { reinterpret_cast<uint8_t *>( m_AudioBuf.data() ) };
				int outSamples = swr_convert( m_pSwrCtx, outPlanes, maxOut,
					const_cast<const uint8_t **>( m_pAudioFrame->extended_data ),
					m_pAudioFrame->nb_samples );
				if ( outSamples > 0 )
				{
					int totalSamples = outSamples * 2;
					if ( m_flVolume < 0.999f )
					{
						for ( int i = 0; i < totalSamples; ++i )
							m_AudioBuf[i] = (int16_t)( m_AudioBuf[i] * m_flVolume );
					}
					m_Audio.Queue( m_AudioBuf.data(), outSamples );
				}
			}
			av_frame_unref( m_pAudioFrame );
		}
	}

	// Reads ahead until enough audio is queued, parking the video packets it passes.
	void FillAudioLead()
	{
		if ( !m_Audio.IsOpen() || m_nAudioStream < 0 )
			return;
		while ( !m_bReadEOF && m_ParkedVideo.size() < BIK_MAX_PARKED_VIDEO_PACKETS &&
				m_Audio.QueuedSeconds() < BIK_AUDIO_LEAD_SECONDS )
		{
			if ( av_read_frame( m_pFmtCtx, m_pPacket ) < 0 )
			{
				m_bReadEOF = true;
				break;
			}
			if ( m_pPacket->stream_index == m_nVideoStream )
			{
				AVPacket *pParked = av_packet_alloc();
				av_packet_move_ref( pParked, m_pPacket );
				m_ParkedVideo.push_back( pParked );
			}
			else if ( m_pPacket->stream_index == m_nAudioStream )
			{
				DecodeAudioPacket( m_pPacket );
			}
			av_packet_unref( m_pPacket );
		}
	}

	bool DecodeNextFrame()
	{
		if ( !m_pFmtCtx || !m_pCodecCtx )
			return false;

		FillAudioLead();

		bool bRewound = false;
		while ( true )
		{
			int ret = avcodec_receive_frame( m_pCodecCtx, m_pFrame );
			if ( ret == 0 )
			{
				uint8_t *dstData[1] = { m_BGRA.data() };
				int dstLinesize[1] = { m_nWidth * 4 };
				sws_scale( m_pSwsCtx,
					m_pFrame->data, m_pFrame->linesize, 0, m_nHeight,
					dstData, dstLinesize );
				av_frame_unref( m_pFrame );
				m_nCurFrame++;
				return true;
			}
			if ( ret != AVERROR( EAGAIN ) && ret != AVERROR_EOF )
				return false;

			if ( !m_ParkedVideo.empty() )
			{
				AVPacket *pPkt = m_ParkedVideo.front();
				m_ParkedVideo.pop_front();
				avcodec_send_packet( m_pCodecCtx, pPkt );
				av_packet_free( &pPkt );
				continue;
			}

			if ( m_bReadEOF || av_read_frame( m_pFmtCtx, m_pPacket ) < 0 )
			{
				if ( ( m_nFlags & BIK_LOOP ) && !bRewound )
				{
					Rewind( false );
					bRewound = true;
					continue;
				}
				m_bReadEOF = true;
				m_bEOF = true;
				return false;
			}

			if ( m_pPacket->stream_index == m_nVideoStream )
			{
				avcodec_send_packet( m_pCodecCtx, m_pPacket );
			}
			else if ( m_pPacket->stream_index == m_nAudioStream )
			{
				DecodeAudioPacket( m_pPacket );
			}
			av_packet_unref( m_pPacket );
		}
	}

	bool Init( const char *pMaterialName, const char *pFullPath, int flags )
	{
		m_nFlags = flags;
		if ( avformat_open_input( &m_pFmtCtx, pFullPath, nullptr, nullptr ) < 0 )
		{
			Warning( "[bik_ffmpeg] Failed to open: %s\n", pFullPath );
			return false;
		}
		if ( avformat_find_stream_info( m_pFmtCtx, nullptr ) < 0 )
			return false;

		const AVCodec *pCodec = nullptr;
		m_nVideoStream = av_find_best_stream( m_pFmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, &pCodec, 0 );
		if ( m_nVideoStream < 0 || !pCodec )
			return false;

		AVStream *pStream = m_pFmtCtx->streams[m_nVideoStream];
		m_pCodecCtx = avcodec_alloc_context3( pCodec );
		if ( !m_pCodecCtx )
			return false;
		if ( avcodec_parameters_to_context( m_pCodecCtx, pStream->codecpar ) < 0 )
			return false;
		m_pCodecCtx->thread_count = 2;
		if ( avcodec_open2( m_pCodecCtx, pCodec, nullptr ) < 0 )
			return false;

		m_nWidth = m_pCodecCtx->width;
		m_nHeight = m_pCodecCtx->height;
		if ( m_nWidth <= 0 || m_nHeight <= 0 )
			return false;

		AVRational fr = pStream->avg_frame_rate.num > 0 ? pStream->avg_frame_rate : pStream->r_frame_rate;
		m_flFps = ( fr.num > 0 && fr.den > 0 ) ? av_q2d( fr ) : 30.0;
		if ( m_flFps < 1.0 || m_flFps > 240.0 )
			m_flFps = 30.0;

		if ( pStream->nb_frames > 0 )
			m_nFrameCount = (int)pStream->nb_frames;
		else if ( m_pFmtCtx->duration > 0 )
			m_nFrameCount = (int)( (double)m_pFmtCtx->duration / (double)AV_TIME_BASE * m_flFps );
		else
			m_nFrameCount = 1;

		m_pSwsCtx = sws_getContext(
			m_nWidth, m_nHeight, m_pCodecCtx->pix_fmt,
			m_nWidth, m_nHeight, AV_PIX_FMT_BGRA,
			SWS_BILINEAR, nullptr, nullptr, nullptr );
		if ( !m_pSwsCtx )
			return false;

		m_pFrame = av_frame_alloc();
		m_pPacket = av_packet_alloc();
		m_BGRA.assign( (size_t)m_nWidth * (size_t)m_nHeight * 4, 0 );
		// Force alpha=255 for initial black frame
		for ( size_t i = 3; i < m_BGRA.size(); i += 4 )
			m_BGRA[i] = 255;

		// Optional audio stream (skipped when BIK_NO_AUDIO is set or file has no audio)
		if ( !( flags & BIK_NO_AUDIO ) )
		{
			const AVCodec *pAudioCodec = nullptr;
			int aIdx = av_find_best_stream( m_pFmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, &pAudioCodec, 0 );
			if ( aIdx >= 0 && pAudioCodec )
			{
				AVStream *pAStream = m_pFmtCtx->streams[aIdx];
				AVCodecContext *pACtx = avcodec_alloc_context3( pAudioCodec );
				if ( pACtx && avcodec_parameters_to_context( pACtx, pAStream->codecpar ) >= 0 &&
				     avcodec_open2( pACtx, pAudioCodec, nullptr ) >= 0 )
				{
					const int nOutRate = CBikAudioOut::OutputRate( pACtx->sample_rate );
					AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
					SwrContext *pSwr = nullptr;
					if ( nOutRate > 0 &&
						swr_alloc_set_opts2( &pSwr,
							&outLayout, AV_SAMPLE_FMT_S16, nOutRate,
							&pACtx->ch_layout, pACtx->sample_fmt, pACtx->sample_rate,
							0, nullptr ) == 0 && swr_init( pSwr ) == 0 &&
						m_Audio.Open( nOutRate ) )
					{
						m_nAudioStream = aIdx;
						m_pAudioCodecCtx = pACtx;
						m_pSwrCtx = pSwr;
						m_pAudioFrame = av_frame_alloc();
						RefreshVolume();
					}
					else
					{
						if ( pSwr ) swr_free( &pSwr );
						avcodec_free_context( &pACtx );
					}
				}
				else if ( pACtx )
				{
					avcodec_free_context( &pACtx );
				}
			}
		}

		DecodeNextFrame();
		m_flLastFrameTime = Plat_FloatTime();

		if ( !materials )
			return false;

		static uint64_t s_nUniqueId = 0;
		uint64_t uid = ++s_nUniqueId;
		std::string uniqueMatName = std::string( pMaterialName ) + "_" + std::to_string( uid );
		std::string texName = uniqueMatName + "_tex";
		m_Regen.m_pOwner = this;
		m_pTexture = materials->CreateProceduralTexture(
			texName.c_str(),
			TEXTURE_GROUP_VGUI,
			m_nWidth,
			m_nHeight,
			IMAGE_FORMAT_BGRA8888,
			TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP |
			TEXTUREFLAGS_PROCEDURAL | TEXTUREFLAGS_SINGLECOPY | TEXTUREFLAGS_NOLOD );
		if ( !m_pTexture )
			return false;
		m_pTexture->SetTextureRegenerator( &m_Regen );
		m_pTexture->Download();

		KeyValues *pVMT = new KeyValues( "UnlitGeneric" );
		pVMT->SetString( "$basetexture", texName.c_str() );
		pVMT->SetInt( "$nofog", 1 );
		pVMT->SetInt( "$nolod", 1 );
		pVMT->SetInt( "$nomip", 1 );
		m_pMaterial = materials->CreateMaterial( uniqueMatName.c_str(), pVMT );
		if ( !m_pMaterial )
			return false;
		m_pMaterial->Refresh();
		return true;
	}
};

void CFFmpegBikRegenerator::RegenerateTextureBits( ITexture *pTexture, IVTFTexture *pVTFTexture, Rect_t *pRect )
{
	if ( !m_pOwner || !pVTFTexture || m_pOwner->m_BGRA.empty() )
		return;
	unsigned char *pDst = pVTFTexture->ImageData( 0, 0, 0 );
	if ( !pDst )
		return;
	const int w = pVTFTexture->Width();
	const int h = pVTFTexture->Height();
	const int srcW = m_pOwner->m_nWidth;
	const int srcH = m_pOwner->m_nHeight;
	const int copyW = ( w < srcW ) ? w : srcW;
	const int copyH = ( h < srcH ) ? h : srcH;
	for ( int y = 0; y < copyH; ++y )
	{
		memcpy( pDst + (size_t)y * w * 4, m_pOwner->m_BGRA.data() + (size_t)y * srcW * 4, (size_t)copyW * 4 );
	}
}

//-----------------------------------------------------------------------------
// IBik AppSystem implementation
//-----------------------------------------------------------------------------
class CFFmpegBik final : public CTier2AppSystem<IBik>
{
	typedef CTier2AppSystem<IBik> BaseClass;

	// Written only on the main thread, under g_BikAudioMutex (the Linux mixer thread reads it).
	std::unordered_map<BIKMaterial_t, CFFmpegBikMaterial *> m_Materials;
	BIKMaterial_t m_NextHandle = 1;
	int m_nGlobalAlloc = 0;

	static bool ResolveBikPath( const char *pFileName, const char *pPathID, char *pOut, int nOutSize )
	{
		if ( !pFileName || !pFileName[0] || !g_pFullFileSystem )
			return false;

		std::vector<std::string> baseCandidates;
		baseCandidates.push_back( pFileName );
		if ( Q_strnicmp( pFileName, "media/", 6 ) != 0 && Q_strnicmp( pFileName, "media\\", 6 ) != 0 )
			baseCandidates.push_back( std::string( "media/" ) + pFileName );

		std::vector<std::string> candidates;
		for ( const std::string &b : baseCandidates )
		{
			candidates.push_back( b );
			if ( b.size() < 4 || Q_stricmp( b.c_str() + b.size() - 4, ".bik" ) != 0 )
				candidates.push_back( b + ".bik" );
		}

		for ( const std::string &c : candidates )
		{
			std::string norm = c;
			for ( char &ch : norm ) if ( ch == '\\' ) ch = '/';
			if ( g_pFullFileSystem->RelativePathToFullPath( norm.c_str(), pPathID, pOut, nOutSize ) )
				return true;
			// Lowercase fallback for case-sensitive volumes
			for ( char &ch : norm ) if ( ch >= 'A' && ch <= 'Z' ) ch = ch - 'A' + 'a';
			if ( g_pFullFileSystem->RelativePathToFullPath( norm.c_str(), pPathID, pOut, nOutSize ) )
				return true;
		}
		return false;
	}

	CFFmpegBikMaterial *FindMat( BIKMaterial_t h )
	{
		auto it = m_Materials.find( h );
		return ( it != m_Materials.end() ) ? it->second : nullptr;
	}

public:
	void *QueryInterface( const char *pInterfaceName ) override
	{
		if ( !Q_strncmp( pInterfaceName, BIK_INTERFACE_VERSION, Q_strlen( BIK_INTERFACE_VERSION ) + 1 ) )
			return static_cast<IBik *>( this );
		return nullptr;
	}

	void Shutdown() override
	{
		std::unordered_map<BIKMaterial_t, CFFmpegBikMaterial *> toDelete;
		{
			std::lock_guard<std::mutex> lock( g_BikAudioMutex );
			toDelete.swap( m_Materials );
		}
		for ( auto &kv : toDelete )
			delete kv.second;
		BaseClass::Shutdown();
	}

	BIKMaterial_t CreateMaterial( const char *pMaterialName, const char *pFileName, const char *pPathID, int flags = 0 ) override
	{
		char fullPath[MAX_PATH] = {};
		if ( !ResolveBikPath( pFileName, pPathID, fullPath, sizeof( fullPath ) ) )
		{
			Warning( "[bik_ffmpeg] Could not resolve movie path: %s\n", pFileName ? pFileName : "(null)" );
			return BIKMATERIAL_INVALID;
		}

		CFFmpegBikMaterial *pMat = new CFFmpegBikMaterial();
		if ( !pMat->Init( pMaterialName, fullPath, flags ) )
		{
			delete pMat;
			return BIKMATERIAL_INVALID;
		}

		BIKMaterial_t h = m_NextHandle++;
		if ( h == BIKMATERIAL_INVALID )
			h = m_NextHandle++;
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		m_Materials[h] = pMat;
		return h;
	}

	void DestroyMaterial( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = nullptr;
		{
			std::lock_guard<std::mutex> lock( g_BikAudioMutex );
			auto it = m_Materials.find( hMaterial );
			if ( it == m_Materials.end() )
				return;
			pMat = it->second;
			m_Materials.erase( it );
		}
		delete pMat;
	}

	bool Update( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		if ( !pMat )
			return false;
		if ( pMat->m_bPaused )
			return true;
		const double flFrameTime = 1.0 / pMat->m_flFps;
		double now = Plat_FloatTime();
		if ( ( now - pMat->m_flLastFrameTime ) < flFrameTime )
			return !pMat->m_bEOF;
		// Frames advance on a fixed clock (not "now"), so the picture keeps pace with the audio;
		// when behind, decode up to a few frames to catch up, and resync after a long stall.
		bool bDecoded = false;
		for ( int i = 0; i < 4 && ( now - pMat->m_flLastFrameTime ) >= flFrameTime; ++i )
		{
			if ( !pMat->DecodeNextFrame() )
			{
				if ( bDecoded && pMat->m_pTexture )
					pMat->m_pTexture->Download();
				return false;
			}
			bDecoded = true;
			pMat->m_flLastFrameTime += flFrameTime;
		}
		if ( ( now - pMat->m_flLastFrameTime ) > 0.25 )
			pMat->m_flLastFrameTime = now;
		if ( pMat->m_pTexture )
			pMat->m_pTexture->Download();
		return true;
	}

	bool ReadyForSwap( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		if ( !pMat || pMat->m_bPaused || pMat->m_bEOF )
			return false;
		double now = Plat_FloatTime();
		return ( now - pMat->m_flLastFrameTime ) >= ( 1.0 / pMat->m_flFps );
	}

	IMaterial *GetMaterial( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		return pMat ? pMat->m_pMaterial : nullptr;
	}

	void GetTexCoordRange( BIKMaterial_t hMaterial, float *pMaxU, float *pMaxV ) override
	{
		if ( pMaxU ) *pMaxU = 1.0f;
		if ( pMaxV ) *pMaxV = 1.0f;
	}

	void GetFrameSize( BIKMaterial_t hMaterial, int *pWidth, int *pHeight ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		if ( pWidth ) *pWidth = pMat ? pMat->m_nWidth : 0;
		if ( pHeight ) *pHeight = pMat ? pMat->m_nHeight : 0;
	}

	int GetFrameRate( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		return pMat ? (int)( pMat->m_flFps + 0.5 ) : 30;
	}

	int GetFrameCount( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		return pMat ? pMat->m_nFrameCount : 0;
	}

	int GetFrame( BIKMaterial_t hMaterial ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		return pMat ? pMat->m_nCurFrame : 0;
	}

	void SetFrame( BIKMaterial_t hMaterial, float flFrame ) override
	{
		CFFmpegBikMaterial *pMat = FindMat( hMaterial );
		if ( !pMat || !pMat->m_pFmtCtx || pMat->m_nVideoStream < 0 )
			return;
		AVStream *pStream = pMat->m_pFmtCtx->streams[pMat->m_nVideoStream];
		double secs = ( flFrame > 0.0f ) ? ( flFrame / pMat->m_flFps ) : 0.0;
		int64_t ts = (int64_t)( secs / av_q2d( pStream->time_base ) );
		av_seek_frame( pMat->m_pFmtCtx, pMat->m_nVideoStream, ts, AVSEEK_FLAG_BACKWARD );
		avcodec_flush_buffers( pMat->m_pCodecCtx );
		if ( pMat->m_pAudioCodecCtx ) avcodec_flush_buffers( pMat->m_pAudioCodecCtx );
		pMat->FreeParkedVideo();
		pMat->m_bReadEOF = false;
		pMat->m_Audio.Clear();
		pMat->m_nCurFrame = (int)flFrame;
		pMat->m_bEOF = false;
		if ( pMat->DecodeNextFrame() && pMat->m_pTexture )
			pMat->m_pTexture->Download();
		pMat->m_flLastFrameTime = Plat_FloatTime();
	}

#if defined( WIN32 ) && !defined( _X360 )
	// Movie audio has its own waveOut stream; the engine's DirectSound/Miles device isn't used.
	bool SetDirectSoundDevice( void *pDevice ) override { return true; }
	bool SetMilesSoundDevice( void *pDevice ) override { return true; }
#elif defined( LINUX )
	bool SetSDLDevice( int frequency, uint16 format, int nchannels ) override
	{
		// The engine hands SDLMixerAudioCallback signed 16-bit stereo at this rate.
		g_nBikMixRate = frequency;
		return true;
	}

	bool SDLMixerAudioCallback( void *stream, int len ) override
	{
		std::lock_guard<std::mutex> lock( g_BikAudioMutex );
		bool bMixed = false;
		for ( auto &kv : m_Materials )
			bMixed |= kv.second->m_Audio.MixLocked( (int16_t *)stream, (size_t)len / sizeof( int16_t ) );
		return bMixed;
	}
#endif

	void Pause( BIKMaterial_t hMaterial ) override
	{
		if ( CFFmpegBikMaterial *pMat = FindMat( hMaterial ) )
		{
			pMat->m_bPaused = true;
			pMat->m_Audio.SetPaused( true );
		}
	}

	void Unpause( BIKMaterial_t hMaterial ) override
	{
		if ( CFFmpegBikMaterial *pMat = FindMat( hMaterial ) )
		{
			pMat->m_bPaused = false;
			pMat->m_flLastFrameTime = Plat_FloatTime();
			pMat->m_Audio.SetPaused( false );
		}
	}

	int GetGlobalMaterialAllocationNumber( void ) override { return m_nGlobalAlloc++; }
	bool PrecacheMovie( const char *pFileName, const char *pPathID = NULL ) override { return true; }
	void *GetPrecachedMovie( const char *pFileName ) override { return nullptr; }
	void EvictPrecachedMovie( const char *pFileName ) override {}
	void EvictAllPrecachedMovies() override {}
	void UpdateVolume( BIKMaterial_t hMaterial ) override
	{
		if ( CFFmpegBikMaterial *pMat = FindMat( hMaterial ) )
			pMat->RefreshVolume();
	}
	bool IsMovieResidentInMemory( BIKMaterial_t hMaterial ) override { return FindMat( hMaterial ) != nullptr; }
};

static CFFmpegBik g_FFmpegBik;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CFFmpegBik, IBik, BIK_INTERFACE_VERSION, g_FFmpegBik );
