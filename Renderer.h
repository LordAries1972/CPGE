/* -------------------------------------------------------------------------------
   RENDERER SYSTEM FLOW DIAGRAM
   -------------------------------------------------------------------------------
   Purpose:
       Compiles all platform-valid rendering backends and selects one at runtime
       via config.myConfig.rendererType, allowing the user to switch renderer
       from the in-game Video settings panel without recompiling.

   -------------------------------------------------------------------------------
   COMPILE-TIME DEFINES (from Includes.h) — ALL valid for the platform are defined:

       Windows:       __USE_DIRECTX_11__  __USE_DIRECTX_12__  __USE_OPENGL__  __USE_VULKAN__
       Linux/Android: __USE_OPENGL__  __USE_VULKAN__
       iOS/macOS:     __USE_OPENGL__  __USE_METAL__

   -------------------------------------------------------------------------------
   RUNTIME SELECTION (config.myConfig.rendererType):

       Windows:       0=DirectX 11 (default)  1=DirectX 12  2=OpenGL  3=Vulkan
       Linux/Android: 0=OpenGL (default)       1=Vulkan
       iOS/macOS:     0=OpenGL (default)       1=Metal

   RendererFactory.cpp reads this value, validates it via
   Configuration::ValidateRendererForPlatform(), and instantiates the correct
   subclass. A restart is required for the change to take effect.

   -------------------------------------------------------------------------------
   INSTANTIATION FLOW (RendererFactory.cpp):

       const int t = Configuration::ValidateRendererForPlatform(config.myConfig.rendererType);
       switch (t) {
           case 0: renderer = std::make_shared<DX11Renderer>();   break;  // Windows
           case 1: renderer = std::make_shared<DX12Renderer>();   break;  // Windows
           case 2: renderer = std::make_shared<OpenGLRenderer>(); break;  // Windows
           case 3: renderer = std::make_shared<VulkanRenderer>(); break;  // Windows
           case 1: renderer = std::make_shared<MetalRenderer>();  break;  // iOS/macOS
       }

   // NOTE (2 Dec 2026): the Metal case is 1, not 4 — the runtime table
   // above (iOS/macOS 1=Metal), Configuration::ValidateRendererForPlatform()
   // (returns 1 for Metal on Apple) and RendererFactory.cpp (case 1, gated
   // by IsMetalSupported()) all agree on 1; the diagram previously said 4.

   -------------------------------------------------------------------------------
   CLASS RELATIONSHIP DIAGRAM:

                      (Interface)
                      +---------------------+
                      |      Renderer       |<----------------------------+
                      +---------------------+                             |
                      | + virtual Init()    |                             |
                      | + virtual Draw()    |                             |
                      | + ...               |                             |
                      +---------------------+                             |
                               ^                                          |
                               |                                          |
           +-------------------+-------------------+----------------------+-----------------+
           |                   |                   |                      |                 |
+-------------------+ +------------------+ +--------------------+ +-------------------+ +------------------+
| DX11Renderer      | | DX12Renderer     | | OpenGLRenderer     | | VulkanRenderer    | | FutureRenderer   |
+-------------------+ +------------------+ +--------------------+ +-------------------+ +------------------+
| Overrides Init()  | | Overrides Init() | | Overrides Init()   | | Overrides Init()  | | Overrides Init() |
| Overrides Draw()  | | Overrides Draw() | | Overrides Draw()   | | Overrides Draw()  | | Overrides Draw() |
| Uses D3D11        | | Uses D3D12       | | Uses OpenGL        | | Uses Vulkan       | | Uses CustomAPI   |
+-------------------+ +------------------+ +--------------------+ +-------------------+ +------------------+

   -------------------------------------------------------------------------------
   ENGINE USE CASE:

       When first initialising, the engine does NOT know what renderer type is being used.

       Base Calls that are used:
           renderer->Initialize(...);
           renderer->RenderFrame();         <= Can run independently or as a thread.
           renderer->Resize(w, h);
           renderer->Cleanup();
           renderer->StartRendererThreads();
           renderer->SetFullExclusive(width, height);
           renderer->Cleanup();

       The actual implementation is resolved at runtime via polymorphism.

   -------------------------------------------------------------------------------
   BENEFITS:

       * Clean interface-based design
       * Easily extensible for new backends
       * Keeps engine code renderer-agnostic
       * Compile-time selection = minimal runtime overhead
------------------------------------------------------------------------------- */
#pragma once

#include "Includes.h"
#include "Vectors.h"
#include "Color.h"
#include "Debug.h"
#include "Configuration.h"
#include "RenderAngle.h"                                                        // Video tab "Render Angle" (canvas + rotate pass)
#include <chrono>
#include <memory>

#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    #include "DXCamera.h"
#elif defined(__USE_OPENGL__)
    #include "OpenGLCamera.h"
#elif defined(__USE_VULKAN__)
    #include "VulkanCamera.h"
#elif defined(__USE_VULKAN__)
    #include "VulkanCamera.h"
#elif defined(__USE_METAL__)
    #include "METALCamera.h"
#endif

// Uncomment this line if Renderer is to be a 
// separate tasking thread
#define RENDERER_IS_THREAD // Threading is now the primary way, soon to be removed!

const int MAX_SCREEN_MONITORS = 4;
const bool USE_FPS_DISPLAY   = true;
const bool USE_RENDERER_INFO = true;    // Bottom-right renderer name + version overlay; set false to hide

// Starting Positions for SCENE_GAMETITLE
const XMFLOAT3 gtStarOrigin(0.0f, 0.0f, 0.0f);              // Ending/Starting Origin point for the starfield FX on the title screen — matches DX11/Vulkan exactly, OpenGL is adjusted in code to match the same view
const XMFLOAT3 gtCameraStart(-0.24f, -0.099f, -3.59f);              // Starting position for title screen camera — matches DX11/Vulkan exactly, OpenGL is adjusted in code to match the same view
const XMFLOAT2 gtStartPY(0.4175f, -0.21f);                            // Starting pitch/yaw for title screen camera — matches DX11/Vulkan exactly, OpenGL is adjusted in code to match the same view

// Screen-mode enumeration structs — shared by all renderer backends.
struct AvailModes {
    bool InUse;
    int iWidth;
    int iHeight;
    int iBPP;
    int iRefreshRate;
    int iMonitor;
    int iNumerator;
    int iDenominator;
    int iScaling;
    int iScanLineOrdering;
};

struct AvailScreenModes {
    int iAdapter = 0;
    std::vector<AvailModes> modes;
};

// Maximum number of 2D image objects that can be queued for rendering 
// in a single frame
const int MAX_2D_IMG_QUEUE_OBJS = 256;  

const LPCWSTR FontName = L"Segoe UI";

const int MAX_RENDER_OPERATIONS = 4096;

enum class RendererType
{
	RT_NOT_INITIALIZED,
    RT_DirectX11,
	RT_DirectX12,
	RT_OpenGL,
	RT_Vulkan,
	RT_Metal,
};

// Display mode for the renderer window.
// Values intentionally match config.myConfig.displayMode (0/1/2).
enum class DisplayMode
{
    Windowed             = 0,   // Normal window with title bar
    BorderlessFullscreen = 1,   // WS_POPUP covering the full monitor — recommended default on Windows 10/11
    ExclusiveFullscreen  = 2,   // DXGI exclusive fullscreen — legacy/compatibility mode
};

//------------------------------------------
// Render Object Enums
//------------------------------------------
enum class BlitObj2DType : int {
    OBJTYPE_NONE = 0,
    OBJTYPE_PLAYER,
    OBJTYPE_ENEMY,
    OBJTYPE_ENEMY_BULLET,
    OBJTYPE_FULL_BACKGROUND,
    OBJTYPE_PLAYER_BULLET,
    OBJTYPE_NEUTRAL,
    OBJTYPE_EXPLOSION,
    OBJTYPE_TEXT,
    OBJTYPE_GAMEOBJECT_FLOOR,
    OBJTYPE_GAMEOBJECT_WALL,
    OBJTYPE_GAMEOBJECT_CEILING,
    OBJTYPE_GAMEOBJECT_DOOR,
    OBJTYPE_GAMEOBJECT_KEY,
    OBJTYPE_GAMEOBJECT_HEAL,
    OBJTYPE_GAMEOBJECT_WEAPON,
    OBJTYPE_GAMEOBJECT_WINDOW,
    OBJTYPE_GAMEOBJECT_BOSS,
    OBJTYPE_GAMEOBJECT_BUTTON,
    OBJTYPE_GAMEOBJECT_SWITCH,
    OBJTYPE_GAMEOBJECT_SCROLLBAR,
    OBJTYPE_PROGRESSBAR
};

enum class CanBlitType : int {
    CAN_BLIT_SINGLE = 0,
    CAN_BLIT_MULTI
};

enum class BlitPhaseLevel : int {
    PHASE_LEVEL_1 = 1,
    PHASE_LEVEL_2,
    PHASE_LEVEL_3,
    PHASE_LEVEL_4,
    PHASE_LEVEL_5
};

enum class BlitObj2DIndexType : int {
    NONE = -1,
    BLIT_ALWAYS_CURSOR = 0,
    BG_INTRO = 1,
    BG_LOADER_CIRCLE = 2,
    IMG_WINFRAME1 = 3,
    IMG_BUTTONUP1 = 4,
    IMG_BTNCLOSEUP1 = 5,
    IMG_BEVEL1 = 6,
    IMG_TITLEBAR1 = 7,
    IMG_TITLEBAR1HL = 8,
    IMG_SPLASH1 = 9,
    IMG_GAMEINTRO1 = 10,
    IMG_TITLEBAR2 = 11,
    IMG_WINBODY2 = 12,
    IMG_BUTTON2UP = 13,
    IMG_BUTTON2DOWN = 14,
    IMG_COMPANYLOGO = 15,
    IMG_TAB_RED = 16,
    IMG_TAB_GUNMETALGRAY = 17,
    IMG_LOADING = 18,
    // Game title image — always at index 19 in texFilename[] and for 
    // demonstration purposes only, not used in the real purpose of the 
    // engine itself. This is a TSOO project-only image and stops here!
    IMG_TSOO = 19,

    // Generic tileset atlas image for the 2D Tile Map Scroller (FXManager).
    // A single image containing a grid of same-size tiles, indexed by
    // Blit2DAtlasTile()'s tileIndex parameter (row-major, tiles-per-row
    // derived from the atlas bitmap width / tile width).
    IMG_TILESET1 = 20,

};

struct BlitObj2DDetails
{
    BlitObj2DIndexType iBlitID;				            // The File Index of object to blit.
    int iBlitX;											// The X position to blit the object to.
    int iBlitY;

    int iWidth;											// The Width of the object to blit.
    int iHeight;										// The Height of the object to blit.
    bool bAnimates;										// Does this object animate?
    bool bIsCollidable;									// Is this object collidable?
    int iFrameIndex;									// The current frame index of the object.
};

struct GFXObjQueue
{
    bool bInUse;										// Is this object in use?
    CanBlitType BlitType;				 	            // Can this object be blitted multiple times or just once, and once only, which means in the queue as well?
    BlitPhaseLevel BlitPhase;				            // AT what phase level the object should be rendered .. The Higher the Phase, the later the render to screen.
    BlitObj2DType BlitObjType;				            // What kind of object is this? Player, Game Object?, Text? etc.
    BlitObj2DDetails BlitObjDetails;			        // The details of the object to blit.
};

struct structRenderQueue
{
    bool InUse;
    LONGLONG timestamp;                                 // Time stamp when this item was added to the Render queue.
    bool IsDX2DOperation;                               // If true, this is a 2D Render operation.
    bool IsDX3DOperation;                               // If true, this is a 3D Render operation.
};

struct OSDetails
{
    struct OSPlatform
    {
		bool isWindows = false;                         // Is this Windows?
        bool isLinux = false;                           // Is this Linux?
		bool isMacOS = false;                           // Is this MacOS?
		bool isAndroid = false;                         // Is this Android phone?
		bool isIOS = false;                             // Is this iOS phone?
    };

	OSPlatform Platform;                                // The platform this OS is running on.
    std::wstring OSName;                                // The name of the Operating System.
    std::wstring OSVersion;                             // The version of the Operating System.
    std::wstring OSBuild;                               // The build number of the Operating System.
    std::wstring OSArchitecture;                        // The architecture of the Operating System (e.g., x64, ARM64).
    std::wstring OSManufacturer;                        // The manufacturer of the Operating System.
    std::wstring OSServicePack;                         // The service pack of the Operating System, if any.
};

// Font attributes for styled text rendering (bold, italic, underline, strikethrough).
// Used by FXManager TextFadeInOut and any styled text calls across all platforms.
// Platform font name guidance:
//   Windows         : "Segoe UI"      (DirectWrite)
//   Linux           : "Sans"          (fontconfig / Pango)
//   Android         : "Roboto"        (system sans-serif)
//   macOS / iOS     : "Helvetica Neue" or "SF Pro Text" (CoreText)
struct TextRenderStyle {
    std::wstring fontName      = L"Arial";
    float        fontSize      = 16.0f;
    bool         bold          = false;
    bool         italic        = false;
    bool         underline     = false;
    bool         strikethrough = false;
    bool         centered      = false;  // True = horizontally centred across the full render-target width
};

class Renderer {
/* /--------------------------------------------------------\
 Your public base declarations go here!
 Remember, your function declarations are to be 
 of virtual as this is the base Renderer
 abstract class.  Your derived classes ie (DX11Renderer, 
 DX12Renderer, OpenGLRenderer, VulkanRenderer etc) will
 override these functions as needed.
 \--------------------------------------------------------/
*/

public:
    std::atomic<bool> bIsInitialized{ false };
    std::atomic<bool> bIsDestroyed{ false };
    std::atomic<bool> bHasCleanedUp{ false };
    std::atomic<bool> IsWindowMode{ true };
    std::atomic<bool> bIsMinimized{ false };

    // Default toggle flag for displaying models in Wireframe mode.
    // In Runtime, use the F2 key to toggle status.
    bool bWireframeMode = false;

    // F12 runtime toggle: show/hide debug overlay (FPS, camera coords, etc.)
    // Persisted in GameConfig.cfg as "showDebugInfo".
    bool bDebugOSDActive = false;
    std::chrono::steady_clock::time_point debugOSDStartTime;

    // Where the last completed frame spent its time on the render thread, in milliseconds (all builds; read by the
    // vector profiler).  Only the Vulkan render loop fills it in; elsewhere every value stays 0.
    struct RenderStageTimes {
        float pace = 0.0f;      // frame pacer sleep (spare time: large means the frame is cheap)
        float fence = 0.0f;     // waiting for the GPU to finish the previous use of this frame slot
        float acquire = 0.0f;   // waiting for a swap chain image
        float overlay = 0.0f;   // 2D layer: begin, scene drawing (includes the game's overlay callback), end
        float upload = 0.0f;    // copying the 2D layer to the GPU (DirectX 12: video capture while recording)
        float record = 0.0f;    // command recording (3D, composites, queued 2D)
        float submit = 0.0f;    // queue submit
        float present = 0.0f;   // present (plus screen capture while recording)
    };
    const RenderStageTimes& LastStageTimes() const { return m_stageTimes; }

    #if defined(_DEBUG)
    // F12 timing capture for renderer performance investigations.  The render
    // thread writes samples only while this flag is enabled; the keyboard thread
    // toggles it and dumps the last 25 frames through Debug::logDebugMessage().
    struct RenderTimingSample {
        uint32_t frameNumber = 0;
        double totalMs = 0.0;
        double waitPreviousMs = 0.0;
        double resetMs = 0.0;
        double backgroundPrePassMs = 0.0;
        double commandRecordMs = 0.0;
        double execute3DMs = 0.0;
        double d2dOverlayMs = 0.0;
        double presentMs = 0.0;
        double moveNextMs = 0.0;
        bool backgroundPrePass = false;
        bool d2dAvailable = false;
        bool screenRecorderActive = false;

        // GPU-side pass times (D3D12 timestamp queries; DX12 only, zero/invalid elsewhere).  The values belong to
        // the frame that last used this frame-context slot (FrameCount frames earlier), since a frame's GPU
        // work is only readable once its fence has completed.  CPU "present" absorbs whatever the GPU is late by,
        // so these are what actually separates GPU-bound from CPU-bound.
        bool   gpuValid = false;
        double gpuTotalMs = 0.0;
        double gpuBackdropMs = 0.0;
        double gpuShadowsMs = 0.0;
        double gpuReflectionsMs = 0.0;
        double gpuModelsMs = 0.0;
        double gpuTsooMs = 0.0;
        double gpuOverlayMs = 0.0;
    };

    static constexpr uint32_t TIMING_CAPTURE_FRAME_COUNT = 25;
    std::atomic<bool> bTimingCaptureActive{ false };
    bool bTimingOSDActive = false;
    std::wstring timingOSDMessage;
    std::chrono::steady_clock::time_point timingOSDStartTime;

    bool IsTimingCaptureActive() const
    {
        return bTimingCaptureActive.load(std::memory_order_relaxed);
    }

    void ToggleTimingCapture()
    {
        if (IsTimingCaptureActive())
            EndTimingCaptureAndLog();
        else
            BeginTimingCapture();
    }

    void BeginTimingCapture()
    {
        {
            std::lock_guard<std::mutex> lock(m_timingCaptureMutex);
            m_timingWriteIndex = 0;
            m_timingSampleCount = 0;
            m_timingFrameCounter = 0;
            for (auto& sample : m_timingSamples)
                sample = RenderTimingSample{};
        }

        bTimingCaptureActive.store(true, std::memory_order_release);
        timingOSDMessage = L"=> Timing Performance: MONITORING";
        timingOSDStartTime = std::chrono::steady_clock::now();
        bTimingOSDActive = true;
        Debug::logDebugMessage(LogLevel::LOG_DEBUG,
            L"[Renderer Timing] Monitoring enabled. Capturing last %u frames.",
            TIMING_CAPTURE_FRAME_COUNT);
    }

    void EndTimingCaptureAndLog()
    {
        bTimingCaptureActive.store(false, std::memory_order_release);
        timingOSDMessage = L"=> Timing Performance: OFF - details logged";
        timingOSDStartTime = std::chrono::steady_clock::now();
        bTimingOSDActive = true;

        std::array<RenderTimingSample, TIMING_CAPTURE_FRAME_COUNT> samples = {};
        uint32_t count = 0;
        {
            std::lock_guard<std::mutex> lock(m_timingCaptureMutex);
            count = m_timingSampleCount;
            const uint32_t first = (m_timingSampleCount == TIMING_CAPTURE_FRAME_COUNT)
                ? m_timingWriteIndex
                : 0;

            for (uint32_t i = 0; i < count; ++i)
                samples[i] = m_timingSamples[(first + i) % TIMING_CAPTURE_FRAME_COUNT];
        }

        Debug::logDebugMessage(LogLevel::LOG_DEBUG,
            L"[Renderer Timing] Monitoring disabled. Dumping %u captured frame(s).",
            count);

        if (count == 0)
        {
            Debug::logDebugMessage(LogLevel::LOG_DEBUG,
                L"[Renderer Timing] No frame timing samples were captured.");
            return;
        }

        double avgTotal = 0.0;
        double avgWait = 0.0;
        double avgRecord = 0.0;
        double avgExecute = 0.0;
        double avgD2D = 0.0;
        double avgPresent = 0.0;
        double avgGpuTotal = 0.0, avgGpuBackdrop = 0.0, avgGpuShadows = 0.0, avgGpuRefl = 0.0;
        double avgGpuModels = 0.0, avgGpuTsoo = 0.0, avgGpuOverlay = 0.0;
        uint32_t gpuCount = 0;

        for (uint32_t i = 0; i < count; ++i)
        {
            const RenderTimingSample& s = samples[i];
            avgTotal += s.totalMs;
            avgWait += s.waitPreviousMs;
            avgRecord += s.commandRecordMs;
            avgExecute += s.execute3DMs;
            avgD2D += s.d2dOverlayMs;
            avgPresent += s.presentMs;

            Debug::logDebugMessage(LogLevel::LOG_DEBUG,
                L"[Renderer Timing] Frame %u: total=%.3fms waitPrev=%.3f reset=%.3f bgPre=%.3f record3D=%.3f exec3D=%.3f d2d=%.3f present=%.3f moveNext=%.3f flags(bg=%d d2d=%d rec=%d)",
                s.frameNumber,
                s.totalMs,
                s.waitPreviousMs,
                s.resetMs,
                s.backgroundPrePassMs,
                s.commandRecordMs,
                s.execute3DMs,
                s.d2dOverlayMs,
                s.presentMs,
                s.moveNextMs,
                s.backgroundPrePass ? 1 : 0,
                s.d2dAvailable ? 1 : 0,
                s.screenRecorderActive ? 1 : 0);

            if (s.gpuValid)
            {
                ++gpuCount;
                avgGpuTotal += s.gpuTotalMs;       avgGpuBackdrop += s.gpuBackdropMs; avgGpuShadows += s.gpuShadowsMs;
                avgGpuRefl += s.gpuReflectionsMs;  avgGpuModels += s.gpuModelsMs;     avgGpuTsoo += s.gpuTsooMs;
                avgGpuOverlay += s.gpuOverlayMs;

                Debug::logDebugMessage(LogLevel::LOG_DEBUG,
                    L"[Renderer Timing]   GPU (frame %u, 3 frames behind): total=%.3fms backdrop=%.3f shadows=%.3f reflections=%.3f models=%.3f tsoo=%.3f overlay=%.3f",
                    s.frameNumber, s.gpuTotalMs, s.gpuBackdropMs, s.gpuShadowsMs, s.gpuReflectionsMs,
                    s.gpuModelsMs, s.gpuTsooMs, s.gpuOverlayMs);
            }
        }

        const double invCount = 1.0 / static_cast<double>(count);
        Debug::logDebugMessage(LogLevel::LOG_DEBUG,
            L"[Renderer Timing] Average over %u frame(s): total=%.3fms waitPrev=%.3f record3D=%.3f exec3D=%.3f d2d=%.3f present=%.3f",
            count,
            avgTotal * invCount,
            avgWait * invCount,
            avgRecord * invCount,
            avgExecute * invCount,
            avgD2D * invCount,
            avgPresent * invCount);

        if (gpuCount > 0)
        {
            const double invGpu = 1.0 / static_cast<double>(gpuCount);
            Debug::logDebugMessage(LogLevel::LOG_DEBUG,
                L"[Renderer Timing] GPU average over %u frame(s): total=%.3fms backdrop=%.3f shadows=%.3f reflections=%.3f models=%.3f tsoo=%.3f overlay=%.3f",
                gpuCount,
                avgGpuTotal * invGpu, avgGpuBackdrop * invGpu, avgGpuShadows * invGpu, avgGpuRefl * invGpu,
                avgGpuModels * invGpu, avgGpuTsoo * invGpu, avgGpuOverlay * invGpu);
        }
    }

    void RecordTimingSample(const RenderTimingSample& sample)
    {
        if (!IsTimingCaptureActive())
            return;

        std::lock_guard<std::mutex> lock(m_timingCaptureMutex);
        RenderTimingSample stored = sample;
        stored.frameNumber = ++m_timingFrameCounter;
        m_timingSamples[m_timingWriteIndex] = stored;
        m_timingWriteIndex = (m_timingWriteIndex + 1) % TIMING_CAPTURE_FRAME_COUNT;
        if (m_timingSampleCount < TIMING_CAPTURE_FRAME_COUNT)
            ++m_timingSampleCount;
    }
    #endif // defined(_DEBUG)
    // These are used when we resize our window
    int iOrigWidth = config.myConfig.resolutionWidth;
    int iOrigHeight = config.myConfig.resolutionHeight;

	// OS Platform Details
	OSDetails osDetails;

	// Our Camera object for 3D rendering
    Camera myCamera;

    // Platform window/instance handles for Renderer::Initialize().
// Windows passes the real HWND/HINSTANCE; on Linux/Android the handle is an
// opaque void* (Linux: the X11 Window cast through uintptr_t; Android: the
// ANativeWindow*). Derived renderers keep the same signature on every
// platform by using these aliases, so the override still matches exactly.
#if defined(PLATFORM_WINDOWS)
    using NativeWindowHandle = HWND;
    using NativeInstanceHandle = HINSTANCE;
#else
    using NativeWindowHandle = void*;
    using NativeInstanceHandle = void*;
#endif

// Destructor
    virtual ~Renderer() = default;

    // Required Variables
    RendererType RenderType = RendererType::RT_NOT_INITIALIZED;
    
    // Initialization and Cleanup
    virtual void RendererName(std::string sThisName) = 0;
    virtual void Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance) = 0;
    virtual void Cleanup() = 0;

	// System Testing Functions
	//virtual bool TestRendererRequirements() = 0;

    // --------------------------
    // Internal Helper functions.
    // --------------------------
    // Device Access Functions - Returns generic pointers castable to ComPtr
    // These functions return void* pointers that can be cast to the appropriate
    // ComPtr types in derived renderer implementations
    virtual void* GetDevice() = 0;                                          // Returns generic device pointer (castable to ComPtr<ID3D11Device>, etc.)
    virtual void* GetDeviceContext() = 0;                                   // Returns generic device context pointer (castable to ComPtr<ID3D11DeviceContext>, etc.)
    virtual void* GetSwapChain() = 0;                                       // Returns generic swap chain pointer (castable to ComPtr<IDXGISwapChain>, etc.)

    // INTERNAL TASKING THREAD HANDLERS:
    virtual void RenderFrame() = 0;
    virtual void LoaderTaskThread() = 0;

	// Thread Helper Functions
    virtual bool StartRendererThreads() = 0;
    virtual void ResumeLoader(bool isResizing = false) = 0;

	// Window / Screen Management
    virtual bool Resize(uint32_t width, uint32_t height) = 0;
    virtual bool SetFullScreen(void) = 0;
    virtual bool SetFullExclusive(uint32_t width, uint32_t height) = 0;
    virtual bool SetWindowedScreen(void) = 0;

    // Unified display-mode entry point — reads mode/resolution/refresh from config when
    // the no-arg overload is used; the explicit overload accepts caller-supplied values.
    virtual bool SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz) = 0;
    virtual bool SetDisplayMode() = 0;

    // Wait & Synchronization Functions
    virtual void WaitToFinishThenPauseThread() = 0;
    virtual void WaitForGPUToFinish() = 0;

    // 2D clip rect — used by GUIWindow to scissor tab-content controls to the content area.
    // Default is a no-op so renderers that have not implemented it yet are unaffected.
    virtual void PushClipRect(float x, float y, float w, float h) {}
    virtual void PopClipRect() {}

    // Android screen rotation.  SetOverlayViewport confines the following 2D drawing to the band of the window that starts at row `top`
    // and is `height` pixels tall, with (0,0) at its top-left (height 0 = the whole window); false = this back-end cannot.
    // QueryWindowExtent reports the surface's current size so the main loop can follow a rotation.
    virtual bool SetOverlayViewport(int top, int height) { (void)top; (void)height; return false; }
    virtual bool QueryWindowExtent(int& width, int& height) { (void)width; (void)height; return false; }
    // Fast 2D path for heavy vector scenes.  Between BeginGpu2D() (true = active) and EndGpu2D(), filled polygons,
    // rectangles and circles may be drawn directly by the GPU.  Text, curves and blits drawn by the usual calls still
    // appear ON TOP of everything queued this way, so only bracket drawing that is made of those three shapes.
    // (DirectX 11 and 12 also queue lines, curves and ellipses, and flush before text and blits, so order is kept there.)
    // Back-ends whose 2D is already native (or has no such path) keep this default and return false.
    virtual bool BeginGpu2D() { return false; }
    virtual void EndGpu2D() {}
    // Picture-in-picture (the title screen's TV): draw a normal full frame between BeginInset and EndInset and it ends
    // up scaled by (scaleX, scaleY) with its top-left at (x, y).  Pixels outside that rectangle are undefined afterwards,
    // so the caller paints over them.  false = this back-end cannot.
    virtual bool BeginInset(float x, float y, float scaleX, float scaleY) { (void)x; (void)y; (void)scaleX; (void)scaleY; return false; }
    virtual void EndInset() {}
    // Back-ends that QUEUE 2D drawing internally (OpenGL batches every 2D primitive into a few draw calls) draw the queue
    // now and restore their normal pipeline state.  Code that is about to issue raw graphics-API calls of its own in the
    // middle of a frame (FXManager's full-screen fade quad) calls this first, so painter's order and GL state stay correct.
    // Default: nothing is queued, nothing to do.
    virtual void Flush2D() {}
    // The last frame's 2D load (vertices and draw calls), for the debug display; false = not counted by this back-end.
    virtual bool Get2DStats(uint32_t& vertices, uint32_t& draws) const { (void)vertices; (void)draws; return false; }

    // Primitive Drawing Functions
    virtual void DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) = 0;
    virtual void DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled = true) = 0;
    // Quadratic bezier curve from (startX,startY) to (endX,endY) bowed through (ctrlX,ctrlY).
    virtual void DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                           const MyColor& color, float thickness = 2.0f, bool is2D = true) = 0;

    // General-purpose straight line from (startX,startY) to (endX,endY) — for GUI Template
    // window chrome, dividers, borders etc. Implemented once here rather than per-backend:
    // a quadratic bezier whose control point lies exactly on the line between its endpoints
    // degenerates back into that same straight line, so this delegates to the already
    // backend-implemented DrawCurve with zero loss of accuracy.
    virtual void DrawLine(float startX, float startY, float endX, float endY,
                          const MyColor& color, float thickness = 2.0f, bool is2D = true)
    {
        const float midX = (startX + endX) * 0.5f;
        const float midY = (startY + endY) * 0.5f;
        DrawCurve(startX, startY, midX, midY, endX, endY, color, thickness, is2D);
    }

    // Straight line between two points — GUITemplates use it to chamfer a square corner by
    // 45 degrees (caller picks a start/end pair with equal x/y offsets from the corner for a
    // true 45-degree cut; any other pair just draws a straight edge cut between the two points).
    // Implemented once here rather than per-backend: a quadratic bezier whose control point
    // lies exactly on the line between its endpoints degenerates back into that same straight
    // line, so this can delegate to the already-backend-implemented DrawCurve with zero loss
    // of accuracy — there's no approximation involved, unlike a general curve.
    virtual void DrawCornerCut(float startX, float startY, float endX, float endY,
                               const MyColor& color, float thickness = 2.0f, bool is2D = true)
    {
        const float midX = (startX + endX) * 0.5f;
        const float midY = (startY + endY) * 0.5f;
        DrawCurve(startX, startY, midX, midY, endX, endY, color, thickness, is2D);
    }
    // Filled CONVEX polygon in screen pixels (points in order, either winding, count >= 3).
    // Backends with native geometry (D2D on DX11/DX12/Vulkan, a triangle fan on OpenGL) override
    // this; the base class provides a scanline fallback built on DrawRectangle so any renderer
    // works even without an override.  Used by the 3D vector demo to draw shaded faces.
    virtual void DrawFilledPolygon(const Vector2* points, int count, const MyColor& color);

    // Many convex polygons of ONE colour in a single call: polys[i] points at counts[i] vertices.  The D2D back-ends
    // (DX11 / DX12 / Vulkan) merge them into one path geometry and one fill, which is far cheaper than a geometry per
    // polygon; the base class simply loops over DrawFilledPolygon.  Overlapping polygons are unioned, not XOR-ed.
    virtual void DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color);
    // A filled ellipse (radii rx, ry; `rotRad` turns it about its centre, radians).  The base class builds a `segments`-sided polygon and calls DrawFilledPolygon (what every caller did before);
    // a backend that can fill an ellipse natively (DX11 / Direct2D) overrides it, which skips creating a path geometry per shape - the portraits draw hundreds a frame.
    virtual void DrawFilledEllipse(float cx, float cy, float rx, float ry, float rotRad, const MyColor& color, int segments = 22);

    virtual void DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) = 0;
    virtual void DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) = 0;
    virtual void DrawTexture(int textureId, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) = 0;

    // (Re)load Assets/<assetName> into a 2D texture slot.  False if it cannot be loaded.
    virtual bool LoadSlotImage(int slot, const std::wstring& assetName) { (void)slot; (void)assetName; return false; }
    // Draw the (u0,v0)-(u1,v1) part of a 2D texture into any convex screen quad, corners in the order
    // top-left, top-right, bottom-right, bottom-left, in correct perspective.  False if unsupported.
    virtual bool DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1)
    { (void)textureId; (void)quad; (void)u0; (void)v0; (void)u1; (void)v1; return false; }
    // The projective map taking the unit square onto `q` (same corner order): coefficients a b c d e f g h of
    // x = (a u + b v + c) / (g u + h v + 1),  y = (d u + e v + f) / (g u + h v + 1).
    static void QuadHomography(const Vector2* q, float* m)
    {
        const float sx = q[0].x - q[1].x + q[2].x - q[3].x, sy = q[0].y - q[1].y + q[2].y - q[3].y;
        const float dx1 = q[1].x - q[2].x, dx2 = q[3].x - q[2].x, dy1 = q[1].y - q[2].y, dy2 = q[3].y - q[2].y;
        const float den = dx1 * dy2 - dx2 * dy1;
        float g = 0.0f, h = 0.0f;
        if (den > 1.0e-6f || den < -1.0e-6f) { g = (sx * dy2 - dx2 * sy) / den; h = (dx1 * sy - sx * dy1) / den; }
        m[0] = q[1].x - q[0].x + g * q[1].x; m[1] = q[3].x - q[0].x + h * q[3].x; m[2] = q[0].x;
        m[3] = q[1].y - q[0].y + g * q[1].y; m[4] = q[3].y - q[0].y + h * q[3].y; m[5] = q[0].y;
        m[6] = g; m[7] = h;
    }
    virtual void DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool bold = false) = 0;
    virtual void DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, const std::wstring& fontName) = 0;
    virtual void DrawMyTextStyled(const std::wstring& text, const Vector2& position, const MyColor& color, const TextRenderStyle& style) = 0;

    virtual float GetCharacterWidth(wchar_t character, float FontSize) = 0;
    virtual float GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName) = 0;
    virtual float GetCharacterWidth(wchar_t character, float FontSize, bool bold) = 0;
    virtual float CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth) = 0;
    virtual float CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) = 0;

    // Blitting Functions — every backend implements them (DX11/DX12/OpenGL/
    // Vulkan). The Vulkan bodies are Direct2D on Windows and no-ops on
    // Linux/Android until the native Vulkan 2D blits land (Phase C); the base
    // still declares them pure virtual for every renderer so shared callers
    // (FXManager) compile unchanged on all platforms.
    #if defined(_WIN64) || defined(_WIN32) || defined(__USE_OPENGL__) || defined(__USE_VULKAN__) || defined(__USE_METAL__)
        virtual void Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY) = 0;
        // Blit a 2D image with a centered zoom crop: crops (zoomFactor*100)% in from each edge and scales the result to fill destW x destH.
        // zoomFactor 0.0 = full image; 0.75 = maximum zoom (centre 25% of image area stretched to full dest size).
        virtual void Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor) = 0;
        // Blit a 2D image scaled to the given rect with a custom opacity (0.0 = transparent, 1.0 = fully opaque).
        virtual void Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha) = 0;
        // Blit one tile from a tileset/atlas image (iIndex) selected by iTileIndex (0-based, row-major).
        // Tiles-per-row is derived from the atlas bitmap width divided by iTileSizeX. Used by the
        // FXManager 2D Tile Map Scroller to render individual tiles out of a shared tileset image.
        virtual void Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY) = 0;
        // Blits a gradient image (iIndex) stretched to iWidth x iHeight with its horizontal
        // (X-axis) sampling position shifted by scrollFraction (0.0..1.0, repeating/wraps) of
        // the source width, so the image's own colour banding appears to travel sideways
        // across the fixed destination rect. reverseDirection=false travels left->right,
        // true travels right->left. Used by the FXManager ScrollColours effect.
        virtual void Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection) = 0;
    #endif
    #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__) || (defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
        virtual void Blit2DColoredPixel(int x, int y, float pixelSize, XMFLOAT4 color) = 0;
    #elif defined(__USE_OPENGL__) || defined(__USE_METAL__) || (defined(__USE_VULKAN__) && !defined(PLATFORM_WINDOWS))
        virtual void Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color) = 0;
    #endif

// Your private base declarations go here!
private:
#if defined(_DEBUG)
    std::mutex m_timingCaptureMutex;
    std::array<RenderTimingSample, TIMING_CAPTURE_FRAME_COUNT> m_timingSamples = {};
    uint32_t m_timingWriteIndex = 0;
    uint32_t m_timingSampleCount = 0;
    uint32_t m_timingFrameCounter = 0;
#endif


// Your protected base declarations go here!
protected:
    RenderStageTimes m_stageTimes;                                  // written by the render loop at the end of each frame
    LPCWSTR sName = L"default_";                                                        // Base default Renderer Name
    Renderer() = default;                                                               // Protected constructor to prevent instantiation
};

// ---------------------------------------------------------------------------------------------
// Optional 2D overlay hook.
// When set, every renderer backend (DX11, DX12, OpenGL, Vulkan) calls it once per frame from
// inside its 2D overlay pass - after the scene's own 2D content and before the FPS/debug text and
// GUI - passing the renderer and the current client size.  Anything drawn through the Renderer's
// 2D primitives (DrawRectangle, DrawFilledPolygon, DrawLine, DrawMyText ...) therefore appears
// identically on all four pipelines.  Runs on the render thread; the callback must not block.
// C++17 inline variable: one definition shared by every translation unit, no .cpp needed.
// ---------------------------------------------------------------------------------------------
using Overlay2DCallback = void (*)(Renderer& r, int clientWidth, int clientHeight);
inline Overlay2DCallback g_Overlay2DCallback = nullptr;

// Set by a game that draws true 3D models while the scene type is SCENE_NONE (DirectX 11): the frame then runs the
// normal model pass (lights, shadows, depth) under the 2D overlay.  Clear it when the models are released.
inline std::atomic<bool> g_Scene3DActive{ false };
// Optional second pass drawn AFTER the GUI windows, for controls that must stay above them (the Android HUD menu over the console).
inline Overlay2DCallback g_Overlay2DTopCallback = nullptr;

// Do this as this is a singleton abstract virtual base class.
extern std::shared_ptr<Renderer> renderer;

// Other required external references.
extern Debug debug;

int CreateRendererInstance(); // Declaration only
