#pragma once

#include "Includes.h"
#include "Renderer.h"
#include "Debug.h"
#include "Vectors.h"
#include "Color.h"
#include "ThreadManager.h"
#include "ThreadLockHelper.h"  // Added the ThreadLockHelper include

#if defined(PLATFORM_WINDOWS)
    // Windows & DirectShow related includes
    #include <dshow.h>
    #include <evr.h>
    #include <mfapi.h>
    #include <mfidl.h>
    #include <mfreadwrite.h>
    #include <d3d11.h>
    #include <xaudio2.h>

    // Link required libraries
    #pragma comment(lib, "strmiids.lib")
    #pragma comment(lib, "mf.lib")
    #pragma comment(lib, "mfplat.lib")
    #pragma comment(lib, "mfreadwrite.lib")
    #pragma comment(lib, "mfuuid.lib")
    #pragma comment(lib, "dxva2.lib")
    #pragma comment(lib, "evr.lib")
    #pragma comment(lib, "xaudio2.lib")
#endif

// Forward declarations
class Renderer;
class Debug;
class ThreadManager;

extern bool gameplayPlaybackActive; // Owned by the rendering thread; suppresses live game overlays.

class MoviePlayer {
public:
    MoviePlayer();
    ~MoviePlayer();

    // Initialize the movie player.
    // fps       – target playback frame rate; used to gate how far audio reads ahead of video.
    // enableAudio – pass false to suppress audio entirely.
    bool Initialize(std::shared_ptr<Renderer> rendererPtr, ThreadManager* threadManager,
                    float fps = 30.0f, bool enableAudio = true);

    // Open a movie file for playback
    bool OpenMovie(const std::wstring& filePath);
    // Queue from an overlay; perform decoder/GPU resource changes at the next
    // frame boundary, outside BeginDraw. An empty path requests Stop().
    void RequestMovie(const std::wstring& path, bool holdOpeningFrame = false);
    void ResumeRequestedMovie() { m_resumeRequested.store(true); }
    void ProcessMovieRequest();

    // Play, pause, stop control
    bool Play();
    bool Pause();
    bool Stop();

    // Reset all internal state, shut down and reinitialize Media Foundation (and audio
    // if enabled), leaving the player ready to accept a new OpenMovie() call.
    // Platform-guarded: Windows uses MF/XAudio2; Linux stub (GStreamer); macOS stub (AVFoundation).
    bool Reset();

    // Seek to a position in the movie (in seconds)
    bool SeekTo(double timeInSeconds);

    // Get movie information
    double GetDuration();                                                                   // Returns duration in seconds
    double GetCurrentPosition();                                                            // Returns current position in seconds
    Vector2 GetVideoDimensions();                                                           // Returns video dimensions

    // Is the movie currently playing?
    bool IsPlaying() const;
    bool IsPaused() const;

    // NEW: Direct update method called from renderer each frame
    bool UpdateFrame();

    // Vulkan/OpenGL path: returns a CPU-side BGRA frame buffer decoded from the current
    // video sample.  Returns nullptr if no frame is ready or CPU decoding is unavailable.
    const uint8_t* GetCurrentFrameRGBA(uint32_t& outWidth, uint32_t& outHeight);

    // Render the current video frame (called from the rendering thread)
    void Render(const Vector2& position, const Vector2& size);

    // Clean up resources
    void Cleanup();

private:
    std::atomic<bool> m_movieRequested { false };
    std::mutex m_requestMutex;
    std::wstring m_requestedMovie;
    std::atomic<bool> m_holdOpeningFrame { false }, m_resumeRequested { false };
#if defined(PLATFORM_WINDOWS)
    // XAudio2 voice callback — frees the per-buffer BYTE* copy on completion
    struct AudioVoiceCallback : public IXAudio2VoiceCallback {
        void STDMETHODCALLTYPE OnBufferEnd(void* pContext) override { delete[] static_cast<BYTE*>(pContext); }
        void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
        void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
        void STDMETHODCALLTYPE OnStreamEnd() override {}
        void STDMETHODCALLTYPE OnBufferStart(void*) override {}
        void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
        void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}
    };

    // Initialize Media Foundation
    bool InitializeMF();

    // Detect video codec from the file
    bool DetectVideoCodec(const std::wstring& filePath, std::wstring& codecName);

    // Create Direct3D 11 texture for video rendering
    bool CreateVideoTexture(UINT width, UINT height, bool isHevcContent = false);

    // Update texture with current video frame
    bool UpdateVideoTexture();

    // Generate a placeholder frame when actual video frames cannot be decoded
    void GeneratePlaceholderFrame();

    // Process a video sample
    void ProcessVideoSample(IMFSample* pSample);

    // Convert DirectShow/MF time format to seconds
    double ConvertMFTimeToSeconds(LONGLONG mfTime);

    // Convert seconds to DirectShow/MF time format
    LONGLONG ConvertSecondsToMFTime(double seconds);

    // Helper for error reporting
    void LogMediaError(HRESULT hr, const wchar_t* operation);

    // NEW: Read the next video sample
    bool ReadNextSample();

    // CPU-side frame decode for Vulkan/OpenGL renderers (no D3D11 texture required)
    bool UpdateVideoTextureCPU();

    // Audio helpers
    bool InitializeAudio();
    void ConfigureAudioStream();
    bool ReadAudioSample();
    void CleanupAudio();
#else
    // Linux / Android (Phase A): no Media Foundation / DirectShow / XAudio2.
    // The helpers above are Windows-only; the Linux stub in MoviePlayer.cpp
    // implements only the public API.
#endif

private:
#if defined(PLATFORM_WINDOWS)
    // Media Foundation objects
    IMFSourceReader* m_pSourceReader;
    IMFSample* m_pCurrentSample;
    IMFMediaType* m_pVideoMediaType;

    // Renderer reference
    std::shared_ptr<Renderer> m_renderer;

    // Thread Manager reference
    ThreadManager* m_threadManager;

    // DirectX texture for video frames
    ComPtr<ID3D11Texture2D> m_videoTexture;
    ComPtr<ID3D11Texture2D> m_videoRenderTexture;                                           // Additional texture for dual-texture system
    ComPtr<ID3D11ShaderResourceView> m_videoTextureView;
    int m_videoTextureIndex;                                                                // Index in the renderer's texture array (DX11 or DX12 D2D slot)
    // DX12 uses a D2D bitmap slot allocated via DX12Renderer::CreateVideoD2DTexture.
    // No separate member needed beyond m_videoTextureIndex (which stores the D2D slot index).

    // Video information
    UINT m_videoWidth;
    UINT m_videoHeight;
    LONGLONG m_videoDuration;
    GUID m_videoSubtype;

    // Playback states
    std::atomic<bool> m_isInitialized;
    std::atomic<bool> m_isPlaying;
    std::atomic<bool> m_isPaused;
    std::atomic<bool> m_hasVideo;
    std::atomic<bool> m_hasAudio;

    // Current playback position in 100-nanosecond units (Media Foundation time format)
    std::atomic<LONGLONG> m_llCurrentPosition;

    // Thread synchronization
    std::recursive_mutex m_mutex;

    // Playback wall-clock origin and corresponding media-time origin for A/V sync.
    // m_playStartWallTime is reset on Play() and recalibrated on resume-from-pause.
    // m_playStartMediaTime is the PTS of the first video frame (-1 = not yet known).
    std::chrono::steady_clock::time_point m_playStartWallTime;
    LONGLONG m_playStartMediaTime;

    // Timestamp of the last presented frame (for stats/debug).
    std::chrono::steady_clock::time_point m_lastFrameTime;

    // NEW: Frame ready flag to indicate if we have a new frame to render
    std::atomic<bool> m_hasNewFrame;

    // Audio playback
    bool m_enableAudio;
    float m_targetFPS;
    LONGLONG m_audioReadPosition;   // MF PTS of the last audio sample submitted to XAudio2 (used to gate read-ahead)
    UINT64   m_audioStartSamples;   // SamplesPlayed at the start of the current XAudio2 voice cycle (reset each Start())
    UINT64   m_samplesPlayedOffset; // Accumulated samples from completed voice cycles (pause/resume carry-over)
    LONGLONG m_firstAudioSamplePTS; // MF PTS of the first audio buffer ever submitted; -1 = not yet anchored
    IXAudio2* m_pXAudio2;
    IXAudio2MasteringVoice* m_pMasterVoice;
    IXAudio2SourceVoice* m_pSourceVoice;
    WAVEFORMATEX m_audioFormat;
    AudioVoiceCallback m_voiceCallback;
    static constexpr UINT32 AUDIO_MAX_QUEUED_BUFFERS = 8;  // Increased from 3; prevents XAudio2 starvation at high framerates

    // CPU-side frame buffer for Vulkan/OpenGL renderers
    std::vector<uint8_t> m_cpuFrameBuffer;
    uint32_t             m_cpuFrameWidth  = 0;
    uint32_t             m_cpuFrameHeight = 0;

    // Predefined lock names for consistency
    static constexpr const char* MOVIE_MUTEX_LOCK = "movie_mutex";
    static constexpr const char* MOVIE_UPDATE_LOCK = "movie_update_lock";
    static constexpr const char* MOVIE_CONTROL_LOCK = "movie_control_lock";
    static constexpr const char* RENDERER_FRAME_LOCK = "renderer_frame_lock";
    static constexpr const char* D2D_DRAW_LOCK = "d2d_draw_lock";
#else
    // Linux / Android stub state (Phase A): no Media Foundation, DirectShow,
    // Direct3D 11 or XAudio2. Only the state the public stub API needs is kept.
    std::shared_ptr<Renderer> m_renderer;
    ThreadManager* m_threadManager;
    int m_videoTextureIndex;
    UINT m_videoWidth;
    UINT m_videoHeight;
    LONGLONG m_videoDuration;
    std::atomic<bool> m_isInitialized;
    std::atomic<bool> m_isPlaying;
    std::atomic<bool> m_isPaused;
    std::atomic<bool> m_hasVideo;
    std::atomic<bool> m_hasAudio;
    std::atomic<LONGLONG> m_llCurrentPosition;
    std::recursive_mutex m_mutex;
    std::chrono::steady_clock::time_point m_playStartWallTime;
    LONGLONG m_playStartMediaTime;
    std::chrono::steady_clock::time_point m_lastFrameTime;
    std::atomic<bool> m_hasNewFrame;
    bool m_enableAudio;
    float m_targetFPS;
    LONGLONG m_audioReadPosition;
    std::uint64_t m_audioStartSamples;
    std::uint64_t m_samplesPlayedOffset;
    LONGLONG m_firstAudioSamplePTS;
    std::vector<uint8_t> m_cpuFrameBuffer;
    uint32_t             m_cpuFrameWidth  = 0;
    uint32_t             m_cpuFrameHeight = 0;

    // FFmpeg decoder state (Linux/Android only). Opaque void* so the FFmpeg
    // headers stay out of this header — the real struct (MovieFFmpeg) lives
    // in MoviePlayer.cpp and is only allocated when HAS_FFMPEG is true.
    // nullptr when FFmpeg is unavailable or no movie is open.
    void* m_ffmpeg = nullptr;

    // Android MediaCodec decoder state (Phase D step 4). Opaque void* so
    // the NDK media headers stay out of this header — the real struct
    // (MovieMediaCodec) lives in android-movieplayer.h and is only
    // allocated when HAS_MEDIACODEC is true (Android). nullptr when no
    // movie is open.
    void* m_mediacodec = nullptr;

    // Apple AVFoundation decoder state (Metal port, 2 Dec 2026). Opaque
    // void* so the AVFoundation headers stay out of this header — the real
    // struct (MovieAVFoundation) lives in apple-movieplayer.mm and is only
    // allocated when HAS_AVFOUNDATION is true (Apple). nullptr when no
    // movie is open.
    void* m_avfoundation = nullptr;

    // FFmpeg backend helpers (MoviePlayer.cpp, Linux/Android only). The
    // FFmpeg state is passed as the opaque void* m_ffmpeg, and decoded
    // frames as void* too, because the real MovieFFmpeg / AVFrame types
    // live only in MoviePlayer.cpp. Caller must hold m_mutex.
    void CloseFFmpegLocked();
    void PresentVideoFrameLocked(void* ff, void* frame, double ptsAbsSeconds);
    void DrainAudioBacklogLocked(void* ff);
    void ResampleAndQueueAudioLocked(void* ff, void* frame);
    bool DecodeUntilLocked(double mediaTime);

#if defined(PLATFORM_ANDROID)
    // Android MediaCodec backend helpers (android-movieplayer.cpp).
    // The MediaCodec state is the opaque void* m_mediacodec. Caller must
    // hold m_mutex (UpdateFrameMediaCodecLocked takes the try-lock itself,
    // like UpdateFrame).
    void CloseMediaCodecLocked();
    bool OpenMovieMediaCodecLocked(const std::wstring& filePath);
    bool PlayMediaCodecLocked();
    bool PauseMediaCodecLocked();
    bool StopMediaCodecLocked();
    bool ResetMediaCodecLocked();
    bool SeekToMediaCodecLocked(double timeInSeconds);
    bool UpdateFrameMediaCodecLocked();
    bool DecodeUntilMediaCodecLocked(double mediaTimeRel);
    void PresentVideoFrameMediaCodecLocked(void* mc, const uint8_t* buf, size_t bufSize, double ptsAbsSeconds);
    void DrainAudioBacklogMediaCodecLocked(void* mc);
    void ResampleAndQueueAudioMediaCodecLocked(void* mc, const uint8_t* pcm, size_t byteCount);
#endif

#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)
    // Apple AVFoundation backend helpers (apple-movieplayer.mm, Metal
    // port 2 Dec 2026). The AVFoundation state is the opaque void*
    // m_avfoundation; samples are passed as void* so this header stays
    // free of AVFoundation types (same shape as the FFmpeg helper's
    // void* frame). Caller must hold m_mutex (UpdateFrameAVFoundationLocked
    // takes the try-lock itself, like UpdateFrame).
    void CloseAVFoundationLocked();
    bool OpenMovieAVFoundationLocked(const std::wstring& filePath);
    bool PlayAVFoundationLocked();
    bool PauseAVFoundationLocked();
    bool StopAVFoundationLocked();
    bool ResetAVFoundationLocked();
    bool SeekToAVFoundationLocked(double timeInSeconds);
    bool UpdateFrameAVFoundationLocked();
    bool DecodeUntilAVFoundationLocked(double mediaTimeRel);
    void PresentVideoFrameAVFoundationLocked(void* mc, void* sample, double ptsAbsSeconds);
    void DrainAudioBacklogAVFoundationLocked(void* mc);
    void QueueAudioAVFoundationLocked(void* mc, const uint8_t* pcm, size_t byteCount);
#endif

    static constexpr const char* MOVIE_MUTEX_LOCK = "movie_mutex";
    static constexpr const char* MOVIE_UPDATE_LOCK = "movie_update_lock";
    static constexpr const char* MOVIE_CONTROL_LOCK = "movie_control_lock";
    static constexpr const char* RENDERER_FRAME_LOCK = "renderer_frame_lock";
    static constexpr const char* D2D_DRAW_LOCK = "d2d_draw_lock";
#endif
};
