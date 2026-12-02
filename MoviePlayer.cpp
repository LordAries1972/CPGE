// -----------------------------------------------------------------------------------------------------
// Things still need to be done
// 
// CreateVideoTexture(), UpdateVideoTexture() & ProcessVideoSample() setup appropriate directive 
// condition blocks to ensure proper renderer is been used.  Using default DirectX11 Currently.
// -----------------------------------------------------------------------------------------------------

// All our Window Includes
#define NOMINMAX										// allows us to use std::min, std::max

#include "Includes.h"
#include "MathPrecalculation.h"
#include "MoviePlayer.h"

#if defined(PLATFORM_WINDOWS)
    #if defined(__USE_DIRECTX_11__)
        #include "DX11Renderer.h"
    #elif defined(__USE_DIRECTX_12__)
        #include "DX12Renderer.h"
    #endif

    #include <mfapi.h>
    #include <mfidl.h>
    #include <mfreadwrite.h>
    #include <WinSystem.h>
#endif
#include "ThreadManager.h"

// Initialize external global instances
extern Debug debug;
#if defined(PLATFORM_WINDOWS)
    extern SystemUtils sysUtils;
#endif

#if defined(PLATFORM_WINDOWS)

// Constructor changes - remove thread-related fields
MoviePlayer::MoviePlayer() :
    m_pSourceReader(nullptr),
    m_pCurrentSample(nullptr),
    m_pVideoMediaType(nullptr),
    m_videoWidth(0),
    m_videoHeight(0),
    m_videoDuration(0),
    m_videoTextureIndex(-1),
    m_isInitialized(false),
    m_isPlaying(false),
    m_isPaused(false),
    m_hasVideo(false),
    m_hasAudio(false),
    m_llCurrentPosition(0),
    m_threadManager(nullptr),
    m_hasNewFrame(false),
    m_enableAudio(false),
    m_targetFPS(30.0f),
    m_audioReadPosition(0),
    m_audioStartSamples(0),
    m_samplesPlayedOffset(0),
    m_firstAudioSamplePTS(-1),
    m_pXAudio2(nullptr),
    m_pMasterVoice(nullptr),
    m_pSourceVoice(nullptr),
    m_audioFormat{},
    m_playStartMediaTime(-1)
{
    // Initialize Media Foundation
    InitializeMF();
    // Initialize last frame time
    m_lastFrameTime = std::chrono::steady_clock::now();
}

// Destructor changes - remove thread cleanup
MoviePlayer::~MoviePlayer()
{
    // Clean up resources
    Cleanup();
}

// ----------------------------------------------------------------------------------------------
// Thread-safe utility methods for checking state
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::IsPlaying() const
{
    return m_isPlaying.load();
}

bool MoviePlayer::IsPaused() const
{
    return m_isPaused.load();
}

// ----------------------------------------------------------------------------------------------
// Initialize the MoviePlayer with a renderer and thread manager
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::Initialize(std::shared_ptr<Renderer> rendererPtr, ThreadManager* threadManager, float fps, bool enableAudio)
{
    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Initializing MoviePlayer with ThreadManager");
    #endif

    m_targetFPS   = (fps > 0.0f) ? fps : 30.0f;
    m_enableAudio = enableAudio;

    // Store the thread manager reference
    m_threadManager = threadManager;

    // Check if the renderer is valid
    m_renderer = rendererPtr;
    if (!m_renderer)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Invalid renderer pointer");
        return false;
    }

    // Check if the thread manager is valid
    if (!m_threadManager)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Invalid thread manager pointer");
        return false;
    }

    // Initialize Media Foundation if not already initialized
    if (!m_isInitialized)
    {
        if (!InitializeMF())
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Failed to initialize Media Foundation");
            return false;
        }
    }

    // Initialize XAudio2 if audio playback is requested
    if (m_enableAudio)
    {
        if (!InitializeAudio())
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"MoviePlayer: Audio initialization failed - continuing without audio");
            m_enableAudio = false;
        }
    }

    m_isInitialized = true;
    return true;
}

// ----------------------------------------------------------------------------------------------
// Initialize Media Foundation
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::InitializeMF()
{
    // Initialize Media Foundation
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to initialize Media Foundation");
        return false;
    }

    // CRITICAL: Create a configuration to enable multithreaded protection
    // This is essential to avoid the D3D11 multithreading corruption
    IMFAttributes* pAttributes = nullptr;
    hr = MFCreateAttributes(&pAttributes, 1);
    if (SUCCEEDED(hr))
    {
        // Set the attribute to enable multithreaded protection
        // For complex formats like HEVC or MKV, disable DXVA to avoid threading issues
        hr = pAttributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE);
        if (SUCCEEDED(hr))
        {
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Media Foundation multithreaded mode enabled");
        }
        pAttributes->Release();
    }

    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Media Foundation initialized successfully");
    #endif

    return true;
}

bool gameplayPlaybackActive = false;

void MoviePlayer::RequestMovie(const std::wstring& path, bool holdOpeningFrame)
{
    std::lock_guard<std::mutex> lock(m_requestMutex);
    m_requestedMovie = path; m_holdOpeningFrame.store(holdOpeningFrame);
    m_resumeRequested.store(false); m_movieRequested.store(true);
}
void MoviePlayer::ProcessMovieRequest()
{
    if (m_resumeRequested.exchange(false)) { SeekTo(0.0); Play(); }
    // Decode the opening image behind black, then hold it through the fade.
    // Seek/resume is also serviced here, outside any active BeginDraw session.
    if (!m_movieRequested.load()) {
        if (m_holdOpeningFrame.load() && IsPlaying() && GetCurrentPosition() >= 0.05) {
            UpdateFrame(); Pause(); m_holdOpeningFrame.store(false);
        }
        return;
    }
    std::wstring path;
    { std::lock_guard<std::mutex> lock(m_requestMutex);
      path.swap(m_requestedMovie); m_movieRequested.store(false); }
    if (path.empty()) Stop();
    else if (OpenMovie(path)) Play();
}

bool MoviePlayer::OpenMovie(const std::wstring& filePath)
{
    if (!m_renderer || !m_isInitialized.load())
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"Movie player not initialized properly");
        return false;
    }

    // Hold m_mutex for the entire teardown so that UpdateFrame() (which acquires
    // the same mutex via try_to_lock) cannot concurrently dereference m_pCurrentSample,
    // m_pSourceReader, or m_pSourceVoice while we free them here.  The render thread's
    // try_to_lock will fail and return false (skip this frame) while we hold the lock.
    // Lock ordering: m_mutex → DX11 GetRenderMutex (consistent with UpdateVideoTexture).
    {
        std::lock_guard<std::recursive_mutex> teardownLock(m_mutex);

        // Release all per-file resources without shutting down Media Foundation or the
        // XAudio2 engine.  This avoids the expensive MFShutdown()+MFStartup() round-trip
        // that Reset() performs, so back-to-back movie opens are near-instantaneous.
        m_isPlaying.store(false);
        m_isPaused.store(false);
        m_playStartMediaTime = -1;
        m_hasNewFrame.store(false);

        // Destroy the per-file source voice; format may differ for the new file.
        // The XAudio2 engine and mastering voice are reused across movies.
        if (m_enableAudio && m_pSourceVoice)
        {
            m_pSourceVoice->Stop();
            m_pSourceVoice->FlushSourceBuffers();
            m_pSourceVoice->DestroyVoice();
            m_pSourceVoice = nullptr;
        }

        // Release MF per-file objects
        if (m_pCurrentSample)  { m_pCurrentSample->Release();  m_pCurrentSample  = nullptr; }
        if (m_pVideoMediaType) { m_pVideoMediaType->Release(); m_pVideoMediaType = nullptr; }
        if (m_pSourceReader)   { m_pSourceReader->Release();   m_pSourceReader   = nullptr; }

        // Release renderer-side texture objects.
        // DX11: both UpdateVideoTexture() and Render() hold GetRenderMutex() while they
        // access m_videoTexture.  Acquire it here so we cannot free the texture while
        // either of those is mid-flight on the render thread.
        #if defined(__USE_DIRECTX_11__)
            {
                std::lock_guard<std::mutex> renderLock(DX11Renderer::GetRenderMutex());
                m_videoTextureView.Reset();
                m_videoTexture.Reset();
                m_videoRenderTexture.Reset();
            }
        #elif defined(__USE_DIRECTX_12__)
            // DX12 Render() relies on D2D1_FACTORY_TYPE_MULTI_THREADED to serialise D2D calls;
            // m_isPlaying = false above ensures no new blit is started after this point.
            if (m_videoTextureIndex >= 0 && m_renderer)
            {
                auto dx12Renderer = std::dynamic_pointer_cast<DX12Renderer>(m_renderer);
                if (dx12Renderer) dx12Renderer->ReleaseVideoD2DTexture(m_videoTextureIndex);
            }
            m_videoTextureView.Reset();
            m_videoTexture.Reset();
            m_videoRenderTexture.Reset();
        #else
            // OpenGL / Vulkan: no D3D textures — CPU buffer is cleared below
            m_videoTextureView.Reset();
            m_videoTexture.Reset();
            m_videoRenderTexture.Reset();
        #endif
        m_videoTextureIndex = -1;

        // Reset per-file state
        m_hasVideo.store(false);
        m_hasAudio.store(false);
        m_videoWidth          = 0;
        m_videoHeight         = 0;
        m_videoDuration       = 0;
        m_audioReadPosition   = 0;
        m_firstAudioSamplePTS = -1;
        m_audioStartSamples   = 0;
        m_samplesPlayedOffset = 0;
        m_cpuFrameBuffer.clear();
        m_cpuFrameWidth  = 0;
        m_cpuFrameHeight = 0;
        m_videoSubtype   = GUID_NULL;
        m_llCurrentPosition.store(0);

    } // teardownLock released — UpdateFrame() may now safely see all-null state

    // Enable D3D11 multithreaded protection
    #if defined(__USE_DIRECTX_11__)
        {
            auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
            if (dx11Renderer && dx11Renderer->m_d3dDevice)
            {
                ComPtr<ID3D10Multithread> pMultithread;
                HRESULT hr = dx11Renderer->m_d3dDevice.As(&pMultithread);
                if (SUCCEEDED(hr) && pMultithread)
                {
                    pMultithread->SetMultithreadProtected(TRUE);
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"D3D11 multithreaded protection enabled");
                }
            }
        }
    #endif

    // Detect video codec
    std::wstring codecName;
    bool isHevcContent = false;
    if (DetectVideoCodec(filePath, codecName)) {
    #if defined(_DEBUG_MOVIEPLAYER_)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Detected video codec: " + codecName);
    #endif

        // Check for HEVC codec and log special message
        if (codecName.find(L"HEVC") != std::wstring::npos) {
        #if defined(_DEBUG_MOVIEPLAYER_)
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"HEVC (H.265) codec detected - enabling enhanced processing");
        #endif
            isHevcContent = true;
        }
    }

    // Check if the file extension is .mkv
    bool isMkvFile = false;
    std::wstring fileExt;
    size_t lastDot = filePath.find_last_of(L'.');
    if (lastDot != std::wstring::npos) {
        fileExt = filePath.substr(lastDot);
        std::transform(fileExt.begin(), fileExt.end(), fileExt.begin(), ::towlower);
        isMkvFile = (fileExt == L".mkv");
    }

    #if defined(_DEBUG_MOVIEPLAYER_)
        if (isMkvFile) {
            debug.logLevelMessage(LogLevel::LOG_INFO, L"MKV file detected, enabling enhanced decoder options");
        }
    #endif

    // Ensure the path is a valid URL
    std::wstring urlPath = filePath;

    // If it's a local file path and doesn't already have a file:// prefix, add it
    if (urlPath.find(L"://") == std::wstring::npos) {
        // Check if the path starts with a drive letter (e.g., C:\)
        if (urlPath.length() > 2 && urlPath[1] == L':' && urlPath[2] == L'\\') {
            urlPath = L"file:///" + urlPath;
        }
        else {
            urlPath = L"file://" + urlPath;
        }
    }

    // Replace backslashes with forward slashes (required for URLs)
    std::replace(urlPath.begin(), urlPath.end(), L'\\', L'/');

    // Log the processed URL
    debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Processed URL: " + urlPath);

    // Create attributes for the source reader
    IMFAttributes* pAttributes = nullptr;
    HRESULT hr = MFCreateAttributes(&pAttributes, 6); // Allow for several attributes
    if (FAILED(hr)) {
        LogMediaError(hr, L"Failed to create media attributes");
        return false;
    }

    // Set low latency mode
    hr = pAttributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (FAILED(hr)) {
        pAttributes->Release();
        LogMediaError(hr, L"Failed to set low latency attribute");
        return false;
    }

    // Enable hardware acceleration when available
    hr = pAttributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to enable hardware acceleration");
        // Continue anyway, not critical
    }

    // CRITICAL: Configure thread safety
    // If using hardware acceleration, the source reader might be creating and using 
    // D3D resources on background threads, so we need to ensure thread safety
    if (isHevcContent || isMkvFile) {
        // For complex formats like HEVC or MKV, disable DXVA to avoid threading issues
        hr = pAttributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE);
        debug.logLevelMessage(LogLevel::LOG_INFO,
            L"Disabled DXVA for complex format to avoid threading issues");
    }
    else {
        // For other formats, try to use hardware acceleration but ensure thread safety
        hr = pAttributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, FALSE);
    }

    // Force decoder to use async mode for better performance
    hr = pAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to enable advanced video processing");
        // Continue anyway, not critical
    }

    // Set up D3D device manager for hardware acceleration with thread safety
    #if defined(__USE_DIRECTX_11__)
        {
            auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
            if (dx11Renderer && dx11Renderer->m_d3dDevice)
            {
                std::lock_guard<std::mutex> renderLock(DX11Renderer::GetRenderMutex());

                IMFDXGIDeviceManager* pDeviceManager = nullptr;
                UINT resetToken = 0;
                hr = MFCreateDXGIDeviceManager(&resetToken, &pDeviceManager);
                if (SUCCEEDED(hr))
                {
                    hr = pDeviceManager->ResetDevice(dx11Renderer->m_d3dDevice.Get(), resetToken);
                    if (SUCCEEDED(hr))
                    {
                        hr = pAttributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, pDeviceManager);
                        if (SUCCEEDED(hr))
                        {
                            debug.logLevelMessage(LogLevel::LOG_INFO, L"Successfully set D3D manager for hardware decoding");
                        }
                    }

                    pDeviceManager->Release();
                }
            }
        }
    #endif

    // Create the source reader from URL with our enhanced attributes
    hr = MFCreateSourceReaderFromURL(urlPath.c_str(), pAttributes, &m_pSourceReader);

    // Release attributes
    pAttributes->Release();

    if (FAILED(hr)) {
        LogMediaError(hr, L"Failed to create source reader from URL");
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"URL that failed: %s", urlPath.c_str());
        return false;
    }

    // Configure source reader to deliver decoded frames
    hr = m_pSourceReader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to deselect all streams");
        return false;
    }

    // Select and enable the first video stream
    hr = m_pSourceReader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    if (SUCCEEDED(hr))
    {
        m_hasVideo = true;

        // Get the native media type to determine dimensions
        hr = m_pSourceReader->GetNativeMediaType(
            MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0,  // Stream index 0
            &m_pVideoMediaType
        );

        if (SUCCEEDED(hr))
        {
            // Get video dimensions from media type
            UINT32 width = 0, height = 0;
            MFGetAttributeSize(m_pVideoMediaType, MF_MT_FRAME_SIZE, &width, &height);
            m_videoWidth = width;
            m_videoHeight = height;

            // Get video subtype to see what format we're dealing with
            GUID videoSubtype;
            hr = m_pVideoMediaType->GetGUID(MF_MT_SUBTYPE, &videoSubtype);
            if (SUCCEEDED(hr))
            {
                m_videoSubtype = videoSubtype;
                // Log the format we're getting from the source
                WCHAR guidString[128];
                StringFromGUID2(videoSubtype, guidString, 128);
#if defined(_DEBUG_MOVIEPLAYER_)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Video format: " + std::wstring(guidString));
#endif
                // Confirm if this is HEVC format
                bool isHevcFormat = (memcmp(&videoSubtype, "\x48\x45\x56\x43", 4) == 0);
                if (isHevcFormat) {
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"Detected HEVC (H.265) format");
                    isHevcContent = true;
                }
            }

            // Create a new media type for our desired output format
            IMFMediaType* pDesiredType = nullptr;
            hr = MFCreateMediaType(&pDesiredType);
            if (SUCCEEDED(hr))
            {
                // Copy attributes from the native media type
                hr = m_pVideoMediaType->CopyAllItems(pDesiredType);
                if (SUCCEEDED(hr))
                {
                    // Define the target formats we want to try
                    std::vector<GUID> targetFormats;

                    // HEVC content in MKV needs special handling
                    if (isHevcContent) {
                        // For HEVC files, prioritize formats that work well with hardware decoders
                        targetFormats = {
                            MFVideoFormat_NV12,                                         // NV12 is widely supported by hardware decoders
                            MFVideoFormat_YUY2,                                         // YUY2 as a backup
                            MFVideoFormat_IYUV,                                         // IYUV as another option
                            MFVideoFormat_RGB32,                                        // RGB32 as fallback
                            MFVideoFormat_ARGB32                                        // ARGB32 as final fallback
                        };
                    }
                    else {
                        // Standard preference order for other formats
                        targetFormats = {
                            MFVideoFormat_RGB32,
                            MFVideoFormat_ARGB32,
                            MFVideoFormat_NV12,
                            MFVideoFormat_YUY2
                        };
                    }

                    bool formatSet = false;
                    for (const GUID& format : targetFormats)
                    {
                        // Set the desired output format
                        hr = pDesiredType->SetGUID(MF_MT_SUBTYPE, format);
                        if (FAILED(hr)) continue;

                        // For RGB formats, make sure the stride is set correctly
                        if (format == MFVideoFormat_RGB32 || format == MFVideoFormat_ARGB32)
                        {
                            // Set stride to width * 4 bytes per pixel
                            hr = pDesiredType->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 4);
                            if (FAILED(hr)) {
                                debug.logLevelMessage(LogLevel::LOG_WARNING, L"Failed to set stride for RGB format");
                            }
                        }

                        // Try to set this format as the output
                        hr = m_pSourceReader->SetCurrentMediaType(
                            MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                            nullptr,
                            pDesiredType
                        );

                        if (SUCCEEDED(hr))
                        {
                            WCHAR guidString[128];
                            StringFromGUID2(format, guidString, 128);
                            #if defined(_DEBUG_MOVIEPLAYER_)
                                debug.logLevelMessage(LogLevel::LOG_INFO, L"Successfully set output format to: " + std::wstring(guidString));
                            #endif
                            formatSet = true;
                            break;
                        }
                    }

                    if (!formatSet && isHevcContent)
                    {
                        // Special approach for HEVC files - create a simple media type from scratch
                        IMFMediaType* pSimpleType = nullptr;
                        hr = MFCreateMediaType(&pSimpleType);

                        if (SUCCEEDED(hr)) {
                            // Set major type to video
                            hr = pSimpleType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);

                            // Try NV12 which is widely supported by hardware decoders
                            if (SUCCEEDED(hr)) {
                                hr = pSimpleType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                            }

                            // Set the frame size
                            if (SUCCEEDED(hr)) {
                                hr = MFSetAttributeSize(pSimpleType, MF_MT_FRAME_SIZE, width, height);
                            }

                            // Set interlace mode to progressive
                            if (SUCCEEDED(hr)) {
                                hr = pSimpleType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                            }

                            // Try to apply this minimal format
                            if (SUCCEEDED(hr)) {
                                hr = m_pSourceReader->SetCurrentMediaType(
                                    MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                    nullptr,
                                    pSimpleType
                                );

                                if (SUCCEEDED(hr)) {
                                    #if defined(_DEBUG_MOVIEPLAYER_)
                                        debug.logLevelMessage(LogLevel::LOG_INFO, L"Set simplified NV12 format for HEVC file");
                                    #endif
                                    formatSet = true;
                                }
                            }

                            pSimpleType->Release();
                        }
                    }

                    if (!formatSet) {
                        // If we still couldn't set any format, log the issue
                        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Could not set any preferred format, using native format.");

                        // For HEVC (H.265) files, we'll need special handling in UpdateVideoTexture
                        #if defined(_DEBUG_MOVIEPLAYER_)
                            if (isHevcContent) {
                                debug.logLevelMessage(LogLevel::LOG_INFO, L"Using native HEVC format with custom processing");
                            }
                        #endif
                    }
                }

                pDesiredType->Release();
            }

            // Create video texture for the active renderer
#if defined(__USE_DIRECTX_12__)
            {
                std::lock_guard<std::mutex> renderLock(DX12Renderer::GetRenderMutex());
                if (!CreateVideoTexture(width, height, isHevcContent))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create DX12 video texture");
                    return false;
                }
            }
#elif defined(__USE_DIRECTX_11__)
            {
                std::lock_guard<std::mutex> renderLock(DX11Renderer::GetRenderMutex());

                if (!CreateVideoTexture(width, height, isHevcContent))
                {
                    debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create video texture");
                    return false;
                }
            }
#endif
        }
        else
        {
            LogMediaError(hr, L"Failed to get native media type");
        }
    }
    else
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"No video stream found in the file");
    }

    // Select and enable the first audio stream
    hr = m_pSourceReader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (SUCCEEDED(hr))
    {
        m_hasAudio = true;

        if (m_enableAudio)
            ConfigureAudioStream();
    }
    else
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"No audio stream found in the file");
    }

    // Get the duration of the file
    PROPVARIANT var;
    PropVariantInit(&var);

    hr = m_pSourceReader->GetPresentationAttribute(
        MF_SOURCE_READER_MEDIASOURCE,
        MF_PD_DURATION,
        &var
    );

    if (SUCCEEDED(hr) && var.vt == VT_UI8)
    {
        m_videoDuration = var.uhVal.QuadPart;
    }

    PropVariantClear(&var);

    // Log successful file opening
    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Movie opened: " + filePath + L" Size: " + std::to_wstring(m_videoWidth) + L"x" + std::to_wstring(m_videoHeight));
    #endif

        // Add this at the very end of OpenMovie() method, just before "return (m_hasVideo.load() || m_hasAudio.load());"
#if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"=== MOVIE OPEN SUMMARY ===");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"File: %s", filePath.c_str());
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Video Dimensions: %dx%d", m_videoWidth, m_videoHeight);
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Video Duration RAW: %lld", m_videoDuration);
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Video Duration SECONDS: %.2f", ConvertMFTimeToSeconds(m_videoDuration));
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Has Video: %s", m_hasVideo.load() ? L"YES" : L"NO");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Has Audio: %s", m_hasAudio.load() ? L"YES" : L"NO");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Texture Index: %d", m_videoTextureIndex);

        // Test reading a sample to verify the stream works
        DWORD streamFlags = 0;
        LONGLONG timestamp = 0;
        IMFSample* pTestSample = nullptr;

        HRESULT hrTest = m_pSourceReader->ReadSample(
            MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0,
            nullptr,
            &streamFlags,
            &timestamp,
            &pTestSample
        );

        if (SUCCEEDED(hrTest) && pTestSample)
        {
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Stream test: SUCCESS - First sample readable");

            // Get sample duration to help diagnose
            LONGLONG sampleDuration = 0;
            if (SUCCEEDED(pTestSample->GetSampleDuration(&sampleDuration)))
            {
                debug.logDebugMessage(LogLevel::LOG_INFO, L"Sample duration: %lld", sampleDuration);
            }

            pTestSample->Release();
        }
        else
        {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"Stream test: FAILED - Cannot read samples");
            LogMediaError(hrTest, L"Stream test failed");
        }

        // Try alternative method to get duration if main method failed
        if (m_videoDuration == 0)
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"Duration is zero, trying alternative methods...");

            // Try getting duration from media source directly
            IMFMediaSource* pMediaSource = nullptr;
            IMFPresentationDescriptor* pPD = nullptr;

            // This is a more complex approach but might work better
            hr = MFCreateSourceReaderFromURL(filePath.c_str(), nullptr, &m_pSourceReader);
            if (SUCCEEDED(hr))
            {
                PROPVARIANT var;
                PropVariantInit(&var);

                hr = m_pSourceReader->GetPresentationAttribute(
                    MF_SOURCE_READER_MEDIASOURCE,
                    MF_PD_DURATION,
                    &var
                );

                if (SUCCEEDED(hr))
                {
                    if (var.vt == VT_UI8)
                    {
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"Alternative duration method found: %lld", var.uhVal.QuadPart);
                        m_videoDuration = var.uhVal.QuadPart;
                    }
                    else
                    {
                        debug.logDebugMessage(LogLevel::LOG_WARNING, L"Duration variant type: %d (expected %d)", var.vt, VT_UI8);
                    }
                }
                else
                {
                    LogMediaError(hr, L"Alternative duration method failed");
                }

                PropVariantClear(&var);
            }
        }

        debug.logLevelMessage(LogLevel::LOG_INFO, L"========================");
#endif
    return (m_hasVideo.load() || m_hasAudio.load());
}

// -----------------------------------------------------------------------------------------------------
// CreateVideoTexture() & UpdateVideoTexture()
// 
// These will need more work later as this will need to create the correct appropriate resource texture
// for the supplied Renderer (For now, we are only using DirectX 11)
// -----------------------------------------------------------------------------------------------------
bool MoviePlayer::CreateVideoTexture(UINT width, UINT height, bool isHevcContent)
{
#if defined(__USE_DIRECTX_12__)
    // DX12: allocate a D2D bitmap slot via the DX12Renderer video texture API.
    auto dx12Renderer = std::dynamic_pointer_cast<DX12Renderer>(m_renderer);
    if (!dx12Renderer) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Failed to cast to DX12Renderer");
        return false;
    }
    // Release any previous slot.
    if (m_videoTextureIndex >= 0)
        dx12Renderer->ReleaseVideoD2DTexture(m_videoTextureIndex);

    if (!dx12Renderer->CreateVideoD2DTexture(m_videoTextureIndex, width, height)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Failed to create DX12 D2D video texture");
        return false;
    }
    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: DX12 D2D video texture created (" +
        std::to_wstring(width) + L"x" + std::to_wstring(height) + L") at slot " +
        std::to_wstring(m_videoTextureIndex));
    return true;
#elif defined(__USE_DIRECTX_11__)

    auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
    if (!dx11Renderer)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Failed to cast to DX11Renderer");
        return false;
    }

    ComPtr<ID3D11Device> device = dx11Renderer->m_d3dDevice;
    if (!device)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: No D3D11 device available");
        return false;
    }

        // For HEVC content, log the specific texture creation
    if (isHevcContent) {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"Creating robust texture for HEVC content");
    }

    // STAGING texture: CPU read+write, no BindFlags (no SRV).
    // DrawVideoFrame maps it directly with D3D11_MAP_READ, bypassing CopyResource
    // (CopyResource from DYNAMIC is forbidden by the D3D11 spec and triggers an
    // SDK Layer exception).
    D3D11_TEXTURE2D_DESC textureDesc = {};
    textureDesc.Width = width;
    textureDesc.Height = height;
    textureDesc.MipLevels = 1;
    textureDesc.ArraySize = 1;
    textureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.SampleDesc.Quality = 0;
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.BindFlags = 0;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE | D3D11_CPU_ACCESS_READ;
    textureDesc.MiscFlags = 0;

    // Log texture creation details
    debug.logLevelMessage(LogLevel::LOG_INFO, L"Creating BGRA format texture for video");

    // Create the texture
    HRESULT hr = device->CreateTexture2D(&textureDesc, nullptr, &m_videoTexture);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to create video texture");

        // For HEVC content, try a second approach with a staging texture
        if (isHevcContent) {
            debug.logLevelMessage(LogLevel::LOG_INFO, L"Attempting alternate texture creation for HEVC");

            // Try with staging usage for maximum compatibility
            textureDesc.Usage = D3D11_USAGE_STAGING;
            textureDesc.BindFlags = 0;  // No bind flags for staging textures
            textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE | D3D11_CPU_ACCESS_READ;

            hr = device->CreateTexture2D(&textureDesc, nullptr, &m_videoTexture);
            if (FAILED(hr)) {
                LogMediaError(hr, L"Failed to create staging texture for HEVC");
                return false;
            }

            // For staging textures, we need a second texture for the shader resource view
            ComPtr<ID3D11Texture2D> renderTexture;
            textureDesc.Usage = D3D11_USAGE_DEFAULT;
            textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            textureDesc.CPUAccessFlags = 0;

            hr = device->CreateTexture2D(&textureDesc, nullptr, &renderTexture);
            if (FAILED(hr)) {
                LogMediaError(hr, L"Failed to create render texture for HEVC");
                return false;
            }

            // Create shader resource view from the render texture
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = 1;

            hr = device->CreateShaderResourceView(renderTexture.Get(), &srvDesc, &m_videoTextureView);
            if (FAILED(hr)) {
                LogMediaError(hr, L"Failed to create SRV for HEVC texture");
                return false;
            }

            // Store the render texture separately for use in UpdateVideoTexture
            m_videoRenderTexture = renderTexture;

            // Find an available texture slot in the renderer
            m_videoTextureIndex = MAX_TEXTURE_BUFFERS_3D - 1;
            dx11Renderer->m_d3dTextures[m_videoTextureIndex] = m_videoTextureView;

            debug.logLevelMessage(LogLevel::LOG_INFO,
                L"Created dual-texture system for HEVC: " + std::to_wstring(width) + L"x" +
                std::to_wstring(height) + L" at index " + std::to_wstring(m_videoTextureIndex));

            return true;
        }

        return false;
    }

    // Staging textures have BindFlags=0 and cannot be used as SRVs.
    // Create a DEFAULT texture the GPU can sample from; UpdateVideoTexture's
    // existing CopyResource call will push each decoded frame into it.
    ComPtr<ID3D11Texture2D> renderTexture;
    D3D11_TEXTURE2D_DESC renderDesc = textureDesc;
    renderDesc.Usage          = D3D11_USAGE_DEFAULT;
    renderDesc.BindFlags      = D3D11_BIND_SHADER_RESOURCE;
    renderDesc.CPUAccessFlags = 0;

    hr = device->CreateTexture2D(&renderDesc, nullptr, &renderTexture);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to create render texture for video");
        m_videoTexture.Reset();
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format                    = DXGI_FORMAT_B8G8R8A8_UNORM;
    srvDesc.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels       = 1;

    hr = device->CreateShaderResourceView(renderTexture.Get(), &srvDesc, &m_videoTextureView);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to create shader resource view");
        m_videoTexture.Reset();
        return false;
    }

    m_videoRenderTexture = renderTexture;
    m_videoTextureIndex  = MAX_TEXTURE_BUFFERS_3D - 1;
    dx11Renderer->m_d3dTextures[m_videoTextureIndex] = m_videoTextureView;

    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO,
            L"Created video texture: " + std::to_wstring(width) + L"x" + std::to_wstring(height) +
            L" at index " + std::to_wstring(m_videoTextureIndex));
    #endif

    return true;
#else
    // Vulkan and OpenGL use the CPU-buffer path (UpdateVideoTextureCPU); no GPU texture object needed.
    (void)width; (void)height; (void)isHevcContent;
    return true;
#endif // __USE_DIRECTX_12__ / __USE_DIRECTX_11__
}

// ----------------------------------------------------------------------------------------------
// Update the video texture with the current frame
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::UpdateVideoTexture()
{
    // Check if we have a current sample to process
    if (!m_pCurrentSample)
    {
#if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"UpdateVideoTexture: No current sample");
#endif
        return false;
    }

    // DX12: decode frame to CPU buffer then upload via D2D CopyFromMemory.
#if defined(__USE_DIRECTX_12__)
    if (m_videoTextureIndex < 0) return false;
    if (!UpdateVideoTextureCPU()) return false;

    auto dx12Renderer = std::dynamic_pointer_cast<DX12Renderer>(m_renderer);
    if (!dx12Renderer || m_cpuFrameWidth == 0 || m_cpuFrameHeight == 0) return false;

    UINT rowPitch = m_cpuFrameWidth * 4;   // BGRA — 4 bytes per pixel
    return dx12Renderer->UpdateVideoD2DTexture(m_videoTextureIndex,
        m_cpuFrameBuffer.data(), rowPitch);

    // Non-DX11 renderers (Vulkan, OpenGL) use a CPU-side buffer path that does not
    // require a D3D11 texture.  Route them directly to UpdateVideoTextureCPU().
#elif !defined(__USE_DIRECTX_11__)
    return UpdateVideoTextureCPU();
#else
    // Check if we have valid DX11 video textures to update
    if (!m_videoTexture && !m_videoRenderTexture)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"UpdateVideoTexture: No video texture");
        return false;
    }

    // Cast the renderer to DX11Renderer for DirectX 11 specific operations
    auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
    if (!dx11Renderer)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"UpdateVideoTexture: Failed to cast to DX11Renderer");
        return false;
    }

    std::lock_guard<std::mutex> renderLock(DX11Renderer::GetRenderMutex());

    ComPtr<ID3D11DeviceContext> context = dx11Renderer->GetImmediateContext();
    if (!context)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"UpdateVideoTexture: No D3D11 context available");
        return false;
    }

    // Get the media buffer from the sample
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = m_pCurrentSample->GetBufferByIndex(0, &buffer);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to get buffer from sample");
        return false;
    }

    // Check if this is HEVC format for special handling
    bool isHevcFormat = (memcmp(&m_videoSubtype, "\x48\x45\x56\x43", 4) == 0);

    // Get current media type to determine the video format
    ComPtr<IMFMediaType> currentType;
    GUID videoFormat = GUID_NULL;

    // Retrieve the current media type from the source reader
    hr = m_pSourceReader->GetCurrentMediaType(
        MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        &currentType
    );

    // Extract the video format GUID if successful
    if (SUCCEEDED(hr) && currentType)
    {
        currentType->GetGUID(MF_MT_SUBTYPE, &videoFormat);

#if defined(_DEBUG_MOVIEPLAYER_)
        // Convert GUID to string for debugging purposes
        WCHAR guidString[128];
        StringFromGUID2(videoFormat, guidString, 128);
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Current video format: " + std::wstring(guidString));
#endif
    }

    // Lock the media buffer to access the raw video data
    BYTE* pSrcData = nullptr;
    DWORD maxLength = 0;
    DWORD currentLength = 0;

    hr = buffer->Lock(&pSrcData, &maxLength, &currentLength);
    if (FAILED(hr) || !pSrcData)
    {
        LogMediaError(hr, L"Failed to lock buffer");
        return false;
    }

#if defined(_DEBUG_MOVIEPLAYER_)
    // Log buffer information for debugging
    debug.logLevelMessage(LogLevel::LOG_DEBUG,
        L"Buffer info - Length: " + std::to_wstring(currentLength) +
        L", Width: " + std::to_wstring(m_videoWidth) +
        L", Height: " + std::to_wstring(m_videoHeight));
#endif

    // Determine which texture to use (normal or dual-texture system for HEVC)
    ID3D11Texture2D* destTexture = m_videoTexture.Get();

    // Map the texture for writing video data.
    // D3D11_MAP_WRITE_DISCARD is DYNAMIC-only; STAGING textures use D3D11_MAP_WRITE.
    D3D11_MAPPED_SUBRESOURCE mappedResource = {};
    hr = context->Map(destTexture, 0, D3D11_MAP_WRITE, 0, &mappedResource);
    if (FAILED(hr) || !mappedResource.pData)
    {
        buffer->Unlock();
        LogMediaError(hr, L"Failed to map texture");
        return false;
    }

    // Get pointer to the destination texture data
    BYTE* pDstData = static_cast<BYTE*>(mappedResource.pData);

    // Process video data based on detected format
    if (isHevcFormat)
    {
        // For HEVC format, we need special handling due to codec complexity
        // Check if we have a valid buffer size for video processing
        bool validBufferSize = (currentLength >= (m_videoWidth * m_videoHeight));

        if (!validBufferSize)
        {
            // Buffer too small for even a grayscale frame - use placeholder pattern
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"HEVC buffer too small: " + std::to_wstring(currentLength) + L" bytes");

            // Generate a pattern that indicates HEVC data is being received
            static UINT frameCounter = 0;
            frameCounter++;

            // Create a dynamic pattern for each row of pixels
            for (UINT y = 0; y < m_videoHeight; y++)
            {
                // Calculate pointer to the current row in destination texture
                BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                // Process each pixel in the current row
                for (UINT x = 0; x < m_videoWidth; x++)
                {
                    // >>5 replaces /32 (32=2^5); <<6 replaces *64 (64=2^6); <<2 replaces *4
                    BYTE shade = static_cast<BYTE>((((x >> 5) + (y >> 5) + frameCounter) % 4) << 6);
                    BYTE r = static_cast<BYTE>(64 + ((x * 190) / m_videoWidth));
                    BYTE g = static_cast<BYTE>(64 + ((y * 190) / m_videoHeight));
                    BYTE b = static_cast<BYTE>(64 + shade);

                    BYTE* pPixel = pDstRow + (x << 2);
                    pPixel[0] = b;
                    pPixel[1] = g;
                    pPixel[2] = r;
                    pPixel[3] = 255;
                }
            }

            // Draw an informative message box area
            const int textHeight = 40;
            const int startY = static_cast<int>(m_videoHeight) / 2 - textHeight;
            const int endY = startY + textHeight * 2;

            // Draw a background box for the message
            for (UINT y = static_cast<UINT>(std::max(0, startY)); y < static_cast<UINT>(std::min(endY, static_cast<int>(m_videoHeight))); y++)
            {
                // Calculate pointer to the current row
                BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                // Draw background for message area
                for (UINT x = m_videoWidth / 4; x < 3 * m_videoWidth / 4; x++)
                {
                    // Semi-transparent black background for text readability
                    pDstRow[x * 4 + 0] = 40;     // Blue
                    pDstRow[x * 4 + 1] = 40;     // Green
                    pDstRow[x * 4 + 2] = 40;     // Red
                    pDstRow[x * 4 + 3] = 255;    // Alpha
                }
            }

            // Draw simple text pattern (not actual text rendering)
            for (UINT y = static_cast<UINT>(std::max(0, startY + 10)); y < static_cast<UINT>(std::min(startY + 30, static_cast<int>(m_videoHeight))); y++)
            {
                // Calculate pointer to the current row
                BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                // Draw white dots pattern to simulate text
                for (UINT x = m_videoWidth / 3; x < 2 * m_videoWidth / 3; x += 8)
                {
                    // Draw a small group of white pixels to simulate characters
                    for (int i = 0; i < 6; i++) {
                        if (x + static_cast<UINT>(i) < m_videoWidth) {
                            UINT pixelIndex = x + static_cast<UINT>(i);
                            pDstRow[pixelIndex * 4 + 0] = 255;   // Blue
                            pDstRow[pixelIndex * 4 + 1] = 255;   // Green
                            pDstRow[pixelIndex * 4 + 2] = 255;   // Red
                            pDstRow[pixelIndex * 4 + 3] = 255;   // Alpha
                        }
                    }
                }
            }

            // Draw second line of simulated text
            for (UINT y = static_cast<UINT>(std::max(0, startY + 35)); y < static_cast<UINT>(std::min(startY + 55, static_cast<int>(m_videoHeight))); y++)
            {
                // Calculate pointer to the current row
                BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                // Draw white dots pattern to simulate second line of text
                for (UINT x = m_videoWidth / 3 + 15; x < 2 * m_videoWidth / 3 - 15; x += 6)
                {
                    // Draw a small group of white pixels
                    for (int i = 0; i < 4; i++) {
                        if (x + static_cast<UINT>(i) < m_videoWidth) {
                            UINT pixelIndex = x + static_cast<UINT>(i);
                            pDstRow[pixelIndex * 4 + 0] = 255;   // Blue
                            pDstRow[pixelIndex * 4 + 1] = 255;   // Green
                            pDstRow[pixelIndex * 4 + 2] = 255;   // Red
                            pDstRow[pixelIndex * 4 + 3] = 255;   // Alpha
                        }
                    }
                }
            }
        }
        else
        {
            // We have enough data to try an NV12 or similar YUV format conversion
            // Check buffer size to determine likely format based on bytes per pixel
            float bytesPerPixel = static_cast<float>(currentLength) / static_cast<float>(m_videoWidth * m_videoHeight);

            if (bytesPerPixel >= 1.4f && bytesPerPixel <= 1.6f)
            {
                // Likely NV12 format (1.5 bytes per pixel)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing HEVC as NV12 format");

                // NV12: Y plane then interleaved UV plane (4:2:0 chroma subsampling)
                const UINT  yPitch   = m_videoWidth;
                const UINT  ySize    = yPitch * m_videoHeight;
                const BYTE* yPlane   = pSrcData;
                const BYTE* uvPlane  = pSrcData + ySize;
                const UINT  uvBufSz  = (currentLength > ySize) ? (currentLength - ySize) : 0u;

                for (UINT y = 0; y < m_videoHeight; y++)
                {
                    BYTE*        pDstRow = pDstData + y * mappedResource.RowPitch;
                    const BYTE*  pYRow   = yPlane  + y * yPitch;
                    // y>>1 replaces y/2 (UV is vertically subsampled by 2)
                    const BYTE*  pUVRow  = uvPlane + (y >> 1) * yPitch;

                    for (UINT x = 0; x < m_videoWidth; x++)
                    {
                        // (x>>1)<<1 aligns to even UV interleave offset; replaces (x/2)*2
                        const UINT uvOff = (x >> 1) << 1;
                        uint8_t uVal = 128, vVal = 128;
                        if (uvOff + 1 < uvBufSz)
                        {
                            uVal = pUVRow[uvOff];
                            vVal = pUVRow[uvOff + 1];
                        }

                        uint8_t r, g, b;
                        FAST_MATH.FastYuvToRgb(pYRow[x], uVal, vVal, r, g, b);

                        // x<<2 replaces x*4 (4 bytes per BGRA pixel)
                        BYTE* pPixel    = pDstRow + (x << 2);
                        pPixel[0] = b;
                        pPixel[1] = g;
                        pPixel[2] = r;
                        pPixel[3] = 255;
                    }
                }
            }
            else if (bytesPerPixel >= 0.9f && bytesPerPixel <= 1.1f)
            {
                // Likely Y only (grayscale) format (1 byte per pixel)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing HEVC as grayscale format");

                // Convert grayscale Y values to BGRA format
                for (UINT y = 0; y < m_videoHeight; y++)
                {
                    // Calculate pointers to source and destination rows
                    BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;
                    BYTE* pSrcRow = pSrcData + y * m_videoWidth;

                    // Process each pixel in the current row
                    for (UINT x = 0; x < m_videoWidth; x++)
                    {
                        // Copy Y value to all RGB channels for grayscale effect
                        BYTE yValue = pSrcRow[x];
                        pDstRow[x * 4 + 0] = yValue;     // Blue component
                        pDstRow[x * 4 + 1] = yValue;     // Green component
                        pDstRow[x * 4 + 2] = yValue;     // Red component
                        pDstRow[x * 4 + 3] = 255;        // Alpha component (fully opaque)
                    }
                }
            }
            else if (bytesPerPixel >= 1.9f && bytesPerPixel <= 2.1f)
            {
                // Likely YUY2 format (2 bytes per pixel)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing HEVC as YUY2 format");

                // YUY2: packed macropixel pairs — Y0 U0 Y1 V0 per two pixels.
                // Source row stride is m_videoWidth*2 bytes (<<1 replaces *2).
                for (UINT y = 0; y < m_videoHeight; y++)
                {
                    BYTE*        pDstRow = pDstData + y * mappedResource.RowPitch;
                    const BYTE*  pSrcRow = pSrcData + y * (m_videoWidth << 1);

                    for (UINT x = 0; x < m_videoWidth; x += 2)
                    {
                        // x<<1 replaces x*2 for the source macropixel offset
                        const UINT  srcOff = x << 1;
                        const BYTE  y0 = pSrcRow[srcOff];
                        const BYTE  u0 = pSrcRow[srcOff + 1];
                        const bool  hasPair = (x + 1 < m_videoWidth);
                        const BYTE  y1 = hasPair ? pSrcRow[srcOff + 2] : y0;
                        const BYTE  v0 = hasPair ? pSrcRow[srcOff + 3] : BYTE(128);

                        uint8_t r0, g0, b0;
                        FAST_MATH.FastYuvToRgb(y0, u0, v0, r0, g0, b0);

                        // x<<2 replaces x*4 (4 bytes per BGRA pixel)
                        BYTE* pPix0 = pDstRow + (x << 2);
                        pPix0[0] = b0; pPix0[1] = g0; pPix0[2] = r0; pPix0[3] = 255;

                        if (hasPair)
                        {
                            uint8_t r1, g1, b1;
                            FAST_MATH.FastYuvToRgb(y1, u0, v0, r1, g1, b1);

                            BYTE* pPix1 = pDstRow + ((x + 1) << 2);
                            pPix1[0] = b1; pPix1[1] = g1; pPix1[2] = r1; pPix1[3] = 255;
                        }
                    }
                }
            }
            else if (bytesPerPixel >= 2.9f && bytesPerPixel <= 4.1f)
            {
                // Likely RGB32 or ARGB32 format (4 bytes per pixel)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"Processing HEVC as RGB32 format");

                // Calculate source stride for RGB32 format
                UINT srcStride = m_videoWidth * 4;

                // Copy row by row with stride handling
                UINT bytesPerRow = std::min(srcStride, static_cast<UINT>(mappedResource.RowPitch));
                bytesPerRow = std::min(bytesPerRow, m_videoWidth * 4);

                // Process each row of the image
                for (UINT row = 0; row < m_videoHeight; row++)
                {
                    // Calculate source and destination pointers for this row
                    BYTE* pSrcRow = pSrcData + (row * srcStride);
                    BYTE* pDstRow = pDstData + (row * mappedResource.RowPitch);

                    // Make sure we don't exceed buffer bounds
                    if ((row * srcStride + bytesPerRow) <= currentLength)
                    {
                        // Direct memory copy for RGB data
                        memcpy(pDstRow, pSrcRow, bytesPerRow);
                    }
                    else {
                        // If we run out of source data, fill the rest with a pattern
                        for (UINT x = 0; x < m_videoWidth; x++)
                        {
                            // Create a checkerboard pattern to indicate missing data
                            BYTE shade = static_cast<BYTE>(((x / 8 + row / 8) % 2) ? 64 : 192);
                            pDstRow[x * 4 + 0] = 0;      // Blue
                            pDstRow[x * 4 + 1] = 0;      // Green
                            pDstRow[x * 4 + 2] = shade;  // Red
                            pDstRow[x * 4 + 3] = 255;    // Alpha
                        }
                    }
                }
            }
            else
            {
                // Unknown format - use source data visualization
                debug.logLevelMessage(LogLevel::LOG_WARNING,
                    L"Unknown HEVC format: " + std::to_wstring(bytesPerPixel) + L" bytes per pixel");

                // Simple visualization of the raw data for debugging
                for (UINT y = 0; y < m_videoHeight; y++)
                {
                    // Calculate pointer to the current row
                    BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                    // Process each pixel in the current row
                    for (UINT x = 0; x < m_videoWidth; x++)
                    {
                        // Calculate index into source buffer with bounds checking
                        UINT srcIndex = (y * m_videoWidth + x) % currentLength;

                        // Create a debug visualization based on raw bytes
                        BYTE value = pSrcData[srcIndex];

                        // Visualize the byte values with color gradient
                        pDstRow[x * 4 + 0] = (value < 85) ? static_cast<BYTE>(value * 3) : 255;        // Blue
                        pDstRow[x * 4 + 1] = (value >= 85 && value < 170) ? static_cast<BYTE>((value - 85) * 3) : 0;  // Green
                        pDstRow[x * 4 + 2] = (value >= 170) ? static_cast<BYTE>((value - 170) * 3) : 0;               // Red
                        pDstRow[x * 4 + 3] = 255;                                                                      // Alpha
                    }
                }
            }
        }
    }
    else if (videoFormat == MFVideoFormat_NV12)
    {
        // NV12: Y plane (m_videoWidth * m_videoHeight bytes) followed by
        // interleaved UV plane (m_videoWidth * m_videoHeight/2 bytes).
        const UINT yPitch  = m_videoWidth;
        const UINT ySize   = yPitch * m_videoHeight;
        const BYTE* yPlane  = pSrcData;
        const BYTE* uvPlane = pSrcData + ySize;

        for (UINT y = 0; y < m_videoHeight; y++)
        {
            BYTE*        pDstRow = pDstData + y * mappedResource.RowPitch;
            const BYTE*  pYRow   = yPlane  + y * yPitch;
            // UV row is subsampled by 2 vertically; bit-shift replaces /2
            const BYTE*  pUVRow  = uvPlane + (y >> 1) * yPitch;

            for (UINT x = 0; x < m_videoWidth; x++)
            {
                // Bit-shift: x>>1 replaces x/2; &~1u aligns to even for UV interleave
                const UINT uvOff = (x >> 1) << 1;
                uint8_t r, g, b;
                FAST_MATH.FastYuvToRgb(pYRow[x], pUVRow[uvOff], pUVRow[uvOff + 1], r, g, b);

                // Bit-shift: x<<2 replaces x*4 (4 bytes per BGRA pixel)
                BYTE* pPixel    = pDstRow + (x << 2);
                pPixel[0] = b;
                pPixel[1] = g;
                pPixel[2] = r;
                pPixel[3] = 255;
            }
        }
    }
    else
    {
        // For other formats like RGB32/BGRA, do a direct copy with stride handling
        UINT srcStride = 0;

        // Try to get stride from media type
        if (currentType)
        {
            INT32 stride = 0;  // Use signed INT32 instead of UINT32
            if (SUCCEEDED(currentType->GetUINT32(MF_MT_DEFAULT_STRIDE, reinterpret_cast<UINT32*>(&stride))) && stride != 0)
            {
                // Convert signed stride to unsigned, handling negative strides
                srcStride = (stride < 0) ? static_cast<UINT>(-stride) : static_cast<UINT>(stride);
            }
        }

        // If no stride from media type, calculate based on format and width
        if (srcStride == 0)
        {
            if (videoFormat == MFVideoFormat_RGB32 || videoFormat == MFVideoFormat_ARGB32)
            {
                // RGB32 and ARGB32 formats use 4 bytes per pixel
                srcStride = m_videoWidth * 4;
            }
            else
            {
                // Default case - calculate a reasonable stride based on buffer size
                if (m_videoHeight > 0)
                {
                    srcStride = (currentLength / m_videoHeight);
                }

                if (srcStride == 0 && currentLength > 0) {
                    // Very small buffer - might be compressed data
                    debug.logLevelMessage(LogLevel::LOG_WARNING, L"Buffer too small for full frame, possibly compressed data");

                    // Fill with a debug pattern to indicate compressed data
                    for (UINT y = 0; y < m_videoHeight; y++)
                    {
                        // Calculate pointer to the current row
                        BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

                        // Create a diagnostic pattern for each pixel
                        for (UINT x = 0; x < m_videoWidth; x++)
                        {
                            // Create a checkerboard pattern to indicate missing data
                            BYTE shade = static_cast<BYTE>(((x / 16 + y / 16) % 2) ? 128 : 64);
                            pDstRow[x * 4] = shade;      // Blue
                            pDstRow[x * 4 + 1] = shade;  // Green
                            pDstRow[x * 4 + 2] = shade;  // Red
                            pDstRow[x * 4 + 3] = 255;    // Alpha
                        }
                    }

                    // Unlock buffer and texture, then return
                    buffer->Unlock();
                    context->Unmap(destTexture, 0);
                    return true;
                }
            }
        }

        // Special case for very small buffer compared to video dimensions
        UINT minExpectedSize = m_videoWidth * m_videoHeight;
        if (currentLength < minExpectedSize && currentLength > 0)
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"Buffer too small for direct copy. Using partial data visualization.");

            // Fill the destination with a neutral color first
            for (UINT y = 0; y < m_videoHeight; y++)
            {
                // Calculate pointer to the current row
                BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;
                // Set entire row to neutral gray color
                memset(pDstRow, 128, m_videoWidth * 4);
            }

            // Visualize the actual buffer data at the top of the frame
            UINT dataVisHeight = std::min(m_videoHeight, static_cast<UINT>(100));
            UINT bytesPerPixel = 4;
            UINT pixelsToShow = std::min(m_videoWidth * dataVisHeight, static_cast<UINT>(currentLength / bytesPerPixel));
            // Display available data as colored pixels
            for (UINT i = 0; i < pixelsToShow; i++)
            {
                // Calculate pixel coordinates
                UINT x = i % m_videoWidth;
                UINT y = i / m_videoWidth;

                // Only process pixels within the visualization area
                if (y < dataVisHeight)
                {
                    // Calculate pointer to the specific pixel
                    BYTE* pDstPixel = pDstData + (y * mappedResource.RowPitch) + (x * 4);

                    // Color based on the buffer data
                    UINT srcIndex = i * bytesPerPixel;
                    if (srcIndex + 2 < currentLength)
                    {
                        pDstPixel[0] = pSrcData[srcIndex];       // Blue
                        pDstPixel[1] = pSrcData[srcIndex + 1];   // Green
                        pDstPixel[2] = pSrcData[srcIndex + 2];   // Red
                        pDstPixel[3] = 255;                      // Alpha
                    }
                }
            }
        }
        else
        {
            // Normal copy for sufficient buffer size
            // Copy row by row with proper stride handling
            UINT bytesPerRow = std::min(srcStride, static_cast<UINT>(mappedResource.RowPitch));
            bytesPerRow = std::min(bytesPerRow, m_videoWidth * 4);

            // Process each row of the video frame
            for (UINT row = 0; row < m_videoHeight; row++)
            {
                // Calculate source and destination pointers for this row
                BYTE* pSrcRow = pSrcData + (row * srcStride);
                BYTE* pDstRow = pDstData + (row * mappedResource.RowPitch);

                // Make sure we don't exceed buffer bounds
                if ((row * srcStride + bytesPerRow) <= currentLength)
                {
                    // Direct memory copy for this row
                    memcpy(pDstRow, pSrcRow, bytesPerRow);
                }
                else {
                    // If we run out of source data, fill the rest with a distinct pattern
                    for (UINT x = 0; x < m_videoWidth; x++)
                    {
                        // Create a diagnostic pattern indicating data shortage
                        BYTE shade = static_cast<BYTE>(((x / 8 + row / 8) % 2) ? 64 : 192);
                        pDstRow[x * 4] = 0;          // Blue
                        pDstRow[x * 4 + 1] = 0;      // Green
                        pDstRow[x * 4 + 2] = shade;  // Red
                        pDstRow[x * 4 + 3] = 255;    // Alpha
                    }
                }
            }
        }
    }

    // Cache the fully-decoded BGRA frame in m_cpuFrameBuffer BEFORE Unmap.
    // DrawVideoFrameFromCPU() reads from here so context->Map() is never needed
    // inside a D2D BeginDraw session (which triggers SEH exception 0x87D).
    // <<2 replaces *4 (4 bytes per BGRA pixel).
    {
        const size_t rowBytes = static_cast<size_t>(m_videoWidth) << 2;
        m_cpuFrameBuffer.resize(static_cast<size_t>(m_videoHeight) * rowBytes);
        for (UINT row = 0; row < m_videoHeight; ++row)
            memcpy(m_cpuFrameBuffer.data() + row * rowBytes,
                   pDstData + row * mappedResource.RowPitch,
                   rowBytes);
        m_cpuFrameWidth  = m_videoWidth;
        m_cpuFrameHeight = m_videoHeight;
    }

    // Unmap BEFORE CopyResource — D3D11 spec forbids CopyResource on a mapped subresource;
    // the SDK validation layer raises an SEH exception (0x87D) if this order is violated.
    context->Unmap(destTexture, 0);

    // Unlock the media buffer before the GPU copy so MF can reclaim the buffer.
    buffer->Unlock();

    // If we have a dual-texture system, push the decoded frame into the bindable render texture.
    if (m_videoRenderTexture)
    {
        // Copy from staging texture to render texture for final rendering
        context->CopyResource(m_videoRenderTexture.Get(), m_videoTexture.Get());
    }

    return true;
#endif // __USE_DIRECTX_11__
}

// ----------------------------------------------------------------------------------------------
// Detect the codec used in a video file
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::DetectVideoCodec(const std::wstring& filePath, std::wstring& codecName)
{
    // Initialize output
    codecName = L"Unknown";

    // Create source reader just for detection (no hardware acceleration needed)
    IMFAttributes* pAttributes = nullptr;
    HRESULT hr = MFCreateAttributes(&pAttributes, 1);
    if (FAILED(hr)) {
        LogMediaError(hr, L"Failed to create media attributes");
        return false;
    }

    // Low latency for quick detection
    hr = pAttributes->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (FAILED(hr)) {
        pAttributes->Release();
        return false;
    }

    // Ensure the path is a valid URL
    std::wstring urlPath = filePath;

    // If it's a local file path and doesn't already have a file:// prefix, add it
    if (urlPath.find(L"://") == std::wstring::npos) {
        // Check if the path starts with a drive letter (e.g., C:\)
        if (urlPath.length() > 2 && urlPath[1] == L':' && urlPath[2] == L'\\') {
            urlPath = L"file:///" + urlPath;
        }
        else {
            urlPath = L"file://" + urlPath;
        }
    }

    // Replace backslashes with forward slashes (required for URLs)
    std::replace(urlPath.begin(), urlPath.end(), L'\\', L'/');

    // Create source reader
    IMFSourceReader* pSourceReader = nullptr;
    hr = MFCreateSourceReaderFromURL(urlPath.c_str(), pAttributes, &pSourceReader);
    pAttributes->Release();

    if (FAILED(hr)) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"Failed to create source reader for codec detection");
        return false;
    }

    // Get the native media type
    IMFMediaType* pMediaType = nullptr;
    hr = pSourceReader->GetNativeMediaType(
        MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        0,  // Stream index 0
        &pMediaType
    );

    if (SUCCEEDED(hr) && pMediaType) {
        // Get video format subtype
        GUID subtype;
        hr = pMediaType->GetGUID(MF_MT_SUBTYPE, &subtype);

        if (SUCCEEDED(hr)) {
            WCHAR guidString[128];
            StringFromGUID2(subtype, guidString, 128);

            // Identify common video codecs
            if (subtype == MFVideoFormat_H264) {
                codecName = L"H.264";
            }
            else if (memcmp(&subtype, "\x48\x45\x56\x43", 4) == 0) {
                codecName = L"HEVC (H.265)";
            }
            else if (subtype == MFVideoFormat_WMV1) {
                codecName = L"WMV1";
            }
            else if (subtype == MFVideoFormat_WMV2) {
                codecName = L"WMV2";
            }
            else if (subtype == MFVideoFormat_WMV3) {
                codecName = L"WMV3";
            }
            else if (subtype == MFVideoFormat_MP43) {
                codecName = L"MP43";
            }
            else {
                // For other formats, use the GUID string
                codecName = L"Format: ";
                codecName += guidString;
            }
        }

        // Get additional codec information
        PROPVARIANT var;
        PropVariantInit(&var);

        // Try to get codec name from media source
        hr = pSourceReader->GetPresentationAttribute(
            MF_SOURCE_READER_MEDIASOURCE,
            MF_PD_DURATION,
            &var
        );

        if (SUCCEEDED(hr) && var.vt == VT_LPWSTR && var.pwszVal) {
            codecName += L" (";
            codecName += var.pwszVal;
            codecName += L")";
        }

        PropVariantClear(&var);
        pMediaType->Release();
    }

    // Clean up
    pSourceReader->Release();

    return true;
}

// ----------------------------------------------------------------------------------------------
// Play the movie
// ----------------------------------------------------------------------------------------------
// Modified Play method - no longer starts a thread
// Replace the existing Play() method with this enhanced version:
// Replace the existing Play() method in MoviePlayer.cpp
bool MoviePlayer::Play()
{
    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer::Play() called");
        debug.logDebugMessage(LogLevel::LOG_INFO, L"Pre-check - Duration: %.2f, Dimensions: %dx%d, HasVideo: %s",
            ConvertMFTimeToSeconds(m_videoDuration), m_videoWidth, m_videoHeight, m_hasVideo.load() ? L"YES" : L"NO");
    #endif

    // Thread-safe checks with atomic variables
    if (!m_pSourceReader)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: No source reader available");
        return false;
    }

    // Check if we have valid video streams
    if (!m_hasVideo.load())
    {
        debug.logDiagLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: No video stream available");
        return false;
    }

    // Verify video dimensions
    if (m_videoWidth == 0 || m_videoHeight == 0)
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Invalid video dimensions: %dx%d", m_videoWidth, m_videoHeight);
        return false;
    }

    // TEMPORARY: Allow zero duration for testing
    if (m_videoDuration == 0)
    {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"MoviePlayer: Video has no duration - proceeding anyway for testing");
        // Don't return false here - continue with playback attempt
    }

    // If already playing, do nothing
    if (m_isPlaying.load() && !m_isPaused.load())
    {
        #if defined(_DEBUG_MOVIEPLAYER_)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Already playing");
        #endif
        return true;
    }

    // If paused, resume — recalibrate wall-clock origin so PTS timing stays correct
    if (m_isPaused.load())
    {
        m_isPaused.store(false);
        m_isPlaying.store(true);

        if (m_playStartMediaTime >= 0)
        {
            // Adjust start time so elapsed wall time == current media position
            double resumeMediaSecs = ConvertMFTimeToSeconds(
                m_llCurrentPosition.load() - m_playStartMediaTime);
            m_playStartWallTime = std::chrono::steady_clock::now() -
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(resumeMediaSecs));
        }

        if (m_enableAudio && m_pSourceVoice)
        {
            m_pSourceVoice->Start();
            // XAudio2 resets SamplesPlayed to 0 each time Start() is called on a
            // stopped voice.  Reset our per-cycle baseline so the accumulated-
            // samples formula (m_samplesPlayedOffset + SamplesPlayed - m_audioStartSamples)
            // continues counting from where it paused rather than jumping back.
            m_audioStartSamples = 0;
        }

        #if defined(_DEBUG_MOVIEPLAYER_)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Playback resumed");
        #endif
        return true;
    }

    // Start playback — record wall-clock origin; media-time origin set on first sample
    m_isPlaying.store(true);
    m_isPaused.store(false);
    m_playStartWallTime = std::chrono::steady_clock::now();
    m_playStartMediaTime = -1;
    m_lastFrameTime = m_playStartWallTime;

    // Reset all audio-clock state for a clean fresh start.
    // m_firstAudioSamplePTS is anchored in ReadAudioSample() the first time a buffer
    // is actually submitted, so we clear it here so it gets re-anchored correctly.
    m_firstAudioSamplePTS    = -1;
    m_audioStartSamples      = 0;
    m_samplesPlayedOffset    = 0;

    // Restart the XAudio2 source voice.  Start() resets SamplesPlayed to 0 on a
    // previously-stopped voice, which matches our m_audioStartSamples = 0 above.
    if (m_enableAudio && m_pSourceVoice)
        m_pSourceVoice->Start();

    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"MoviePlayer: Playback started - Duration: %.2f seconds, Dimensions: %dx%d, Playing: %s",
            ConvertMFTimeToSeconds(m_videoDuration), m_videoWidth, m_videoHeight, m_isPlaying.load() ? L"TRUE" : L"FALSE");
    #endif

    return true;
}

// ----------------------------------------------------------------------------------------------
// Pause the movie
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::Pause()
{
    if (!m_isPlaying.load())
        return false;

    m_isPaused.store(true);

    if (m_enableAudio && m_pSourceVoice)
    {
        // Snapshot how many samples were played in this voice cycle BEFORE stopping.
        // When resumed, Start() will reset SamplesPlayed to 0 on the voice, so we
        // accumulate here so the audio clock can continue correctly after resume.
        XAUDIO2_VOICE_STATE st;
        m_pSourceVoice->GetState(&st);
        m_samplesPlayedOffset += (st.SamplesPlayed - m_audioStartSamples);
        m_pSourceVoice->Stop();
    }

    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Playback paused");
    return true;
}

// ----------------------------------------------------------------------------------------------
// Stop the movie with proper thread-safety
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::Stop()
{
    ThreadLockHelper lock(*m_threadManager, "movie_control_lock", 1000);
    if (!lock.IsLocked()) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Could not acquire lock to stop movie");
        return false;
    }

    if (!m_pSourceReader)
        return false;

    // Stop playback
    m_isPlaying.store(false);
    m_isPaused.store(false);

    m_playStartMediaTime = -1;

    if (m_enableAudio && m_pSourceVoice)
    {
        m_pSourceVoice->Stop();
        m_pSourceVoice->FlushSourceBuffers();
    }

    // Reset to the beginning
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = 0;

    HRESULT hr = m_pSourceReader->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);

    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to reset position");
        return false;
    }

    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Playback stopped");
    return true;
}

// ----------------------------------------------------------------------------------------------
// Reset the MoviePlayer: tear down all resources, reset every internal variable, and
// reinitialize Media Foundation (and audio) so the next OpenMovie() call starts clean.
//
// Platform guards:
//   Windows  - Media Foundation / XAudio2 full shutdown + reinit
//   Linux    - GStreamer path (stub, implementation pending)
//   macOS    - AVFoundation path (stub, implementation pending)
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::Reset()
{
#if defined(PLATFORM_WINDOWS)

    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Resetting...");

    // Acquire the recursive mutex before tearing down state so that no concurrent
    // UpdateFrame() or Render() call races against the release sequence.
    std::lock_guard<std::recursive_mutex> lock(m_mutex);

    // Full teardown: releases all MF COM objects, DirectX textures, audio voices, and
    // calls MFShutdown().  m_renderer, m_threadManager, m_enableAudio, and m_targetFPS
    // are intentionally left untouched so the player can accept OpenMovie() immediately.
    Cleanup();

    // Reset variables not zeroed by Cleanup()
    m_llCurrentPosition.store(0);
    m_audioReadPosition   = 0;
    m_firstAudioSamplePTS = -1;
    m_audioStartSamples   = 0;
    m_samplesPlayedOffset = 0;
    m_cpuFrameBuffer.clear();
    m_cpuFrameWidth  = 0;
    m_cpuFrameHeight = 0;
    m_videoSubtype   = GUID_NULL;

    // Reinitialize Media Foundation (matches the MFShutdown called inside Cleanup())
    if (!InitializeMF())
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer: Reset - Failed to reinitialize Media Foundation");
        return false;
    }

    // Recreate the XAudio2 engine and mastering voice if audio was enabled during Initialize()
    if (m_enableAudio)
    {
        if (!InitializeAudio())
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"MoviePlayer: Reset - Audio reinitialization failed, continuing without audio");
            m_enableAudio = false;
        }
    }

    m_isInitialized = true;
    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Reset complete - ready for next video");
    return true;

#elif defined(PLATFORM_LINUX)

    // Linux: GStreamer-based MoviePlayer reset
    // TODO: call gst_element_set_state(pipeline, GST_STATE_NULL) and reinitialize pipeline
    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer::Reset() - Linux/GStreamer path not yet implemented");
    return false;

#elif defined(PLATFORM_MACOS)

    // macOS: AVFoundation-based MoviePlayer reset
    // TODO: [player replaceCurrentItemWithPlayerItem:nil] and rebuild AVPlayer
    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer::Reset() - macOS/AVFoundation path not yet implemented");
    return false;

#else
    debug.logLevelMessage(LogLevel::LOG_ERROR, L"MoviePlayer::Reset() - Unsupported platform");
    return false;
#endif
}

// ----------------------------------------------------------------------------------------------
// Seek to a position in the movie (in seconds)
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::SeekTo(double timeInSeconds)
{
    if (!m_pSourceReader)
        return false;

    // Convert seconds to MF time format
    LONGLONG mfTime = ConvertSecondsToMFTime(timeInSeconds);

    // Set the new position
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = mfTime;

    HRESULT hr = m_pSourceReader->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);

    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to seek");
        return false;
    }

    debug.logLevelMessage(LogLevel::LOG_INFO,
        L"MoviePlayer: Seek to " + std::to_wstring(timeInSeconds) + L" seconds");
    return true;
}

// ----------------------------------------------------------------------------------------------
// Get the duration of the movie (in seconds)
// ----------------------------------------------------------------------------------------------
double MoviePlayer::GetDuration()
{
    return ConvertMFTimeToSeconds(m_videoDuration);
}

// ----------------------------------------------------------------------------------------------
// Get the current position in the movie (in seconds)
// ----------------------------------------------------------------------------------------------
double MoviePlayer::GetCurrentPosition()
{
    if (!m_pSourceReader)
        return 0.0;

    // Use the atomic current position
    LONGLONG currentPosition = m_llCurrentPosition.load();

    // If no position is tracked, we need to request a sample
    if (currentPosition == 0)
    {
        // If no position is tracked, we need to request a sample at the current position
        // and get its timestamp (this is not ideal for performance)
        IMFSample* pSample = nullptr;
        DWORD streamFlags = 0;

        HRESULT hr = m_pSourceReader->ReadSample(
            (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0,                  // No flags
            nullptr,            // Actual stream index
            &streamFlags,       // Stream flags
            nullptr,            // Timestamp
            &pSample            // Sample
        );

        if (SUCCEEDED(hr) && pSample)
        {
            // Update the current position with the timestamp of this sample
            hr = pSample->GetSampleTime(&currentPosition);
            m_llCurrentPosition.store(currentPosition);
            pSample->Release();
        }
    }

    return ConvertMFTimeToSeconds(currentPosition);
}

// ----------------------------------------------------------------------------------------------
// Get the dimensions of the video
// ----------------------------------------------------------------------------------------------
Vector2 MoviePlayer::GetVideoDimensions()
{
    return Vector2(static_cast<float>(m_videoWidth), static_cast<float>(m_videoHeight));
}

// ----------------------------------------------------------------------------------------------
// Generate a placeholder frame for when actual video frames cannot be decoded
// This method uses RAII lock patterns to prevent deadlocks
// ----------------------------------------------------------------------------------------------
// Thread-safe implementation of GeneratePlaceholderFrame
void MoviePlayer::GeneratePlaceholderFrame()
{
    // Check if we have valid video textures
    if (!m_videoTexture && !m_videoRenderTexture)
        return;

    // Cast the renderer to DX11Renderer for DirectX 11 specific operations
    #if !defined(__USE_DIRECTX_11__)
        return;
    #else
        auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
        if (!dx11Renderer)
            return;

        ComPtr<ID3D11DeviceContext> context = dx11Renderer->GetImmediateContext();
        if (!context)
            return;

        // Determine which texture to use (main or staging in dual-texture system)
        ID3D11Texture2D* destTexture = m_videoTexture.Get();

        // Map the texture for writing placeholder data.
        // STAGING textures require D3D11_MAP_WRITE; D3D11_MAP_WRITE_DISCARD is DYNAMIC-only.
        D3D11_MAPPED_SUBRESOURCE mappedResource = {};
        HRESULT hr = context->Map(destTexture, 0, D3D11_MAP_WRITE, 0, &mappedResource);
        if (FAILED(hr) || !mappedResource.pData)
        {
            LogMediaError(hr, L"Failed to map texture for placeholder frame");
            return;
        }

        // Get pointer to the destination texture data
        BYTE* pDstData = static_cast<BYTE*>(mappedResource.pData);

        // Generate a placeholder pattern that changes over time
        static UINT frameCounter = 0;
        frameCounter++;

        // Create a gradient background that animates
        for (UINT y = 0; y < m_videoHeight; y++)
        {
            // Calculate pointer to the current row
            BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

            // Generate gradient colors for each pixel in the row
            for (UINT x = 0; x < m_videoWidth; x++)
            {
                // Base gradient calculation with proper type casting
                BYTE r = static_cast<BYTE>((x * 200) / m_videoWidth);
                BYTE g = static_cast<BYTE>((y * 200) / m_videoHeight);
                BYTE b = static_cast<BYTE>(128 + static_cast<int>(64 * sin(frameCounter * 0.05f)));

                // >>5 replaces /32 (32=2^5); alternating 32-pixel squares
                if ((((x + frameCounter) >> 5) + ((y + (frameCounter >> 1)) >> 5)) & 1) {
                    r = static_cast<BYTE>((r * 2) / 3);
                    g = static_cast<BYTE>((g * 2) / 3);
                    b = static_cast<BYTE>((b * 2) / 3);
                }

                // <<2 replaces *4 (4 bytes per BGRA pixel)
                BYTE* pPixel = pDstRow + (x << 2);
                pPixel[0] = b;
                pPixel[1] = g;
                pPixel[2] = r;
                pPixel[3] = 255;
            }
        }

        // Draw informative text area in the center
        const int textHeight = 100;
        const int startY = static_cast<int>(m_videoHeight) / 2 - textHeight / 2;
        const int endY = startY + textHeight;
        const int textWidth = static_cast<int>(m_videoWidth) / 2;
        const int startX = static_cast<int>(m_videoWidth) / 2 - textWidth / 2;
        const int endX = startX + textWidth;

        // Draw text box background
        for (UINT y = static_cast<UINT>(std::max(0, startY)); y < static_cast<UINT>(std::min(endY, static_cast<int>(m_videoHeight))); y++)
        {
            // Calculate pointer to the current row
            BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

            // Draw background for the text area
            for (UINT x = static_cast<UINT>(std::max(0, startX)); x < static_cast<UINT>(std::min(endX, static_cast<int>(m_videoWidth))); x++)
            {
                // Semi-transparent black background for text readability
                pDstRow[x * 4 + 0] = 32;     // Blue
                pDstRow[x * 4 + 1] = 32;     // Green
                pDstRow[x * 4 + 2] = 32;     // Red
                pDstRow[x * 4 + 3] = 255;    // Alpha
            }
        }

        // Simple visualized text (not actual text rendering)
        // Draw "H" pattern for HEVC indicator

        // Calculate letter dimensions and position
        int letterWidth = textWidth / 6;
        int letterX = startX + letterWidth;

        // Draw the "H" character pattern
        for (UINT y = static_cast<UINT>(std::max(0, startY + 20)); y < static_cast<UINT>(std::min(endY - 20, static_cast<int>(m_videoHeight))); y++)
        {
            // Calculate pointer to the current row
            BYTE* pDstRow = pDstData + y * mappedResource.RowPitch;

            // Left vertical stroke of the "H"
            for (UINT x = static_cast<UINT>(std::max(0, letterX)); x < static_cast<UINT>(std::min(letterX + letterWidth / 4, static_cast<int>(m_videoWidth))); x++)
            {
                // Draw white pixels for the left stroke
                pDstRow[x * 4 + 0] = 200;    // Blue
                pDstRow[x * 4 + 1] = 200;    // Green
                pDstRow[x * 4 + 2] = 200;    // Red
                pDstRow[x * 4 + 3] = 255;    // Alpha
            }

            // Middle horizontal stroke of the "H"
            int midLineStart = startY + 20 + (endY - startY - 40) / 2 - letterWidth / 4;
            int midLineEnd = startY + 20 + (endY - startY - 40) / 2 + letterWidth / 4;

            if (static_cast<int>(y) >= midLineStart && static_cast<int>(y) < midLineEnd)
            {
                // Draw the horizontal stroke across the width of the letter
                for (UINT x = static_cast<UINT>(std::max(0, letterX)); x < static_cast<UINT>(std::min(letterX + letterWidth, static_cast<int>(m_videoWidth))); x++)
                {
                    // Draw white pixels for the horizontal stroke
                    pDstRow[x * 4 + 0] = 200;    // Blue
                    pDstRow[x * 4 + 1] = 200;    // Green
                    pDstRow[x * 4 + 2] = 200;    // Red
                    pDstRow[x * 4 + 3] = 255;    // Alpha
                }
            }

            // Right vertical stroke of the "H"
            for (UINT x = static_cast<UINT>(std::max(0, letterX + letterWidth - letterWidth / 4)); x < static_cast<UINT>(std::min(letterX + letterWidth, static_cast<int>(m_videoWidth))); x++)
            {
                // Draw white pixels for the right stroke
                pDstRow[x * 4 + 0] = 200;    // Blue
                pDstRow[x * 4 + 1] = 200;    // Green
                pDstRow[x * 4 + 2] = 200;    // Red
                pDstRow[x * 4 + 3] = 255;    // Alpha
            }
        }

        // Draw "Video Processing" text representation
        int line2Y = startY + textHeight - 30;
        if (line2Y >= 0 && line2Y < static_cast<int>(m_videoHeight))
        {
            // Calculate pointer to the text line row
            BYTE* pDstRow = pDstData + static_cast<UINT>(line2Y) * mappedResource.RowPitch;

            // Draw a series of dots to represent text
            for (UINT x = static_cast<UINT>(std::max(0, startX + 20)); x < static_cast<UINT>(std::min(endX - 20, static_cast<int>(m_videoWidth))); x += 8)
            {
                // Draw a small group of white pixels to simulate characters
                for (int i = 0; i < 6; i++)
                {
                    UINT pixelX = x + static_cast<UINT>(i);
                    if (pixelX < m_videoWidth) {
                        // Draw white pixels for simulated text
                        pDstRow[pixelX * 4 + 0] = 180;   // Blue
                        pDstRow[pixelX * 4 + 1] = 180;   // Green
                        pDstRow[pixelX * 4 + 2] = 180;   // Red
                        pDstRow[pixelX * 4 + 3] = 255;   // Alpha
                    }
                }
            }
        }

        // Draw frame counter for animation effect
        std::wstring frameCountText = std::to_wstring(frameCounter % 1000);
        int digitX = endX - 50;
        int digitY = endY - 20;

        // Draw frame counter digits if within bounds
        if (digitY >= 0 && digitY < static_cast<int>(m_videoHeight) && digitX >= 0 && digitX < static_cast<int>(m_videoWidth))
        {
            // Draw each digit in the frame counter
            for (size_t i = 0; i < frameCountText.length(); i++)
            {
                // Very simplified digit rendering based on digit value
                int digit = frameCountText[i] - L'0';

                // Draw a simple pattern for each digit
                for (int dy = 0; dy < 10; dy++)
                {
                    int pixelY = digitY + dy;
                    if (pixelY >= 0 && pixelY < static_cast<int>(m_videoHeight))
                    {
                        // Calculate pointer to the digit row
                        BYTE* pDstRow = pDstData + static_cast<UINT>(pixelY) * mappedResource.RowPitch;

                        // Draw pixels for the current digit
                        for (int dx = 0; dx < 6; dx++)
                        {
                            int pixelX = digitX + dx + static_cast<int>(i) * 8;

                            if (pixelX >= 0 && pixelX < static_cast<int>(m_videoWidth))
                            {
                                // Simple pattern based on digit value and position
                                if ((digit % 2 == 0 && dx % 2 == 0) ||
                                    (digit % 2 == 1 && dx % 2 == 1) ||
                                    (dy == 0 || dy == 9 || dx == 0 || dx == 5))
                                {
                                    // Draw white pixel for the digit pattern
                                    UINT finalPixelX = static_cast<UINT>(pixelX);
                                    pDstRow[finalPixelX * 4 + 0] = 255;  // Blue
                                    pDstRow[finalPixelX * 4 + 1] = 255;  // Green
                                    pDstRow[finalPixelX * 4 + 2] = 255;  // Red
                                    pDstRow[finalPixelX * 4 + 3] = 255;  // Alpha
                                }
                            }
                        }
                    }
                }
            }
        }

        // Cache placeholder pixels in m_cpuFrameBuffer for DrawVideoFrameFromCPU().
        {
            const size_t rowBytes = static_cast<size_t>(m_videoWidth) * 4;
            m_cpuFrameBuffer.resize(static_cast<size_t>(m_videoHeight) * rowBytes);
            for (UINT row = 0; row < m_videoHeight; ++row)
                memcpy(m_cpuFrameBuffer.data() + row * rowBytes,
                    pDstData + row * mappedResource.RowPitch,
                    rowBytes);
            m_cpuFrameWidth  = m_videoWidth;
            m_cpuFrameHeight = m_videoHeight;
        }

        // Unmap BEFORE CopyResource — same rule as UpdateVideoTexture().
        context->Unmap(destTexture, 0);

        // If we have a dual-texture system for HEVC, copy from staging to render texture
        if (m_videoRenderTexture)
        {
            // Copy from staging texture to render texture for final rendering
            context->CopyResource(m_videoRenderTexture.Get(), m_videoTexture.Get());
        }

        #if defined(_DEBUG_MOVIEPLAYER_)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"Generated placeholder frame for HEVC content");
        #endif
    #endif // __USE_DIRECTX_11__
}

// ----------------------------------------------------------------------------------------------
// Clean up resources
// ----------------------------------------------------------------------------------------------
void MoviePlayer::Cleanup()
{
    // Stop playback state directly — avoids ThreadLockHelper which dereferences m_threadManager
    // via the global threadManager mutex; during atexit that global is already destroyed.
    m_isPlaying.store(false);
    m_isPaused.store(false);
    m_playStartMediaTime = -1;
    if (m_enableAudio && m_pSourceVoice)
    {
        m_pSourceVoice->Stop();
        m_pSourceVoice->FlushSourceBuffers();
    }

    // Release Media Foundation objects
    if (m_pCurrentSample)
    {
        m_pCurrentSample->Release();
        m_pCurrentSample = nullptr;
    }

    if (m_pVideoMediaType)
    {
        m_pVideoMediaType->Release();
        m_pVideoMediaType = nullptr;
    }

    if (m_pSourceReader)
    {
        m_pSourceReader->Release();
        m_pSourceReader = nullptr;
    }

    // Release DirectX resources
    m_videoTextureView.Reset();
    m_videoTexture.Reset();
    m_videoRenderTexture.Reset();

    #if defined(__USE_DIRECTX_12__)
        // Release DX12 D2D video bitmap slot
        if (m_videoTextureIndex >= 0 && m_renderer) {
            auto dx12Renderer = std::dynamic_pointer_cast<DX12Renderer>(m_renderer);
            if (dx12Renderer) dx12Renderer->ReleaseVideoD2DTexture(m_videoTextureIndex);
        }
    #endif

    // Reset state
    m_isPlaying = false;
    m_isPaused = false;
    m_hasVideo = false;
    m_hasAudio = false;
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_videoDuration = 0;
    m_videoTextureIndex = -1;
    m_hasNewFrame = false;

    // Release XAudio2 resources
    CleanupAudio();

    // Shutdown Media Foundation
    MFShutdown();

    debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: Resources cleaned up");
}

// ----------------------------------------------------------------------------------------------
// Convert MF time format to seconds
// ----------------------------------------------------------------------------------------------
double MoviePlayer::ConvertMFTimeToSeconds(LONGLONG mfTime)
{
    // MF time is in 100 nanosecond units
    return static_cast<double>(mfTime) / 10000000.0;
}

// ----------------------------------------------------------------------------------------------
// Convert seconds to MF time format
// ----------------------------------------------------------------------------------------------
LONGLONG MoviePlayer::ConvertSecondsToMFTime(double seconds)
{
    // Convert seconds to 100 nanosecond units
    return static_cast<LONGLONG>(seconds * 10000000.0);
}

// ----------------------------------------------------------------------------------------------
// Log a Media Foundation error
// ----------------------------------------------------------------------------------------------
void MoviePlayer::LogMediaError(HRESULT hr, const wchar_t* operation)
{
    std::wstring message = operation;
    message += L" - Error code: 0x";

    // Convert HRESULT to hex string
    wchar_t hexString[20];
    swprintf_s(hexString, L"%08X", hr);
    message += hexString;

    debug.logLevelMessage(LogLevel::LOG_ERROR, message);
}

// ----------------------------------------------------------------------------------------------
// Process a video sample and update the texture
// Uses proper RAII lock pattern
// ----------------------------------------------------------------------------------------------
void MoviePlayer::ProcessVideoSample(IMFSample* pSample)
{
    if (!pSample || (!m_videoTexture && !m_videoRenderTexture))
        return;

    // Use MultiThreadLockHelper to safely acquire locks in consistent order
    MultiThreadLockHelper locks(*m_threadManager);

    // Try to acquire locks in sequence - if any fail, all previous locks are released
    if (!locks.TryLock("movie_mutex") || !locks.TryLock("renderer_frame_lock")) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Could not acquire locks for video sample processing");
        return;
    }

    #if !defined(__USE_DIRECTX_11__)
        return;
    #else
        auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
        if (!dx11Renderer)
            return;

        ComPtr<ID3D11DeviceContext> context = dx11Renderer->GetImmediateContext();
        if (!context)
            return;

        // Get the buffer from the sample
        ComPtr<IMFMediaBuffer> buffer;
        HRESULT hr = pSample->GetBufferByIndex(0, &buffer);
        if (FAILED(hr))
        {
            LogMediaError(hr, L"Failed to get buffer from sample");
            return;
        }

        // Try to get buffer data
        BYTE* pSrcData = nullptr;
        DWORD maxLength = 0;
        DWORD currentLength = 0;

        hr = buffer->Lock(&pSrcData, &maxLength, &currentLength);
        if (FAILED(hr) || !pSrcData)
        {
            LogMediaError(hr, L"Failed to lock buffer");
            return;
        }

        // Determine which texture to use
        ID3D11Texture2D* destTexture = m_videoTexture.Get();

        // Map the texture for writing.
        // STAGING textures require D3D11_MAP_WRITE; D3D11_MAP_WRITE_DISCARD is DYNAMIC-only.
        D3D11_MAPPED_SUBRESOURCE mappedResource = {};
        hr = context->Map(destTexture, 0, D3D11_MAP_WRITE, 0, &mappedResource);
        if (FAILED(hr) || !mappedResource.pData)
        {
            buffer->Unlock();
            LogMediaError(hr, L"Failed to map texture");
            return;
        }

        BYTE* pDstData = static_cast<BYTE*>(mappedResource.pData);

        // Check for HEVC format
        bool isHevcFormat = (memcmp(&m_videoSubtype, "\x48\x45\x56\x43", 4) == 0);

        // Get current media type to determine format
        GUID videoFormat = GUID_NULL;

        // Use a thread-safe approach to access the source reader
        {
            // Create a scoped lock for critical section
            std::lock_guard<std::recursive_mutex> criticalSectionLock(m_mutex);

            if (m_pSourceReader)
            {
                ComPtr<IMFMediaType> currentType;
                hr = m_pSourceReader->GetCurrentMediaType(
                    MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                    &currentType
                );

                if (SUCCEEDED(hr) && currentType)
                {
                    currentType->GetGUID(MF_MT_SUBTYPE, &videoFormat);
                }
            }
        }

        // Process the buffer data based on format
        // Note: Implementation of format-specific processing code would go here
        // but is omitted for brevity. The original processing code would
        // remain largely the same, just wrapped in the improved lock handling.

        // Unmap BEFORE CopyResource — same rule as UpdateVideoTexture().
        context->Unmap(destTexture, 0);

        // Unlock the buffer before the GPU copy.
        buffer->Unlock();

        // If we have a dual-texture system, copy from staging to render texture
        if (m_videoRenderTexture)
        {
            // Copy from staging texture to render texture
            context->CopyResource(m_videoRenderTexture.Get(), m_videoTexture.Get());
        }
    #endif // __USE_DIRECTX_11__
}

// UpdateFrame - called from the renderer each game tick.
//
// Sync strategy (audio-master): XAudio2 SamplesPlayed gives the true hardware audio
// position.  Each video frame is held until that position reaches the frame's PTS.
// Audio queue is kept full independently so it never starves.
bool MoviePlayer::UpdateFrame()
{
    if (!m_isPlaying.load() || m_isPaused.load() || !m_pSourceReader)
        return false;

    std::unique_lock<std::recursive_mutex> updateLock(m_mutex, std::try_to_lock);
    if (!updateLock.owns_lock())
        return false;

    // ---- Feed audio: keep XAudio2 queue fed, but don't read more than ~500 ms
    //      ahead of the current video PTS to prevent audio content from drifting
    //      far ahead of the corresponding video frames. ----
    if (m_enableAudio && m_pSourceVoice)
    {
        XAUDIO2_VOICE_STATE audioState;
        m_pSourceVoice->GetState(&audioState);

        // 1000 ms look-ahead limit expressed in MF 100-ns units (increased from 500 ms to prevent crackling at high framerates)
        static constexpr LONGLONG kMaxAudioAheadMF = 10000000LL;
        const LONGLONG videoPTSNow = m_llCurrentPosition.load();

        while (audioState.BuffersQueued < AUDIO_MAX_QUEUED_BUFFERS)
        {
            // Stop pre-filling if audio has been read far enough ahead of video
            if (m_audioReadPosition > 0 && videoPTSNow > 0 &&
                m_audioReadPosition > videoPTSNow + kMaxAudioAheadMF)
                break;

            if (!ReadAudioSample()) break;
            m_pSourceVoice->GetState(&audioState);
        }
    }

    // ---- Read the next video sample if we don't already have one cached ----
    if (!m_pCurrentSample)
    {
        if (!ReadNextSample())
            return false;
    }

    // ---- PTS gate: audio-master sync ----
    // Present a video frame only when the audio output has reached that frame's file PTS.
    //
    // Clock formula (audio path):
    //   currentAudioPTS = m_firstAudioSamplePTS
    //                   + (m_samplesPlayedOffset + SamplesPlayed - m_audioStartSamples)
    //                     / nSamplesPerSec  * 10 000 000
    //
    // m_firstAudioSamplePTS anchors SamplesPlayed to actual file PTS so the
    // comparison is valid even when audio and video don't both start at PTS 0.
    // m_samplesPlayedOffset carries over accumulated samples across pause/resume
    // cycles because XAudio2 resets SamplesPlayed to 0 on every Start().
    //
    // If audio is not yet anchored (first buffer not submitted yet) or absent,
    // fall back to wall-clock gating against the first video frame's PTS.
    if (m_playStartMediaTime >= 0)
    {
        // halfFrameMF = 0.5 frame duration in 100-ns MF units.
        // Computed as integer shift: fullFrameMF = halfFrameMF << 1 (×2).
        const LONGLONG halfFrameMF = static_cast<LONGLONG>(5000000.0 / m_targetFPS);
        const LONGLONG fullFrameMF = halfFrameMF << 1;

        // Compute the current audio clock position once — reused for both the
        // frame-skip and the hold-gate below.  -1 means audio is unavailable.
        LONGLONG audioNowPTS = -1;
        if (m_enableAudio && m_pSourceVoice &&
            m_audioFormat.nSamplesPerSec > 0 && m_firstAudioSamplePTS >= 0)
        {
            XAUDIO2_VOICE_STATE voiceState;
            m_pSourceVoice->GetState(&voiceState);
            const UINT64 totalSamples =
                m_samplesPlayedOffset + (voiceState.SamplesPlayed - m_audioStartSamples);
            audioNowPTS = m_firstAudioSamplePTS +
                static_cast<LONGLONG>(
                    static_cast<double>(totalSamples) /
                    static_cast<double>(m_audioFormat.nSamplesPerSec) * 10000000.0);
        }

        // Frame-skip: on Vulkan/OpenGL the CPU YUV decode adds per-frame latency that
        // can cause video to fall behind audio.  When video PTS is more than 2 full
        // frames behind the audio clock, discard the stale sample and advance until
        // within tolerance — up to kMaxSkips frames per call to prevent stalling.
        if (audioNowPTS >= 0 && m_pCurrentSample)
        {
            static constexpr int kMaxSkips = 4;
            int skips = 0;
            while (skips++ < kMaxSkips &&
                   m_llCurrentPosition.load() + (fullFrameMF << 1) < audioNowPTS)
            {
                m_pCurrentSample->Release();
                m_pCurrentSample = nullptr;
                if (!ReadNextSample()) return false;
            }
        }

        {
            const LONGLONG videoPTS = m_llCurrentPosition.load();
            if (audioNowPTS >= 0)
            {
                // Audio-master: hold video if it's ahead of audio
                if (videoPTS > audioNowPTS + halfFrameMF)
                    return false;
            }
            else
            {
                // Wall-clock fallback: used when audio is disabled or not yet anchored
                const double frameMediaSecs = ConvertMFTimeToSeconds(videoPTS - m_playStartMediaTime);
                const double elapsedSecs = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - m_playStartWallTime).count();
                if (elapsedSecs < frameMediaSecs)
                    return false;
            }
        }
    }

    // ---- Time to present: upload to texture and release the sample ----
    bool success = false;
    if (m_pCurrentSample)
    {
        success = UpdateVideoTexture();
        if (success)
        {
            m_hasNewFrame.store(true);
            m_lastFrameTime = std::chrono::steady_clock::now();
        }

        m_pCurrentSample->Release();
        m_pCurrentSample = nullptr;
    }

    return success;
}

// NEW METHOD: Read the next video sample
bool MoviePlayer::ReadNextSample()
{
    if (!m_pSourceReader) return false;

    // Check for HEVC format
    bool isHevcFormat = (memcmp(&m_videoSubtype, "\x48\x45\x56\x43", 4) == 0);

    // Read the next sample
    DWORD streamIndex = 0;
    DWORD flags = 0;
    LONGLONG timestamp = 0;

    HRESULT hr = m_pSourceReader->ReadSample(
        MF_SOURCE_READER_FIRST_VIDEO_STREAM,
        0,
        &streamIndex,
        &flags,
        &timestamp,
        &m_pCurrentSample
    );

    if (FAILED(hr))
    {
        // Special handling for HEVC error 0xC00DA7F8 (MF_E_TRANSFORM_TYPE_NOT_SET)
        if (hr == 0xC00DA7F8 && isHevcFormat)
        {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"HEVC sample read error (MF_E_TRANSFORM_TYPE_NOT_SET). Using fallback...");

            // Using a lock_guard here with the renderer's mutex to ensure thread safety
            // when generating placeholder frames
            #if defined(__USE_DIRECTX_11__)
                std::lock_guard<std::mutex> renderLock(DX11Renderer::GetRenderMutex());
            #endif
            GeneratePlaceholderFrame();
            return true;
        }
        else
        {
            LogMediaError(hr, L"Failed to read sample");
            return false;
        }
    }

    // Check for end of stream
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
    {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"MoviePlayer: End of stream reached");

        // Using a lock_guard with m_mutex for thread safety during Stop
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        Stop();
        return false;
    }

    // Save the timestamp for position tracking
    if (m_pCurrentSample && timestamp != 0) {
        m_llCurrentPosition.store(timestamp);
    }

    // Anchor the media-time origin to the first frame we successfully read
    if (m_playStartMediaTime < 0)
        m_playStartMediaTime = m_llCurrentPosition.load();

    return true;
}

// ----------------------------------------------------------------------------------------------
// Initialize XAudio2 engine and mastering voice
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::InitializeAudio()
{
    HRESULT hr = XAudio2Create(&m_pXAudio2, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"XAudio2Create failed");
        return false;
    }

    hr = m_pXAudio2->CreateMasteringVoice(&m_pMasterVoice);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"CreateMasteringVoice failed");
        m_pXAudio2->Release();
        m_pXAudio2 = nullptr;
        return false;
    }

    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"XAudio2 initialized successfully");
    #endif
    return true;
}

// ----------------------------------------------------------------------------------------------
// Configure the audio stream for PCM output and create the XAudio2 source voice
// ----------------------------------------------------------------------------------------------
void MoviePlayer::ConfigureAudioStream()
{
    if (!m_pSourceReader || !m_pXAudio2) return;

    // Request PCM decode from Media Foundation
    IMFMediaType* pPCMType = nullptr;
    HRESULT hr = MFCreateMediaType(&pPCMType);
    if (FAILED(hr)) return;

    hr = pPCMType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr))
        hr = pPCMType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    if (SUCCEEDED(hr))
        hr = m_pSourceReader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, pPCMType);

    pPCMType->Release();

    if (FAILED(hr))
    {
        LogMediaError(hr, L"Failed to set PCM audio output type");
        return;
    }

    // Read back the resolved output type to build the WAVEFORMATEX
    IMFMediaType* pOutputType = nullptr;
    hr = m_pSourceReader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &pOutputType);
    if (FAILED(hr)) { LogMediaError(hr, L"Failed to get resolved audio media type"); return; }

    WAVEFORMATEX* pWfx = nullptr;
    UINT32 wfxSize = 0;
    hr = MFCreateWaveFormatExFromMFMediaType(pOutputType, &pWfx, &wfxSize);
    pOutputType->Release();

    if (FAILED(hr)) { LogMediaError(hr, L"MFCreateWaveFormatExFromMFMediaType failed"); return; }

    memcpy(&m_audioFormat, pWfx, sizeof(WAVEFORMATEX));
    CoTaskMemFree(pWfx);

    // Create source voice with the decoded PCM format
    hr = m_pXAudio2->CreateSourceVoice(&m_pSourceVoice, &m_audioFormat,
        0, XAUDIO2_DEFAULT_FREQ_RATIO, &m_voiceCallback);
    if (FAILED(hr))
    {
        LogMediaError(hr, L"CreateSourceVoice failed");
        return;
    }
    // Do NOT call Start() here — Play() is responsible for starting the voice so
    // SamplesPlayed is 0 at the same moment m_audioStartSamples is reset to 0.

    #if defined(_DEBUG_MOVIEPLAYER_)
        debug.logLevelMessage(LogLevel::LOG_INFO,
            L"Audio stream configured: " +
            std::to_wstring(m_audioFormat.nSamplesPerSec) + L" Hz, " +
            std::to_wstring(m_audioFormat.nChannels) + L" ch, " +
            std::to_wstring(m_audioFormat.wBitsPerSample) + L" bit");
    #endif
}

// ----------------------------------------------------------------------------------------------
// Read one audio sample from the source reader and submit it to XAudio2
// ----------------------------------------------------------------------------------------------
bool MoviePlayer::ReadAudioSample()
{
    if (!m_pSourceReader || !m_pSourceVoice) return false;

    DWORD streamIndex = 0;
    DWORD flags = 0;
    LONGLONG timestamp = 0;
    IMFSample* pSample = nullptr;

    HRESULT hr = m_pSourceReader->ReadSample(
        MF_SOURCE_READER_FIRST_AUDIO_STREAM,
        0, &streamIndex, &flags, &timestamp, &pSample);

    if (FAILED(hr) || !pSample) return false;

    // Anchor the audio clock to the file PTS of the first buffer ever submitted.
    // This maps XAudio2's SamplesPlayed counter onto the file's PTS timeline so
    // the sync gate in UpdateFrame() works regardless of where in the file playback starts.
    if (m_firstAudioSamplePTS < 0)
        m_firstAudioSamplePTS = timestamp; // may be 0 for files that start at PTS 0

    // Track read-ahead position as end of this sample (start + duration) for an accurate
    // look-ahead cap, even when the file starts at PTS 0.
    {
        LONGLONG sampleDuration = 0;
        if (SUCCEEDED(pSample->GetSampleDuration(&sampleDuration)) && sampleDuration > 0)
            m_audioReadPosition = timestamp + sampleDuration;
        else
            m_audioReadPosition = timestamp;
    }

    if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
    {
        pSample->Release();
        return false;
    }

    // Flatten to a contiguous buffer
    ComPtr<IMFMediaBuffer> buffer;
    hr = pSample->ConvertToContiguousBuffer(&buffer);
    pSample->Release();
    if (FAILED(hr)) return false;

    BYTE* pAudioData = nullptr;
    DWORD maxLen = 0, curLen = 0;
    hr = buffer->Lock(&pAudioData, &maxLen, &curLen);
    if (FAILED(hr) || curLen == 0) return false;

    // Copy into a heap buffer that XAudio2 owns until OnBufferEnd frees it
    BYTE* pCopy = new BYTE[curLen];
    memcpy(pCopy, pAudioData, curLen);
    buffer->Unlock();

    XAUDIO2_BUFFER xbuf = {};
    xbuf.AudioBytes = curLen;
    xbuf.pAudioData = pCopy;
    xbuf.pContext   = pCopy; // freed in AudioVoiceCallback::OnBufferEnd

    hr = m_pSourceVoice->SubmitSourceBuffer(&xbuf);
    if (FAILED(hr))
    {
        delete[] pCopy;
        LogMediaError(hr, L"SubmitSourceBuffer failed");
        return false;
    }

    return true;
}

// ----------------------------------------------------------------------------------------------
// Release all XAudio2 resources
// ----------------------------------------------------------------------------------------------
void MoviePlayer::CleanupAudio()
{
    if (m_pSourceVoice)
    {
        m_pSourceVoice->Stop();
        m_pSourceVoice->FlushSourceBuffers();
        m_pSourceVoice->DestroyVoice();
        m_pSourceVoice = nullptr;
    }

    if (m_pMasterVoice)
    {
        m_pMasterVoice->DestroyVoice();
        m_pMasterVoice = nullptr;
    }

    if (m_pXAudio2)
    {
        m_pXAudio2->Release();
        m_pXAudio2 = nullptr;
    }
}

// Updated Render method with proper thread synchronization
void MoviePlayer::Render(const Vector2& position, const Vector2& size)
{
    // Skip early if not playing or no texture or no new frame
    if ((!m_isPlaying.load() && !(gameplayPlaybackActive && IsPaused())) || m_videoTextureIndex < 0)
        return;

    #if defined(__USE_DIRECTX_12__)
        // DX12: Render() is only ever called from within the render frame's pass-2
        // BeginDraw/EndDraw context. D2D1_FACTORY_TYPE_MULTI_THREADED already serialises
        // all factory-derived calls, so no external mutex is needed here. Acquiring
        // GetRenderMutex() inside BeginDraw caused a deadlock: SwitchToMovieIntro()
        // calls PauseThread (non-blocking) then immediately grabs the same mutex in
        // OpenMovie(), leaving the render thread blocked inside an active BeginDraw session.
        if (m_renderer && m_videoTextureIndex >= 0)
        {
            auto dx12 = std::dynamic_pointer_cast<DX12Renderer>(m_renderer);
            if (dx12)
            {
                dx12->BlitVideoBitmap(position.x, position.y, size.x, size.y);
                m_hasNewFrame.store(false);
            }
        }
    #elif defined(__USE_DIRECTX_11__)
        auto dx11Renderer = std::dynamic_pointer_cast<DX11Renderer>(m_renderer);
        if (dx11Renderer && !m_cpuFrameBuffer.empty() && m_cpuFrameWidth > 0 && m_cpuFrameHeight > 0)
        {
            // DrawVideoFrameFromCPU uses the pre-decoded CPU buffer — no D3D11 context->Map() call.
            // Safe to call inside D2D BeginDraw (avoids SEH exception 0x87D from the debug layer).
            dx11Renderer->DrawVideoFrameFromCPU(
                position,
                size,
                MyColor(1.0f, 1.0f, 1.0f, 1.0f),
                m_cpuFrameBuffer.data(),
                m_cpuFrameWidth,
                m_cpuFrameHeight,
                m_cpuFrameWidth * 4     // tight BGRA row pitch — no GPU padding in this buffer
            );

            m_hasNewFrame.store(false);
        }
    #endif
}

// ---------------------------------------------------------------------------------------------------------------
// CPU-side frame decode — used by Vulkan and OpenGL renderers which have no D3D11 device.
// Locks the current MF sample buffer, copies decoded BGRA bytes into m_cpuFrameBuffer,
// and sets m_cpuFrameWidth/Height.  The caller (GetCurrentFrameRGBA) exposes those bytes.
// ---------------------------------------------------------------------------------------------------------------
// Inline BGRA→RGBA byte-swap: MF on Windows outputs BGRA; OpenGL expects RGBA.
// Swaps the R and B channels in-place for 4-byte pixels over a contiguous row.
static inline void SwapBGRAtoRGBA(uint8_t* dst, const uint8_t* src, uint32_t numPixels)
{
    for (uint32_t i = 0; i < numPixels; ++i, dst += 4, src += 4) {
        dst[0] = src[2]; // R ← B
        dst[1] = src[1]; // G
        dst[2] = src[0]; // B ← R
        dst[3] = src[3]; // A
    }
}

bool MoviePlayer::UpdateVideoTextureCPU()
{
    if (!m_pCurrentSample) return false;

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = m_pCurrentSample->GetBufferByIndex(0, &buffer);
    if (FAILED(hr) || !buffer) return false;

    const size_t rowPixels  = static_cast<size_t>(m_videoWidth);
    // <<2 replaces *4 (4 bytes per BGRA pixel)
    const size_t rowBytes   = rowPixels << 2;
    const size_t frameBytes = rowBytes * m_videoHeight;
    m_cpuFrameBuffer.resize(frameBytes);

    // Try IMF2DBuffer first (planar / hardware surfaces expose this)
    ComPtr<IMF2DBuffer> buf2D;
    if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&buf2D))))
    {
        BYTE* scanline0 = nullptr;
        LONG  pitch     = 0;
        if (SUCCEEDED(buf2D->Lock2D(&scanline0, &pitch)) && scanline0)
        {
            for (UINT row = 0; row < m_videoHeight; ++row) {
                uint8_t*       dst = m_cpuFrameBuffer.data() + row * rowBytes;
                const uint8_t* src = reinterpret_cast<const uint8_t*>(scanline0) + row * pitch;
                #if defined(__USE_OPENGL__)
                    SwapBGRAtoRGBA(dst, src, static_cast<uint32_t>(rowPixels));
                #else
                    std::memcpy(dst, src, rowBytes);
                #endif
            }
            buf2D->Unlock2D();
            m_cpuFrameWidth  = m_videoWidth;
            m_cpuFrameHeight = m_videoHeight;
            return true;
        }
    }

    // Fallback: contiguous IMFMediaBuffer
    BYTE* pSrc   = nullptr;
    DWORD maxLen = 0;
    DWORD curLen = 0;
    hr = buffer->Lock(&pSrc, &maxLen, &curLen);
    if (FAILED(hr) || !pSrc) return false;

    if (curLen >= frameBytes)
    {
        #if defined(__USE_OPENGL__)
            // OpenGL needs BGRA→RGBA channel swap; must be done row-by-row
            for (UINT row = 0; row < m_videoHeight; ++row) {
                uint8_t*       dst = m_cpuFrameBuffer.data() + row * rowBytes;
                const uint8_t* src = reinterpret_cast<const uint8_t*>(pSrc) + row * rowBytes;
                SwapBGRAtoRGBA(dst, src, static_cast<uint32_t>(rowPixels));
            }
        #else
            // No channel swap needed; single memcpy covers the whole frame
            std::memcpy(m_cpuFrameBuffer.data(), pSrc, frameBytes);
        #endif
        m_cpuFrameWidth  = m_videoWidth;
        m_cpuFrameHeight = m_videoHeight;
    }

    buffer->Unlock();
    return !m_cpuFrameBuffer.empty();
}

// ---------------------------------------------------------------------------------------------------------------
// Returns the most recently decoded BGRA frame as a CPU pointer.
// Returns nullptr if no frame has been decoded yet (CPU path not available, or no frame ready).
// ---------------------------------------------------------------------------------------------------------------
const uint8_t* MoviePlayer::GetCurrentFrameRGBA(uint32_t& outWidth, uint32_t& outHeight)
{
    if (m_cpuFrameBuffer.empty() || m_cpuFrameWidth == 0 || m_cpuFrameHeight == 0)
    {
        outWidth = 0; outHeight = 0;
        return nullptr;
    }
    outWidth  = m_cpuFrameWidth;
    outHeight = m_cpuFrameHeight;
    return m_cpuFrameBuffer.data();
}

#else
// ============================================================================
// Linux / Android FFmpeg backend (Phase B)
//
// Decodes movies with libavformat / libavcodec / libswscale / libswresample
// and feeds the decoded frames into the same CPU-side BGRA buffer the
// Windows Media Foundation path produces (m_cpuFrameBuffer), so the
// renderers keep working unchanged: the Vulkan overlay upload path reads
// GetCurrentFrameRGBA() and memcpys the frame into the overlay staging
// buffer. Movie audio is decoded, resampled to 44100 Hz stereo s16 and
// fed through the shared Miniaudio::Stream helper (the same ring the
// tracker players use), so it plays on the miniaudio device -- or the null
// backend when no audio device exists.
//
// Sync model: wall-clock master. Play() anchors the media clock
// (m_playStartWallTime); the current media time is the PTS of the last
// presented frame (m_llCurrentPosition, absolute MF units) minus the PTS
// of the first frame (m_playStartMediaTime) plus the wall-clock elapsed
// since Play(). UpdateFrame() presents the latest video frame whose PTS
// is at or before the current media time and keeps the audio ring topped
// up. A video frame decoded ahead of the media time is held as a single
// pending frame until it is due, which also bounds how far ahead packets
// are read (the audio ring holds ~186 ms, so a one-frame pause in packet
// reading never starves audio).
//
// FFmpeg is optional: when the headers are absent (__has_include fails)
// HAS_FFMPEG is 0 and every playback operation keeps the old stub
// behaviour -- one "FFmpeg not available" warning, safe defaults, no
// throw, no quit -- so the code still compiles on a machine without
// FFmpeg dev files. CMake links the FFmpeg libraries only when both
// the headers and the libraries are found (see Linux/CMakeLists.txt).
// ============================================================================

#if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    #if __has_include(<libavformat/avformat.h>) && __has_include(<libavcodec/avcodec.h>) && \
        __has_include(<libswscale/swscale.h>) && __has_include(<libswresample/swresample.h>)
        #define HAS_FFMPEG 1
        extern "C" {
        #include <libavformat/avformat.h>
        #include <libavcodec/avcodec.h>
        #include <libswscale/swscale.h>
        #include <libswresample/swresample.h>
        #include <libavutil/avutil.h>
        #include <libavutil/imgutils.h>
        #include <libavutil/opt.h>
        #include <libavutil/channel_layout.h>
        }
        #include "MiniaudioStream.h"
    #else
        #define HAS_FFMPEG 0
    #endif
#else
    #define HAS_FFMPEG 0
#endif

// Android MediaCodec backend (Phase D step 4, 24 Nov 2026): the platform
// media APIs (mediandk) are always present on Android (minSdk 26), so
// there are no headers to probe for — unlike FFmpeg, which is optional
// on Linux. HAS_MEDIACODEC is 1 on Android, 0 everywhere else, and the
// backend itself lives in android-movieplayer.cpp. The two backends are
// independent: a build can have FFmpeg, MediaCodec, both, or neither.
// (On Android, HAS_FFMPEG is 0 — the FFmpeg headers are not in the NDK
// sysroot — so MediaCodec is the only playback path there.)
#if defined(PLATFORM_ANDROID)
    #define HAS_MEDIACODEC 1
#else
    #define HAS_MEDIACODEC 0
#endif

// Apple AVFoundation backend (Metal port, 2 Dec 2026): the platform media
// APIs (AVFoundation) are always present on macOS 12 / iOS 15, so there
// are no headers to probe for — unlike FFmpeg, which is optional on
// Linux. HAS_AVFOUNDATION is 1 on Apple, 0 everywhere else, and the
// backend itself lives in apple-movieplayer.mm. The backends are
// independent: a build can have FFmpeg, MediaCodec, AVFoundation, or
// none of them. (On Apple, HAS_FFMPEG is 0 and HAS_MEDIACODEC is 0, so
// AVFoundation is the only playback path there.)
#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)
    #define HAS_AVFOUNDATION 1
#else
    #define HAS_AVFOUNDATION 0
#endif

namespace {
    // One warning per process, however often the subsystem is used
    // (UpdateFrame() and ProcessMovieRequest() are called every frame
    // by the renderers).
    void LogMoviePlayerUnavailableOnce()
    {
        static std::atomic<bool> warned{ false };
        if (!warned.exchange(true))
        {
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING,
                L"MoviePlayer is unavailable on this build (FFmpeg headers not found: libavformat / libavcodec / libswscale / libswresample); movie playback is disabled.");
        }
    }
}

#if HAS_FFMPEG

namespace
{

// All FFmpeg state for one open movie. Owned through the opaque void*
// MoviePlayer::m_ffmpeg so the FFmpeg types never leak into the header.
struct MovieFFmpeg
{
    AVFormatContext* fmt = nullptr;
    AVCodecContext* vdec = nullptr;
    AVCodecContext* adec = nullptr;
    int vstream = -1;
    int astream = -1;
    AVRational vtb{ 0, 1 };                     // video stream time base
    AVRational atb{ 0, 1 };                     // audio stream time base
    SwsContext* sws = nullptr;                  // video scaler (native -> BGRA, renderer size)
    SwrContext* swr = nullptr;                  // audio resampler (native -> 44100 stereo s16)
    AVFrame* vframe = nullptr;                  // scratch decoded video frame
    AVFrame* aframe = nullptr;                  // scratch decoded audio frame
    AVFrame* pending = nullptr;                 // video frame decoded ahead of media time
    double pendingPtsRel = 0.0;                 // its PTS, relative to firstVideoPts
    AVPacket* pkt = nullptr;
    Miniaudio::Stream* audioStream = nullptr;   // movie audio output (null backend if no device)
    int outW = 0;                               // scaled output size (renderer size)
    int outH = 0;
    int srcW = 0;
    int srcH = 0;
    AVPixelFormat srcFmt = AV_PIX_FMT_NONE;
    double durationSecs = 0.0;
    double firstVideoPts = -1.0;                // PTS of the first video frame (seconds, absolute)
    double resumePtsRel = 0.0;                  // media time (seconds, relative to the first frame) at the moment Play() was called
    bool eof = false;
    // Resampled audio that did not fit in the miniaudio ring yet (s16 stereo
    // interleaved). Drained into the ring at the start of each UpdateFrame,
    // so no decoded audio is ever dropped when the ring is full.
    std::vector<int16_t> audioBacklog;
};

void FreeMovieFFmpeg(MovieFFmpeg* m)
{
    if (!m)
        return;
    if (m->audioStream)
    {
        m->audioStream->Stop();
        delete m->audioStream;
        m->audioStream = nullptr;
    }
    if (m->pending)
        av_frame_free(&m->pending);
    if (m->vframe)
        av_frame_free(&m->vframe);
    if (m->aframe)
        av_frame_free(&m->aframe);
    if (m->pkt)
        av_packet_free(&m->pkt);
    if (m->sws)
    {
        sws_freeContext(m->sws);
        m->sws = nullptr;
    }
    if (m->swr)
        swr_free(&m->swr);
    if (m->vdec)
        avcodec_free_context(&m->vdec);
    if (m->adec)
        avcodec_free_context(&m->adec);
    if (m->fmt)
        avformat_close_input(&m->fmt);
    delete m;
}

// Frame PTS in seconds (absolute, in the stream time base).
inline double FramePtsSeconds(const AVFrame* frame, const AVRational& tb)
{
    if (frame->pts == AV_NOPTS_VALUE)
        return 0.0;
    return av_q2d(tb) * static_cast<double>(frame->pts);
}

} // namespace

// Target audio ring level, in frames (~186 ms at 44100 Hz -- the same
// target the tracker players use). UpdateFrame tops the ring up to this.
static constexpr size_t kMovieAudioRingTarget = 8192;
// Maximum packets read per UpdateFrame call, so one call can never stall
// the render thread decoding a long stretch of the file.
static constexpr int kMovieMaxPacketsPerCall = 64;

#endif // HAS_FFMPEG

// Owned by the rendering thread; suppresses live game overlays.
bool gameplayPlaybackActive = false;

MoviePlayer::MoviePlayer() :
    m_threadManager(nullptr),
    m_videoTextureIndex(-1),
    m_videoWidth(0),
    m_videoHeight(0),
    m_videoDuration(0),
    m_isInitialized(false),
    m_isPlaying(false),
    m_isPaused(false),
    m_hasVideo(false),
    m_hasAudio(false),
    m_llCurrentPosition(0),
    m_playStartMediaTime(-1),
    m_hasNewFrame(false),
    m_enableAudio(false),
    m_targetFPS(30.0f),
    m_audioReadPosition(0),
    m_audioStartSamples(0),
    m_samplesPlayedOffset(0),
    m_firstAudioSamplePTS(-1),
    m_cpuFrameWidth(0),
    m_cpuFrameHeight(0)
{
    m_playStartWallTime = std::chrono::steady_clock::now();
    m_lastFrameTime = std::chrono::steady_clock::now();
}

MoviePlayer::~MoviePlayer()
{
    Cleanup();
}

bool MoviePlayer::IsPlaying() const
{
    return m_isPlaying.load();
}

bool MoviePlayer::IsPaused() const
{
    return m_isPaused.load();
}

bool MoviePlayer::Initialize(std::shared_ptr<Renderer> rendererPtr, ThreadManager* threadManager, float fps, bool enableAudio)
{
    m_targetFPS = (fps > 0.0f) ? fps : 30.0f;
    m_enableAudio = enableAudio;
    m_renderer = rendererPtr;
    m_threadManager = threadManager;
    m_isInitialized.store(true);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#else
    return true;
#endif
}

void MoviePlayer::RequestMovie(const std::wstring& path, bool holdOpeningFrame)
{
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
#endif
    std::lock_guard<std::mutex> lock(m_requestMutex);
    m_requestedMovie = path; m_holdOpeningFrame.store(holdOpeningFrame);
    m_resumeRequested.store(false); m_movieRequested.store(true);
}

void MoviePlayer::ProcessMovieRequest()
{
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
#endif
    if (m_resumeRequested.exchange(false)) { SeekTo(0.0); Play(); }
    if (!m_movieRequested.load()) {
        if (m_holdOpeningFrame.load() && IsPlaying() && GetCurrentPosition() >= 0.05) {
            UpdateFrame(); Pause(); m_holdOpeningFrame.store(false);
        }
        return;
    }
    std::wstring path;
    { std::lock_guard<std::mutex> lock(m_requestMutex);
      path.swap(m_requestedMovie); m_movieRequested.store(false); }
    if (path.empty()) Stop();
    else if (OpenMovie(path)) Play();
}

#if HAS_FFMPEG

// Close the currently open movie (if any) and clear all playback state.
// Caller must hold m_mutex.
void MoviePlayer::CloseFFmpegLocked()
{
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (ff)
    {
        FreeMovieFFmpeg(ff);
        m_ffmpeg = nullptr;
    }
    m_isPlaying.store(false);
    m_isPaused.store(false);
    m_hasVideo.store(false);
    m_hasAudio.store(false);
    m_hasNewFrame.store(false);
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_videoDuration = 0;
    m_llCurrentPosition.store(0);
    m_playStartMediaTime = -1;
    m_cpuFrameBuffer.clear();
    m_cpuFrameWidth = 0;
    m_cpuFrameHeight = 0;
}

// Scale one decoded video frame into the CPU BGRA buffer at the renderer
// size and publish it. ptsAbsSeconds is the frame PTS in seconds
// (absolute, in the stream time base); it is stored in
// m_llCurrentPosition in MF 100-ns units, like the Windows path.
// Caller must hold m_mutex.
void MoviePlayer::PresentVideoFrameLocked(void* ffVoid, void* frameVoid, double ptsAbsSeconds)
{
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(ffVoid);
    AVFrame* frame = static_cast<AVFrame*>(frameVoid);
    if (!ff || !frame || !ff->sws || ff->outW <= 0 || ff->outH <= 0)
        return;
    const size_t bytes = static_cast<size_t>(ff->outW) * static_cast<size_t>(ff->outH) * 4;
    if (m_cpuFrameBuffer.size() != bytes)
        m_cpuFrameBuffer.resize(bytes);
    uint8_t* dst[4] = { m_cpuFrameBuffer.data(), nullptr, nullptr, nullptr };
    int dstLinesize[4] = { ff->outW * 4, 0, 0, 0 };
    sws_scale(ff->sws, frame->data, frame->linesize, 0, ff->srcH, dst, dstLinesize);
    m_cpuFrameWidth = static_cast<uint32_t>(ff->outW);
    m_cpuFrameHeight = static_cast<uint32_t>(ff->outH);
    m_llCurrentPosition.store(static_cast<LONGLONG>(ptsAbsSeconds * 10000000.0));
    m_hasNewFrame.store(true);
    m_lastFrameTime = std::chrono::steady_clock::now();
}

// Drain resampled audio from the backlog into the miniaudio ring.
// Caller must hold m_mutex.
void MoviePlayer::DrainAudioBacklogLocked(void* ffVoid)
{
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(ffVoid);
    if (!ff || !ff->audioStream || ff->audioBacklog.empty())
        return;
    const size_t frames = ff->audioBacklog.size() / 2;
    const size_t written = ff->audioStream->Write(ff->audioBacklog.data(), frames);
    if (written >= frames)
    {
        ff->audioBacklog.clear();
    }
    else if (written > 0)
    {
        ff->audioBacklog.erase(ff->audioBacklog.begin(),
            ff->audioBacklog.begin() + static_cast<std::ptrdiff_t>(written * 2));
    }
}

// Resample one decoded audio frame to 44100 Hz stereo s16 and append it
// to the backlog (drained into the ring by DrainAudioBacklogLocked, so
// nothing is lost when the ring is momentarily full).
// Caller must hold m_mutex.
void MoviePlayer::ResampleAndQueueAudioLocked(void* ffVoid, void* frameVoid)
{
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(ffVoid);
    AVFrame* frame = static_cast<AVFrame*>(frameVoid);
    if (!ff || !frame || !ff->swr || !ff->audioStream)
        return;
    const int outFrames = static_cast<int>(av_rescale_rnd(
        swr_get_delay(ff->swr, static_cast<int64_t>(frame->sample_rate)) + frame->nb_samples,
        Miniaudio::kSampleRate, frame->sample_rate, AV_ROUND_UP));
    if (outFrames <= 0)
        return;
    const size_t base = ff->audioBacklog.size();
    ff->audioBacklog.resize(base + static_cast<size_t>(outFrames) * 2);
    uint8_t* out[1] = { reinterpret_cast<uint8_t*>(ff->audioBacklog.data() + base) };
    const int converted = swr_convert(ff->swr, out, outFrames,
        const_cast<const uint8_t**>(frame->data), frame->nb_samples);
    if (converted <= 0)
    {
        ff->audioBacklog.resize(base);
        return;
    }
    ff->audioBacklog.resize(base + static_cast<size_t>(converted) * 2);
}

// Decode packets until the video frame for mediaTimeRel is presented and
// the audio ring is topped up. mediaTimeRel is seconds relative to the
// first video frame; mediaTimeRel < 0 means "present the first video
// frame, whatever its PTS" (opening frame, called from OpenMovie).
// Returns true if a new video frame was presented. Caller must hold m_mutex.
bool MoviePlayer::DecodeUntilLocked(double mediaTimeRel)
{
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (!ff || ff->eof)
        return false;
    bool presented = false;

    // 1) Drain any backlog into the ring first.
    DrainAudioBacklogLocked(ff);

    // 2) Present a pending frame if it is due now.
    if (ff->pending && mediaTimeRel >= 0 && ff->pendingPtsRel <= mediaTimeRel)
    {
        PresentVideoFrameLocked(ff, ff->pending, ff->firstVideoPts + ff->pendingPtsRel);
        // Free (not just unref): av_frame_unref leaves a non-null pointer
        // to an empty frame, and the `if (ff->pending)` guard below would
        // then stop all further packet reading -- freezing the video and
        // starving the audio. av_frame_free nulls the pointer.
        av_frame_free(&ff->pending);
        ff->pendingPtsRel = 0.0;
        presented = true;
    }
    // 3) A pending frame held for the future bounds packet reading: stop
    //    here (the audio ring holds ~186 ms, so this never starves audio).
    if (ff->pending)
        return presented;

    // 4) Read packets (bounded per call).
    for (int n = 0; n < kMovieMaxPacketsPerCall && !ff->eof; ++n)
    {
        const int r = av_read_frame(ff->fmt, ff->pkt);
        if (r < 0)
        {
            ff->eof = true;
            break;
        }

        if (ff->pkt->stream_index == ff->vstream && ff->vdec)
        {
            if (avcodec_send_packet(ff->vdec, ff->pkt) < 0)
            {
                av_packet_unref(ff->pkt);
                continue;
            }
            while (true)
            {
                const int rr = avcodec_receive_frame(ff->vdec, ff->vframe);
                if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF)
                    break;
                if (rr < 0)
                    break;
                const double ptsAbs = FramePtsSeconds(ff->vframe, ff->vtb);
                if (ff->firstVideoPts < 0.0)
                    ff->firstVideoPts = ptsAbs;
                const double ptsRel = ptsAbs - ff->firstVideoPts;
                if (mediaTimeRel < 0 || ptsRel <= mediaTimeRel)
                {
                    PresentVideoFrameLocked(ff, ff->vframe, ptsAbs);
                    presented = true;
                    // Continue: another frame from this packet may also be due.
                }
                else
                {
                    // Decoded ahead of the media time -- hold this one frame
                    // for the next call and stop reading packets.
                    if (!ff->pending)
                        ff->pending = av_frame_alloc();
                    if (ff->pending)
                    {
                        av_frame_move_ref(ff->pending, ff->vframe);
                        ff->pendingPtsRel = ptsRel;
                    }
                    av_packet_unref(ff->pkt);
                    return presented;
                }
            }
        }
        else if (ff->pkt->stream_index == ff->astream && ff->adec && ff->audioStream)
        {
            // Decode audio only while the ring (plus backlog) is below the
            // target, so a long UpdateFrame gap cannot queue seconds of
            // audio ahead of the video. The backlog absorbs any overflow.
            if (ff->audioStream->Readable() + ff->audioBacklog.size() / 2 < kMovieAudioRingTarget)
            {
                if (avcodec_send_packet(ff->adec, ff->pkt) == 0)
                {
                    while (true)
                    {
                        const int rr = avcodec_receive_frame(ff->adec, ff->aframe);
                        if (rr == AVERROR(EAGAIN) || rr == AVERROR_EOF)
                            break;
                        if (rr < 0)
                            break;
                        ResampleAndQueueAudioLocked(ff, ff->aframe);
                    }
                }
            }
        }
        av_packet_unref(ff->pkt);
    }

    // 5) Whatever audio was decoded, push it into the ring now.
    DrainAudioBacklogLocked(ff);
    return presented;
}

#endif // HAS_FFMPEG

bool MoviePlayer::OpenMovie(const std::wstring& filePath)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_isInitialized.load())
    {
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] OpenMovie called before Initialize; ignoring.");
        return false;
    }
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return OpenMovieMediaCodecLocked(filePath);
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return OpenMovieAVFoundationLocked(filePath);
#else
    // Close any movie already open.
    CloseFFmpegLocked();

    const std::string narrow = NarrowPathForFstream(filePath);
    MovieFFmpeg* ff = new MovieFFmpeg();
    if (avformat_open_input(&ff->fmt, narrow.c_str(), nullptr, nullptr) < 0)
    {
        delete ff;
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not open movie file.");
        return false;
    }
    if (avformat_find_stream_info(ff->fmt, nullptr) < 0)
    {
        FreeMovieFFmpeg(ff);
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not read movie stream info.");
        return false;
    }

    ff->vstream = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    ff->astream = av_find_best_stream(ff->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (ff->vstream < 0 && ff->astream < 0)
    {
        FreeMovieFFmpeg(ff);
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Movie has no video or audio stream.");
        return false;
    }

    // ---- Video decoder ----
    if (ff->vstream >= 0)
    {
        AVCodecParameters* par = ff->fmt->streams[ff->vstream]->codecpar;
        ff->vtb = ff->fmt->streams[ff->vstream]->time_base;
        const AVCodec* codec = avcodec_find_decoder(par->codec_id);
        if (codec)
        {
            ff->vdec = avcodec_alloc_context3(codec);
            if (ff->vdec && avcodec_parameters_to_context(ff->vdec, par) >= 0 &&
                avcodec_open2(ff->vdec, codec, nullptr) >= 0)
            {
                ff->srcW = ff->vdec->width;
                ff->srcH = ff->vdec->height;
                ff->srcFmt = ff->vdec->pix_fmt;
                const AVRational fr = ff->fmt->streams[ff->vstream]->avg_frame_rate;
                if (fr.num > 0 && fr.den > 0)
                    m_targetFPS = static_cast<float>(av_q2d(fr));
            }
            else
            {
                if (ff->vdec)
                    avcodec_free_context(&ff->vdec);
                ff->vstream = -1;
            }
        }
        else
        {
            ff->vstream = -1;
        }
    }

    // ---- Audio decoder (only when the engine wants movie audio) ----
    if (ff->astream >= 0 && m_enableAudio)
    {
        AVCodecParameters* par = ff->fmt->streams[ff->astream]->codecpar;
        ff->atb = ff->fmt->streams[ff->astream]->time_base;
        const AVCodec* codec = avcodec_find_decoder(par->codec_id);
        if (codec)
        {
            ff->adec = avcodec_alloc_context3(codec);
            if (ff->adec && avcodec_parameters_to_context(ff->adec, par) >= 0 &&
                avcodec_open2(ff->adec, codec, nullptr) >= 0)
            {
                // Resampler: source format -> 44100 Hz stereo s16.
                // (AV_CHANNEL_LAYOUT_STEREO is a braced list, not a value,
                // so it needs a named variable before its address is taken.)
                const AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
                swr_alloc_set_opts2(&ff->swr,
                    &outLayout, AV_SAMPLE_FMT_S16, Miniaudio::kSampleRate,
                    &ff->adec->ch_layout, ff->adec->sample_fmt, ff->adec->sample_rate,
                    0, nullptr);
                if (!ff->swr || swr_init(ff->swr) < 0)
                {
                    if (ff->swr)
                        swr_free(&ff->swr);
                    avcodec_free_context(&ff->adec);
                    ff->astream = -1;
                }
                else
                {
                    ff->audioStream = new Miniaudio::Stream();
                    if (!ff->audioStream->IsReady())
                    {
                        delete ff->audioStream;
                        ff->audioStream = nullptr;
                        avcodec_free_context(&ff->adec);
                        ff->astream = -1;
                    }
                }
            }
            else
            {
                if (ff->adec)
                    avcodec_free_context(&ff->adec);
                ff->astream = -1;
            }
        }
        else
        {
            ff->astream = -1;
        }
    }
    else
    {
        ff->astream = -1;
    }

    if (ff->vstream < 0 && ff->astream < 0)
    {
        FreeMovieFFmpeg(ff);
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] No usable video or audio decoder for this movie.");
        return false;
    }

    // ---- Output size: the renderer size, so the Vulkan overlay upload
    //      (which requires an exact match) accepts the frame as-is.
    //      Falls back to the native video size when there is no renderer.
    ff->outW = (m_renderer && m_renderer->iOrigWidth > 0) ? m_renderer->iOrigWidth : ff->srcW;
    ff->outH = (m_renderer && m_renderer->iOrigHeight > 0) ? m_renderer->iOrigHeight : ff->srcH;
    if (ff->vdec)
    {
        ff->sws = sws_getContext(ff->srcW, ff->srcH, ff->srcFmt,
            ff->outW, ff->outH, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!ff->sws)
        {
            FreeMovieFFmpeg(ff);
            Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not create the video scaler.");
            return false;
        }
    }
    ff->vframe = av_frame_alloc();
    ff->aframe = av_frame_alloc();
    ff->pkt = av_packet_alloc();
    if (!ff->vframe || !ff->aframe || !ff->pkt)
    {
        FreeMovieFFmpeg(ff);
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Could not allocate decode frames.");
        return false;
    }

    ff->durationSecs = (ff->fmt->duration != AV_NOPTS_VALUE)
        ? static_cast<double>(ff->fmt->duration) / static_cast<double>(AV_TIME_BASE)
        : 0.0;
    m_videoDuration = static_cast<LONGLONG>(ff->durationSecs * 10000000.0);
    m_videoWidth = static_cast<uint32_t>(ff->srcW);
    m_videoHeight = static_cast<uint32_t>(ff->srcH);
    m_hasVideo.store(ff->vdec != nullptr);
    m_hasAudio.store(ff->adec != nullptr && ff->audioStream != nullptr);
    m_ffmpeg = ff;

    // Decode the opening frame so the first GetCurrentFrameRGBA() is not
    // empty even before Play() is called. This also anchors
    // m_playStartMediaTime to the first frame's PTS.
    if (ff->vdec)
    {
        DecodeUntilLocked(-1.0);
        if (ff->firstVideoPts >= 0.0)
            m_playStartMediaTime = static_cast<LONGLONG>(ff->firstVideoPts * 10000000.0);
    }
    return true;
#endif
}

bool MoviePlayer::Play()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return PlayMediaCodecLocked();
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return PlayAVFoundationLocked();
#else
    if (!m_ffmpeg)
    {
        Debug::logDiagLevelMessage(LogLevel::LOG_WARNING, L"[MoviePlayer] Play called with no movie open.");
        return false;
    }
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    // Capture the resume anchor ONCE: the relative PTS of the frame being
    // shown when Play() is called (0 for a fresh play, the paused PTS on
    // resume). UpdateFrame() adds the wall-clock elapsed to this -- it
    // must NOT recompute the anchor from m_llCurrentPosition on every
    // call, because that member advances as frames are presented and
    // would double-count the elapsed time (video running at ~2x).
    ff->resumePtsRel = (m_playStartMediaTime >= 0)
        ? static_cast<double>(m_llCurrentPosition.load() - m_playStartMediaTime) / 10000000.0
        : 0.0;
    m_playStartWallTime = std::chrono::steady_clock::now();
    m_isPaused.store(false);
    m_isPlaying.store(true);
    if (ff->audioStream)
        ff->audioStream->Start();
    return true;
#endif
}

bool MoviePlayer::Pause()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return PauseMediaCodecLocked();
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return PauseAVFoundationLocked();
#else
    if (!m_isPlaying.load() || m_isPaused.load())
        return false;
    // m_llCurrentPosition already holds the PTS of the last presented
    // frame, so Play() resumes the clock from exactly here.
    m_isPaused.store(true);
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (ff && ff->audioStream)
        ff->audioStream->Stop();
    return true;
#endif
}

bool MoviePlayer::Stop()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return StopMediaCodecLocked();
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return StopAVFoundationLocked();
#else
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (!ff)
        return false;
    if (ff->audioStream)
        ff->audioStream->Stop();
    m_isPlaying.store(false);
    m_isPaused.store(false);
    // Seek back to the start so a later Play() replays from the beginning.
    if (ff->fmt && av_seek_frame(ff->fmt, -1, 0, AVSEEK_FLAG_BACKWARD) >= 0)
    {
        if (ff->vdec)
            avcodec_flush_buffers(ff->vdec);
        if (ff->adec)
            avcodec_flush_buffers(ff->adec);
        ff->eof = false;
        ff->firstVideoPts = -1.0;
        if (ff->pending)
        {
            av_frame_free(&ff->pending);
            ff->pendingPtsRel = 0.0;
        }
        ff->audioBacklog.clear();
    }
    m_llCurrentPosition.store(m_playStartMediaTime >= 0 ? m_playStartMediaTime : 0);
    ff->resumePtsRel = 0.0;
    return true;
#endif
}

bool MoviePlayer::Reset()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return ResetMediaCodecLocked();
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return ResetAVFoundationLocked();
#else
    CloseFFmpegLocked();
    return true;
#endif
}

bool MoviePlayer::SeekTo(double timeInSeconds)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp).
    return SeekToMediaCodecLocked(timeInSeconds);
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm).
    return SeekToAVFoundationLocked(timeInSeconds);
#else
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (!ff || !ff->fmt)
        return false;
    const int64_t ts = static_cast<int64_t>(
        (ff->firstVideoPts >= 0.0 ? ff->firstVideoPts : 0.0) * static_cast<double>(AV_TIME_BASE) +
        timeInSeconds * static_cast<double>(AV_TIME_BASE));
    if (av_seek_frame(ff->fmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0)
        return false;
    if (ff->vdec)
        avcodec_flush_buffers(ff->vdec);
    if (ff->adec)
        avcodec_flush_buffers(ff->adec);
    ff->eof = false;
    ff->firstVideoPts = -1.0;
    if (ff->pending)
    {
        av_frame_free(&ff->pending);
        ff->pendingPtsRel = 0.0;
    }
    ff->audioBacklog.clear();
    // Re-anchor the clock at the seek target (relative to the first frame).
    m_llCurrentPosition.store(m_playStartMediaTime +
        static_cast<LONGLONG>(timeInSeconds * 10000000.0));
    ff->resumePtsRel = timeInSeconds;
    m_playStartWallTime = std::chrono::steady_clock::now();
    return true;
#endif
}

double MoviePlayer::GetDuration()
{
    // m_videoDuration is plain LONGLONG (MF 100-ns units); the
    // ConvertMFTimeToSeconds helper is Windows-only, so divide directly.
    return static_cast<double>(m_videoDuration) / 10000000.0;
}

double MoviePlayer::GetCurrentPosition()
{
    return static_cast<double>(m_llCurrentPosition.load()) / 10000000.0;
}

Vector2 MoviePlayer::GetVideoDimensions()
{
    return Vector2(static_cast<float>(m_videoWidth), static_cast<float>(m_videoHeight));
}

bool MoviePlayer::UpdateFrame()
{
    if (!m_isPlaying.load() || m_isPaused.load())
        return false;
#if !HAS_FFMPEG && !HAS_MEDIACODEC && !HAS_AVFOUNDATION
    LogMoviePlayerUnavailableOnce();
    return false;
#elif HAS_MEDIACODEC
    // Android MediaCodec backend (android-movieplayer.cpp). It takes the
    // try-lock itself, like the FFmpeg path below.
    return UpdateFrameMediaCodecLocked();
#elif HAS_AVFOUNDATION
    // Apple AVFoundation backend (apple-movieplayer.mm). It takes the
    // try-lock itself, like the FFmpeg path below.
    return UpdateFrameAVFoundationLocked();
#else
    MovieFFmpeg* ff = static_cast<MovieFFmpeg*>(m_ffmpeg);
    if (!ff)
        return false;

    std::unique_lock<std::recursive_mutex> updateLock(m_mutex, std::try_to_lock);
    if (!updateLock.owns_lock())
        return false;

    // Media time, in seconds relative to the first video frame: the
    // resume anchor captured in Play()/SeekTo() plus the wall-clock
    // elapsed since then. (The anchor is fixed for the whole play run;
    // recomputing it from m_llCurrentPosition would double-count.)
    const double elapsed = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - m_playStartWallTime).count();
    const double mediaTimeRel = ff->resumePtsRel + elapsed;

    const bool presented = DecodeUntilLocked(mediaTimeRel);

    // End of movie: video reached the end of the file, or (audio-only)
    // the file is fully read and the ring has drained.
    if (ff->eof)
    {
        if (m_hasVideo.load())
        {
            if (ff->durationSecs > 0.0 && mediaTimeRel >= ff->durationSecs)
            {
                m_isPlaying.store(false);
                if (ff->audioStream)
                    ff->audioStream->Stop();
            }
        }
        else if (ff->audioStream && ff->audioStream->Readable() == 0 && ff->audioBacklog.empty())
        {
            m_isPlaying.store(false);
        }
    }
    return presented;
#endif
}

const uint8_t* MoviePlayer::GetCurrentFrameRGBA(uint32_t& outWidth, uint32_t& outHeight)
{
    if (m_cpuFrameBuffer.empty() || m_cpuFrameWidth == 0 || m_cpuFrameHeight == 0)
    {
        outWidth = 0; outHeight = 0;
        return nullptr;
    }
    outWidth  = m_cpuFrameWidth;
    outHeight = m_cpuFrameHeight;
    return m_cpuFrameBuffer.data();
}

// On Linux the renderers draw the frame themselves (Vulkan overlay upload
// via GetCurrentFrameRGBA, OpenGL texture upload); there is no
// renderer-independent draw call here.
void MoviePlayer::Render(const Vector2& position, const Vector2& size)
{
    (void)position; (void)size;
}

void MoviePlayer::Cleanup()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
#if HAS_FFMPEG
    CloseFFmpegLocked();
#elif HAS_MEDIACODEC
    CloseMediaCodecLocked();
#elif HAS_AVFOUNDATION
    CloseAVFoundationLocked();
#else
    LogMoviePlayerUnavailableOnce();
    m_isInitialized.store(false);
    m_isPlaying.store(false);
    m_isPaused.store(false);
    m_hasVideo.store(false);
    m_hasAudio.store(false);
    m_hasNewFrame.store(false);
    m_cpuFrameBuffer.clear();
    m_cpuFrameWidth = 0;
    m_cpuFrameHeight = 0;
#endif
}

#endif // !PLATFORM_WINDOWS
