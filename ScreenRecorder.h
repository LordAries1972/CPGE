// ScreenRecorder.h
// ================
// Real-time screen + audio capture to MP4 (H.264 video, AAC audio).
//
// MicMode::Mixed    — AudioCaptureThread polls both loopback and mic inline.
//                     Mic is blended into game audio before encoding. One track.
// MicMode::Separate — dedicated mic thread writes a second AAC stream.
//                     Two tracks in the MP4 for post-production mixing.
//
// Usage:
//   StartRecording(w, h, RecordFPS::FPS_60, path);
//   StartRecording(w, h, RecordFPS::FPS_60, path, MicMode::Mixed);
//   StartRecording(w, h, RecordFPS::FPS_60, path, MicMode::Separate, AudioBitrate::Kbps_256);
//   CaptureFrame(device, context, swapChain);  // once per frame, before Present
//   StopRecording();
//
// All audio streams (game + mic) are timestamp-locked to the video FPS clock.
// AudioBitrate applies to every AAC stream written to the MP4.
// ------------------------------------------------------------------------------------
#pragma once

#include "Includes.h"
#if defined(__USE_DIRECTX_12__)
    #include <d3d12.h>
    #include <dxgi1_4.h>
#endif
#if defined(PLATFORM_WINDOWS)
    #include <mfapi.h>
    #include <mfidl.h>
    #include <mfreadwrite.h>
    #include <mmdeviceapi.h>
    #include <audioclient.h>
#endif
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#if defined(PLATFORM_WINDOWS)
    #pragma comment(lib, "mf.lib")
    #pragma comment(lib, "mfplat.lib")
    #pragma comment(lib, "mfreadwrite.lib")
    #pragma comment(lib, "mfuuid.lib")
    #pragma comment(lib, "ole32.lib")
#endif

enum class RecordFPS : std::uint32_t
{
    FPS_15  = 15,
    FPS_30  = 30,
    FPS_60  = 60,
    FPS_90  = 90,
    FPS_120 = 120
};


// AAC audio bitrate — applied to every audio stream (game + mic).
// All streams are timestamp-locked to the video FPS clock regardless of bitrate.
enum class AudioBitrate : std::uint32_t
{
    Kbps_64  =  64'000,
    Kbps_96  =  96'000,
    Kbps_128 = 128'000,
    Kbps_192 = 192'000,   // default
    Kbps_256 = 256'000,
    Kbps_320 = 320'000
};

enum class MicMode : int
{
    Off      = 0,   // no microphone
    Mixed    = 1,   // mic blended into game audio track (single track)
    Separate = 2    // mic as separate AAC track (two tracks, use editor to balance)
};

class ScreenRecorder
{
public:
    ScreenRecorder();
    ~ScreenRecorder();

    bool StartRecording(UINT width, UINT height, RecordFPS fps,
                        const std::wstring& outputPath,
                        MicMode     micMode     = MicMode::Off,
                        AudioBitrate audioBitrate = AudioBitrate::Kbps_192,
                        bool captureAudio = true);
    // Gameplay archives omit menus/pauses without changing the playback rate.
    void SetCaptureEnabled(bool enabled);

    void StopRecording();

#if defined(__USE_DIRECTX_12__)
    // Capture the DX12 back-buffer into the MF video stream.
    // Call this AFTER ExecuteCommandLists (GPU render done) and BEFORE Present.
    // device / queue / swapChain — active DX12 objects from the renderer.
    // frameIndex — current swap-chain back-buffer index.
    // queueMutex — serialises command submission from multiple threads.
    void CaptureFrame(ID3D12Device*       device,
                      ID3D12CommandQueue* queue,
                      IDXGISwapChain4*    swapChain,
                      UINT                frameIndex,
                      std::mutex*         queueMutex = nullptr);
#elif defined(__USE_DIRECTX_11__)
    void CaptureFrame(ID3D11Device*        device,
                      ID3D11DeviceContext* context,
                      IDXGISwapChain1*     swapChain);
#elif defined(__USE_OPENGL__)
    // Capture the current OpenGL back-buffer via glReadPixels.
    // Call BEFORE SwapBuffers so the fully-composed frame is read.
    // (Windows MF path and Linux FFmpeg path share this overload.)
    void CaptureFrame(UINT width, UINT height);
#elif defined(__USE_VULKAN__)
    // Capture the presented swap chain image into the video stream.
    // Call this AFTER vkWaitForFences (GPU render done) and BEFORE vkQueuePresentKHR.
    // srcLayout  — image layout after the render pass (typically VK_IMAGE_LAYOUT_PRESENT_SRC_KHR).
    // queueMutex — renderer's queue mutex to serialise one-shot CB submissions.
    // presentSemaphore / queueFamily — Linux / Android only (asynchronous capture): the semaphore the present will wait
    // on (the capture submission waits on it and signals it again) and the family of `queue`.  There the caller does
    // NOT wait for the render fence.  The Windows path ignores both and still needs the render fence wait.
    // (Windows MF path and Linux FFmpeg path share this overload.)
    void CaptureFrame(VkDevice         device,
                      VkPhysicalDevice physDevice,
                      VkCommandPool    cmdPool,
                      VkQueue          queue,
                      VkImage          swapchainImage,
                      VkImageLayout    srcLayout,
                      VkFormat         format,
                      uint32_t         width,
                      uint32_t         height,
                      std::mutex*      queueMutex = nullptr,
                      VkSemaphore      presentSemaphore = VK_NULL_HANDLE,
                      uint32_t         queueFamily = UINT32_MAX);
#endif

    bool      IsRecording()  const { return m_isRecording.load(); }
    LONGLONG VideoFrames() const { return m_videoFrameIndex.load(); }
    RecordFPS GetTargetFPS() const { return m_targetFPS; }

    // Mic gain controls — safe to call while recording.
    // Monitor gain: how loud you hear yourself (0.0 = silent, 1.0 = unity, 2.0 = double).
    // Record  gain: how loud the mic is in the recording when not monitoring
    //               (monitoring active = loopback captures mic, this has no effect).
    void  SetMicMonitorGain(float g) { m_micMonitorGain = g < 0.f ? 0.f : (g > 20.f ? 20.f : g); }
    float GetMicMonitorGain() const  { return m_micMonitorGain; }
    void  SetMicRecordGain (float g) { m_micRecordGain  = g < 0.f ? 0.f : (g > 20.f ? 20.f : g); }
    float GetMicRecordGain () const  { return m_micRecordGain;  }

private:
#if defined(PLATFORM_WINDOWS)
    void WriteVideoFrame(const BYTE* pData, UINT rowPitch, LONGLONG ts, bool swapRedBlue = false);   // swapRedBlue: the source is RGBA

    bool InitAudioCapture();
    void AudioCaptureThread();   // handles loopback + inline mic poll (Mixed mode)
    void CleanupAudio();

    bool InitMicCapture();
    void MicCaptureThread();     // Separate mode only
    void CleanupMic();

    bool InitMonitor();
    void WriteMonitorSamples(const BYTE* pMicData, UINT32 micFrames);
    void CleanupMonitor();

    // Inline mic mix — called from AudioCaptureThread only (no mutex needed)
    void MixMicInline(BYTE* pDst, UINT32 gameFrames);

    // ---- MF Sink Writer ----
    IMFSinkWriter*          m_pSinkWriter;
    DWORD                   m_videoStreamIndex;
    DWORD                   m_audioStreamIndex;

    // ---- Renderer-specific capture resources ----
#if defined(__USE_DIRECTX_12__)
    // DX12 capture: a small ring of readback buffers.  CaptureFrame only submits the GPU copy and returns; a later
    // call encodes the slot once the GPU has passed its fence value, so the render thread never waits for the GPU.
    // Buffers, allocators and lists are created on first use and kept until the recording stops.
    static constexpr UINT kDx12CaptureSlots = 3;
    struct Dx12CaptureSlot
    {
        ComPtr<ID3D12Resource>            readback;           // CPU-readable copy of the back buffer
        ComPtr<ID3D12CommandAllocator>    allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        UINT64   fenceValue = 0;                              // the copy is finished when the fence reaches this
        LONGLONG timestamp = 0;                               // video time of the frame (100 ns units)
        LONGLONG pausedTicks = 0;                             // pause time already elapsed when it was captured
        bool     swapRedBlue = false;                         // RGBA back buffer: the encoder wants BGRA
    };
    Dx12CaptureSlot      m_dx12Capture[kDx12CaptureSlots];
    UINT                 m_dx12CaptureNext = 0;               // slot the next capture goes into
    UINT                 m_dx12CapturePending = 0;            // slots submitted but not yet encoded
    ComPtr<ID3D12Fence>  m_dx12CaptureFence;
    HANDLE               m_dx12CaptureEvent = nullptr;
    UINT64               m_dx12CaptureFenceValue = 0;
    UINT64               m_dx12ReadbackRowPitch = 0;          // 256-byte-aligned row pitch
    UINT                 m_dx12ReadbackWidth    = 0;          // frame size the buffers were made for
    UINT                 m_dx12ReadbackHeight   = 0;
    void DrainDX12Capture(bool wait);                         // encode finished slots, oldest first (caller holds m_mutex)
    void CleanupDX12Capture();
#elif defined(__USE_DIRECTX_11__)
    // DX11 capture: a small ring of staging textures.  CaptureFrame only queues the copy; a later call encodes a slot
    // once it can be mapped without waiting, so the render thread never stalls on the graphics card.
    static constexpr UINT kDx11CaptureSlots = 3;
    struct Dx11CaptureSlot
    {
        ComPtr<ID3D11Texture2D> staging;                      // made on first use, kept until the recording stops
        LONGLONG timestamp = 0;                               // video time of the frame (100 ns units)
        LONGLONG pausedTicks = 0;                             // pause time already elapsed when it was captured
    };
    Dx11CaptureSlot             m_dx11Capture[kDx11CaptureSlots];
    UINT                        m_dx11CaptureNext = 0;        // slot the next capture goes into
    UINT                        m_dx11CapturePending = 0;     // slots copied but not yet encoded
    ComPtr<ID3D11DeviceContext> m_dx11CaptureContext;         // the immediate context the copies went to
    DWORD                       m_dx11CaptureThread = 0;      // and the only thread that may use it
    void DrainDX11Capture(bool wait);                         // encode finished slots, oldest first (caller holds m_mutex)
    void CleanupDX11Capture();
#elif defined(__USE_OPENGL__) && defined(PLATFORM_WINDOWS)
    // glReadPixels pixel buffer — resized lazily inside CaptureFrame
    std::vector<BYTE> m_glPixelBuffer;
    UINT              m_glCaptureWidth  = 0;
    UINT              m_glCaptureHeight = 0;
#elif defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS)
    VkBuffer        m_vkStagingBuffer  = VK_NULL_HANDLE;
    VkDeviceMemory  m_vkStagingMemory  = VK_NULL_HANDLE;
    void*           m_vkStagingMapped  = nullptr;
    uint32_t        m_vkStagingWidth   = 0;
    uint32_t        m_vkStagingHeight  = 0;
    VkDevice        m_vkDevice         = VK_NULL_HANDLE;
    void CleanupVulkanCapture();
#endif

    // ---- capture dimensions (even-rounded, set once in StartRecording) ----
    UINT                    m_width;
    UINT                    m_height;

    // ---- frame-rate / timestamp state ----
    RecordFPS               m_targetFPS;
    AudioBitrate            m_audioBitrate;
    LONGLONG                m_framePeriod;
    std::atomic<LONGLONG>   m_videoFrameIndex;
    LONGLONG                m_framePeriodSnapshot;

    LARGE_INTEGER           m_qpcRecordingStart;
    LARGE_INTEGER           m_qpcFreq;
    LARGE_INTEGER           m_lastVideoQpc;    // QPC value of the last written video frame; used to throttle CaptureFrame to target FPS

    // ---- game audio ----
    LONGLONG                m_audioTimestamp;
    IAudioClient*           m_pAudioClient;
    IAudioCaptureClient*    m_pCaptureClient;
    WAVEFORMATEX*           m_pWaveFormat;
    std::thread             m_audioThread;

    // ---- microphone ----
    MicMode                 m_micMode;
    IAudioClient*           m_pMicAudioClient;
    IAudioCaptureClient*    m_pMicCaptureClient;
    WAVEFORMATEX*           m_pMicWaveFormat;
    std::thread             m_micThread;           // Separate mode only

    // Mixed mode: mic accumulator owned exclusively by AudioCaptureThread — no mutex
    std::vector<BYTE>       m_micAccum;
    size_t                  m_micAccumRead;        // read offset — avoids O(n) erase
    bool                    m_micDataLogged;       // one-shot "first data flowing" diagnostic

    // Mic level diagnostics — peak amplitude of the raw mic signal (pre-gain),
    // accumulated in MixMicInline and logged every ~5 seconds. Distinguishes
    // "mic captures voice" from "endpoint delivers noise floor / silence only".
    float                   m_micDiagPeak;
    UINT64                  m_micDiagFrames;

    // Separate mode: mic AAC stream state
    DWORD                   m_micStreamIndex;
    LONGLONG                m_micAudioTimestamp;

    // ---- mic monitoring (render mic to speakers in real-time) ----
    IAudioClient*           m_pMonitorAudioClient;
    IAudioRenderClient*     m_pMonitorRenderClient;
    WAVEFORMATEX*           m_pMonitorFormat;
    UINT32                  m_monitorBufferFrames;
    bool                    m_monitorOnLoopbackDevice; // true when monitor and eConsole loopback share the same physical endpoint
    std::atomic<float>      m_micMonitorGain;     // monitor output volume
    std::atomic<float>      m_micRecordGain;      // blend volume applied only when m_monitorOnLoopbackDevice == false

    // ---- state ----
    std::atomic<bool>       m_isRecording;
    std::atomic<bool>       m_captureEnabled { true };
    LONGLONG m_pauseStart = 0, m_pausedTicks = 0;
    std::mutex              m_mutex;
#else
    // Linux / Android state (Phase B): FFmpeg replaces Media Foundation /
    // WASAPI. Only the state the inline accessors and the FFmpeg .cpp need
    // is kept, mirroring the Windows block above.
    UINT                    m_width;
    UINT                    m_height;
    RecordFPS               m_targetFPS;
    AudioBitrate            m_audioBitrate;
    LONGLONG                m_framePeriod;
    std::atomic<LONGLONG>   m_videoFrameIndex;
    LONGLONG                m_framePeriodSnapshot;
    LONGLONG                m_audioTimestamp;
    std::thread             m_audioThread;
    MicMode                 m_micMode;
    std::vector<BYTE>       m_micAccum;
    size_t                  m_micAccumRead;
    bool                    m_micDataLogged;
    float                   m_micDiagPeak;
    std::uint64_t           m_micDiagFrames;
    std::thread             m_micThread;
    DWORD                   m_micStreamIndex;
    LONGLONG                m_micAudioTimestamp;
    std::atomic<float>      m_micMonitorGain;
    std::atomic<float>      m_micRecordGain;
    std::atomic<bool>       m_isRecording;
    std::atomic<bool>       m_captureEnabled { true };
    LONGLONG m_pauseStart = 0, m_pausedTicks = 0;
    std::mutex              m_mutex;

    // FFmpeg encoder state. Opaque void* so the FFmpeg headers stay out of
    // this header -- the real struct (RecorderFFmpeg) lives in
    // ScreenRecorder.cpp and is only allocated when HAS_FFMPEG is true.
    // nullptr when FFmpeg is unavailable or not recording.
    void* m_ffmpeg = nullptr;

    // Android MediaCodec encoder state (Phase D step 4). Opaque void* so
    // the NDK media headers stay out of this header -- the real struct
    // (RecorderMediaCodec) lives in android-screenrecorder.h and is only
    // allocated when HAS_MEDIACODEC is true (Android). nullptr when not
    // recording.
    void* m_mediacodec = nullptr;

    // Renderer capture resources (Linux/Android, per renderer).
    // Both renderers read frames back asynchronously: CaptureFrame only asks the graphics card for a copy, and a
    // later call hands the finished pixels to the encoder thread.
#if defined(__USE_OPENGL__)
    // Pixel pack buffers + fences (GL objects: created, used and deleted only inside CaptureFrame, on the GL thread).
    static constexpr uint32_t kGlCaptureSlots = 3;
    struct GlCaptureSlot
    {
        uint32_t buffer = 0;                                  // GL buffer name
        void*    fence = nullptr;                             // GLsync of the pending read-back
        uint32_t width = 0, height = 0;                       // size the buffer was made for
        LONGLONG timestamp = 0;                               // video time of the frame (100 ns units)
    };
    GlCaptureSlot     m_glCapture[kGlCaptureSlots];
    uint32_t          m_glCaptureNext = 0;
    uint32_t          m_glCapturePending = 0;
    std::atomic<bool> m_glCaptureReset{ true };               // set when a recording ends: stale slots are dropped by the next CaptureFrame
    void DrainGLCapture();
    void ResetGLCapture();
#endif
#if defined(__USE_VULKAN__)
    static constexpr uint32_t kVkCaptureSlots = 3;
    struct VkCaptureSlot
    {
        VkBuffer        buffer = VK_NULL_HANDLE;
        VkDeviceMemory  memory = VK_NULL_HANDLE;
        void*           mapped = nullptr;                     // mapped for the buffer's whole life
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence         fence = VK_NULL_HANDLE;               // signals when the copy is finished
        LONGLONG        timestamp = 0;
        bool            swapRedBlue = false;                  // RGBA swap chain: the encoders want BGRA
    };
    VkCaptureSlot   m_vkCapture[kVkCaptureSlots];
    uint32_t        m_vkCaptureNext = 0;
    uint32_t        m_vkCapturePending = 0;
    VkCommandPool   m_vkCapturePool = VK_NULL_HANDLE;         // the recorder's own pool (freed with the slots)
    uint32_t        m_vkCaptureWidth  = 0;
    uint32_t        m_vkCaptureHeight = 0;
    VkDevice        m_vkDevice         = VK_NULL_HANDLE;
    void DrainVulkanCapture(bool wait);                       // hand finished copies to the encoder (caller holds m_mutex)
    void CleanupVulkanCapture();
#endif

    // Encoder thread: colour conversion, scaling and encoding happen here, never on the render thread.  A bounded ring
    // of reused pixel buffers; when it is full the new frame is dropped (the video keeps its timing).
    static constexpr int kRecEncodeSlots = 4;
    struct RecEncodeFrame
    {
        std::vector<uint8_t> pixels;                          // tightly packed, top row first
        uint32_t width = 0, height = 0;
        LONGLONG timestamp = 0;
        bool swapRedBlue = false;
    };
    RecEncodeFrame          m_recFrame[kRecEncodeSlots];
    int                     m_recHead = 0;                    // oldest queued frame
    int                     m_recCount = 0;                   // queued frames (including the one being encoded)
    bool                    m_recQuit = false;
    std::mutex              m_recMutex;                       // guards head / count / quit only
    std::condition_variable m_recSignal;
    std::thread             m_recThread;
    // Caller holds m_mutex.  `wait` blocks for a free buffer instead of dropping (used while stopping).
    void QueueVideoFrame(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t rowPitch,
                         LONGLONG ts100ns, bool swapRedBlue, bool bottomRowFirst, bool wait);
    void RecEncodeLoop();
    void StopEncodeThread();                                  // encodes what is queued, then joins

    // Wall-clock recording clock (std::chrono replaces the Windows QPC
    // members, which do not exist on Linux). m_lastVideoTime throttles
    // CaptureFrame to the target FPS; m_recordingStart anchors timestamps.
    std::chrono::steady_clock::time_point m_recordingStart;
    std::chrono::steady_clock::time_point m_lastVideoTime;

    // Game-audio tap queue: the miniaudio tap (audio thread) appends mixed
    // music PCM (44100 Hz stereo s16) here; the render thread drains it
    // into the AAC encoder. Held by shared_ptr so a tap invocation already
    // in flight cannot dangle if the recorder is destroyed.
    struct AudioTapQueue { std::mutex mutex; std::vector<int16_t> pcm; };
    std::shared_ptr<AudioTapQueue> m_audioTapQueue;

    // FFmpeg helpers (ScreenRecorder.cpp, Linux/Android only). While frames
    // are queued only the encoder thread calls them; otherwise the caller
    // holds m_mutex after StopEncodeThread(). ts100ns is a timestamp in MF 100-ns units
    // relative to the recording start, matching the Windows path.
    void WriteVideoFrameFFmpeg(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t rowPitch, LONGLONG ts100ns);
    void WriteAudioFramesFFmpeg(bool flush = false);
    void CleanupFFmpegLocked();

#if defined(PLATFORM_ANDROID)
    // Android MediaCodec backend helpers (android-screenrecorder.cpp).
    // The caller must hold m_mutex. fpsVal is the validated frame rate
    // (StartRecording's shared setup runs before the dispatch).
    bool StartRecordingMediaCodecLocked(UINT32 fpsVal, const std::wstring& outputPath, bool captureAudio);
    void StopRecordingMediaCodecLocked();
    void WriteVideoFrameMediaCodec(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t rowPitch, LONGLONG ts100ns);
    void WriteAudioFramesMediaCodec(bool flush = false);
#endif
#endif
};

// Independent of the user's manual screen recording session.
extern ScreenRecorder gameplayRecorder;
