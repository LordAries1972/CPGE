/* ------------------------------------------------------------------------------ */
// Main.cpp, the starting code to everything.
//
/* ------------------------------------------------------------------------------ */
/* DEVELOPER NOTES - Renderer Abstraction System                                  */
/* ------------------------------------------------------------------------------ */
/*
   PURPOSE:
   This project uses a unified rendering interface called "Renderer" to abstract
   multiple rendering backends (DirectX 11, DirectX 12, OpenGL, Vulkan, etc).

   MAIN POINTS:-

   - Renderer.h defines the pure virtual interface: class Renderer
   - DX11Renderer, DX12Renderer, etc., are subclasses that implement it
   - At runtime, the engine selects and instantiates the desired backend:
        std::shared_ptr<Renderer> renderer = std::make_shared<DX11Renderer>();

   ENGINE CODE:
   - All core systems interact only through the Renderer interface:
        renderer->Initialize(...);
        renderer->RenderFrame();
        renderer->DrawMyText(...);

   DX11-SPECIFIC OR OTHER RENDERER'S CODE:
   - If you need a method defined in DX11Renderer lets say (but not in Renderer.h),
     then you MUST use a dynamic_pointer_cast safely as such:

        auto dx11 = std::dynamic_pointer_cast<DX11Renderer>(renderer);
        if (dx11) {
            dx11->SomeDX11SpecificMethod();
        }

   WARNING:
   - Do NOT define a global or local DX11Renderer named "renderer". It will conflict
     with the shared_ptr<Renderer> and cause linker/type errors.
   - Avoid using .get() unless absolutely necessary, and only on smart pointers.

   PLATFORM SAFETY:
   - DX11Renderer & DX12Renderer is Windows-only. Do NOT include DX11 or DX12
     specific headers or calls in shared, platform-independent logic.

   See Renderer.h for a full architectural diagram.
/* ------------------------------------------------------------------------------ */
#include "Includes.h"
#include <memory>

#if defined(PLATFORM_WINDOWS)
    #include <initguid.h>                           // MUST be first: defines INITGUID so every DEFINE_PROPERTYKEY call below emits a real symbol definition into this .obj (not just a declaration)
    #include <endpointvolume.h>
    #include <mmdeviceapi.h>
    #include <functiondiscoverykeys_devpkey.h>
#endif

// --------------------------------------------
// Engine Subsystems
// --------------------------------------------
#include "ExceptionHandler.h"
#include "SoundManager.h"
#include "MathPrecalculation.h"
#include "FileIO.h"
#include "Debug.h"
#include "GUIManager.h"
#include "Joystick.h"
#include "Configuration.h"
#include "ThreadManager.h"
#include "WinSystem.h"
#include "KeyboardHandler.h"

// Are we using Networking features?
#if defined(__USE_NETWORKING__)
    #include "NetworkManager.h"
#endif

#include "PUNPack.h"
#include "AssetCache.h"
#include "GamePlayer.h"
#include "GamingAI.h"
#include "MyRandomizer.h"
#include "SingleInstance.h"                         // one running CPGE game per machine
#include "VectorPlatform.h"                         // Linux / Android: pointer and touch state for the games

#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
    #include "TTSManager.h"
#endif

#if defined(PLATFORM_ANDROID)
    #include "AndroidApp.h"                        // Shared android_app accessor (SetApp/GetApp/...)
    #include <android_native_app_glue.h>           // struct android_app, android_main entry
    #include <android/input.h>                     // AInputEvent, ALooper_pollAll
    #include <android/keycodes.h>                  // AKEYCODE_*
#endif

#if defined(PLATFORM_APPLE)
    #include "AppleApp.h"                          // Shared Apple app accessor (Run/GetMetalLayer/...)
#endif

#include "Renderer.h"
#include "RenderAngle.h"                             // Render Angle: GUI pointer mapping while the picture is rotated
#include "CriticalAlert.h"                           // Amiga style fatal / warning alert (replaces message boxes)
#include "AntiDebug.h"                               // Release-only debugger-attach check

#if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    void ApplySystemMasterVolume(int vol64);                 // defined in SoundManager.cpp (miniaudio master gain; Windows sets the OS endpoint volume in this file)
#endif
#if defined(PLATFORM_WINDOWS)
    #if defined(__USE_DIRECTX_11__)
        #include "DX11Renderer.h"
    #elif defined(__USE_DIRECTX_12__)
        #include "DX12Renderer.h"
    #elif defined(__USE_OPENGL__)
        #include "OpenGLRenderer.h"
    #elif defined(__USE_VULKAN__)
        #include "VULKAN_Renderer.h"
    #else
        #error No rendering backend defined for Windows platform!
    #endif
#else
    #if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
        #if defined(__USE_VULKAN__)
            #include "VULKAN_Renderer.h" // Vulkan is the primary choice for Linux
        #elif defined(__USE_OPENGL__)
            #include "OpenGLRenderer.h" // OpenGL as a fallback for Linux
        #else
            #error No rendering backend defined for Linux platform!
        #endif
    #elif defined(PLATFORM_MACOS) || defined(PLATFORM_IOS)
        // Apple renderer selection (Metal §10 item 6): Metal is the primary
        // Apple backend; OpenGL stays as the header-only fallback. A build
        // with neither define fails here instead of silently including the
        // wrong renderer. METALRenderer.h does not exist yet — it is created
        // with the Metal core (METAL_DESIGN.md §12 step 3); no Apple build
        // defines __USE_METAL__ until then.
        #if defined(__USE_METAL__)
            #include "METALRenderer.h"
        #elif defined(__USE_OPENGL__)
            #include "OpenGLRenderer.h" // OpenGL as a fallback for macOS/iOS
        #else
            #error No rendering backend defined for macOS/iOS platform!
        #endif
    #else
        #error Unsupported Rendering platform!
    #endif
#endif

// --------------------------------------------
// Include these after the Renderer's includes
// --------------------------------------------
#include "FXManager.h"
#include "SceneManager.h"
#include "ShaderManager.h"
#include "Models.h"
#include "Lights.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"
#include "RecordingGate.h"
#include "ConsoleWindow.h"

// You may use MP3 Players along with one additional module player (XM, S3M, MPTM, IT, MOD).  
// The engine supports multiple module players, but only one can be active at a time.  
// The MP3 player is always available, but you must select one base module player to use if using
// tracker modules as well.
#if defined(__USE_MP3PLAYER__)
    #include "WinMediaPlayer.h"
#endif

#if defined(__USE_XMPLAYER__)
    #include "XMMODPlayer.h"
#elif defined(__USE_S3MPLAYER__)
    #include "S3MPlayer.h"
#elif defined(__USE_MPTMPLAYER__)
    #include "MPTMPlayer.h"
#elif defined(__USE_ITPLAYER__)
    #include "ITPlayer.h"
#elif defined(__USE_MODPLAYER__)
    #include "MODPlayer.h"
#endif

#ifdef __USE_SCRIPT_MANAGER__
    #include "ScriptManager.h"
#endif

//------------------------------------------
// Constants
//------------------------------------------
const LPCWSTR MY_WINDOW_CLASS_NAME = L"CPGE2026_WindowClass";
const LPCWSTR MY_WINDOW_TITLE = L"CPGE by Daniel J. Hobson of Australia 2023-2026";
const LPCWSTR lpDEFAULT_NAME = L"CPGE_";

//--------------------------------------------------------
// Required Class Instantiations / Declarations
//
// Some classes will reference each other, so we need to
// declare them here to avoid circular dependencies.
//--------------------------------------------------------
ExceptionHandler exceptionHandler;
Configuration config;
ThreadManager threadManager;
FileIO fileIO;
Debug debug;
SystemUtils sysUtils;
Joystick js;
SoundManager soundManager;
GUIManager guiManager;
FXManager fxManager;
LightsManager lightsManager;
SceneManager scene;
ShaderManager shaderManager;
MoviePlayer moviePlayer;
ScreenRecorder screenRecorder;
PUNPack punPack;
GamePlayer gamePlayer;
PlayerInfo playerInfo[MAX_PLAYERS]; // Player Info Array
GamingAI gamingAI;
MyRandomizer myRandomizer;

// Our externals we require
extern const std::string DIFFICULTY_WINDOW_NAME;
extern const std::string GameMenu_WindowName;
extern const std::string GAMEPLAYTYPES_WINDOW_NAME;
extern const std::string QUIT_CONFIRM_WINDOW_NAME;
extern ConsoleWindow consoleWindow;

#ifdef __USE_SCRIPT_MANAGER__
    ScriptManager scriptManager;
#endif

// Are we using Networking features?
#if defined(__USE_NETWORKING__)
    NetworkManager networkManager;
#endif

// If we are using Text To Speech, we need to include the TTSManager
// (Windows SAPI, Linux eSpeak-ng, Android platform TTS via JNI, Apple AVSpeechSynthesizer via apple-tts.mm).
#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
    TTSManager ttsManager;
#endif

// Determine our Music Playback system we are using.
#if defined(__USE_MP3PLAYER__)
    MediaPlayer player;
#endif

#if defined(__USE_XMPLAYER__)
    XMMODPlayer modPlayer;
#elif defined(__USE_S3MPLAYER__)
    S3MPlayer modPlayer;
#elif defined(__USE_MPTMPLAYER__)
    MPTMPlayer modPlayer;
#elif defined(__USE_ITPLAYER__)
    ITPlayer modPlayer;
#elif defined(__USE_MODPLAYER__)
    MODPlayer modPlayer;
#endif

std::wstring g_currentMusicFile;  // last-loaded module path; used for pattern-0 restart

// Our Base Models Buffer, Resources & Data (Storage Only / Read Only!).
Model models[MAX_MODELS];

// Requied State Variables - DO NOT REMOVE!
HWND hwnd;
HINSTANCE hInst;
WindowMetrics winMetrics;

bool isStartingMovie = false;
bool isLeftClicked = false;
bool isRightClicked = false;
bool isMiddleClicked = false;
bool isSystemInitialized = false;

RECT rc;
POINT cursorPos;
Vector2 myMouseCoords;
std::atomic<bool> bResizeInProgress{ false };                           // Prevents multiple resize operations
std::atomic<bool> bFullScreenTransition{ false };                       // Prevents handling during fullscreen transitions
std::atomic<bool> bRecordingToggleRequested{ false };                   // Set by keyboard hook; consumed by main loop
std::atomic<int>  micVolumeAdjustRequest{ 0 };                          // Accumulated NUMPAD+/- steps; consumed by main loop
std::atomic<int>  musicVolumeAdjustRequest{ 0 };                        // Accumulated ALT+NUMPAD+/- steps; consumed by main loop
std::atomic<int>  sfxVolumeAdjustRequest{ 0 };                          // Accumulated CTRL+NUMPAD+/- steps; consumed by main loop
std::atomic<int>  masterVolumeAdjustRequest{ 0 };                       // Accumulated CTRL+SHIFT+NUMPAD+/- steps; consumed by main loop
std::atomic<int>  ttsVolumeAdjustRequest{ 0 };                          // Accumulated CTRL+ALT+NUMPAD+/- steps; consumed by main loop
std::atomic<bool> bDismissAllSettingOSDs{ false };                      // Set by F2 key handler; consumed by main loop to close all volume OSDs

static std::chrono::steady_clock::time_point lastResizeTime;            // Debounce resize messages
static std::chrono::steady_clock::time_point micOSDLastShown;           // When mic volume OSD was last refreshed
static std::chrono::steady_clock::time_point musicOSDLastShown;         // When music volume OSD was last refreshed
static std::chrono::steady_clock::time_point sfxOSDLastShown;           // When SFX volume OSD was last refreshed
static std::chrono::steady_clock::time_point masterOSDLastShown;        // When master volume OSD was last refreshed
static std::chrono::steady_clock::time_point ttsOSDLastShown;           // When TTS volume OSD was last refreshed
static std::chrono::steady_clock::time_point lastScenePhaseChangeTime;  // Suppress WM_SIZE after scene transitions
static const int RESIZE_DEBOUNCE_MS = 100;                              // Minimum time between resize operations
static const int SCENE_PHASE_RESIZE_IGNORE_MS = 15000;                  // Ignore WM_SIZE for 15s after a phase change

// Fixed (non-resizable) windowed style — no WS_THICKFRAME (resize border), no WS_MAXIMIZEBOX
#if defined(PLATFORM_WINDOWS)
static constexpr DWORD WS_WINDOWED_FIXED = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
#endif

int textScrollerEffectID = 0;
char errorMsg[512];
POINT lastMousePos = {};
float yaw = 0.0f;
float pitch = 0.0f;
std::wstring baseDir = L"";

// Abstract Renderer Pointer
extern std::shared_ptr<Renderer> renderer;

// ---- Render Angle (RenderAngle.h): the way back, and the GUI pointer while the picture is rotated ----
void RenderAngleResetAndRestart();                       // GUIConfigWindow.cpp: angle -> 0, save, restart (the "Reset Angle" button / Ctrl+Shift+Alt+0)
// The GUI pointer arrives in window CLIENT pixels (px, py = the raw cursor, before any clamping).  While rotated it is turned into CANVAS pixels
// through fractions of the client area: the client size is read from the window itself on Windows (never from winMetrics, which some mode
// switches fill with the canvas size), and the result is scaled to the canvas the GUI is drawn in (renderer->iOrigWidth / iOrigHeight).
// This stays right even when the back buffer is not the same size as the client area.  No-op at 0 deg, so the normal path costs one test.
static void RenderAnglePointerToCanvas(Vector2& m, float px, float py)
{
    if (RenderAngle::ShownRef() == 0 || !renderer) return;                    // follows the angle ON SCREEN, not the one just requested
    float cw = static_cast<float>(winMetrics.clientWidth), ch = static_cast<float>(winMetrics.clientHeight);
    #if defined(PLATFORM_WINDOWS)
        // Windows: the cursor is in client pixels - ask the window for its real client size.
        RECT rc{};
        if (hwnd && GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) { cw = static_cast<float>(rc.right - rc.left); ch = static_cast<float>(rc.bottom - rc.top); }
    #else
        // Linux (X11) / macOS: the pointer arrives in the output's own pixels - use the size the renderer published (RenderAngle::SetPresentSize).
        if (RenderAngle::PresentWRef() > 0 && RenderAngle::PresentHRef() > 0) { cw = static_cast<float>(RenderAngle::PresentWRef()); ch = static_cast<float>(RenderAngle::PresentHRef()); }
        #if defined(PLATFORM_APPLE)
            // macOS: the pointer is in the VIEW's backing pixels, which need not match the drawable - use the view size AppleApp.mm reports.
            if (RenderAngle::PointerSpaceWRef() > 0.0f && RenderAngle::PointerSpaceHRef() > 0.0f) { cw = RenderAngle::PointerSpaceWRef(); ch = RenderAngle::PointerSpaceHRef(); }
        #endif
    #endif
    if (cw < 1.0f || ch < 1.0f) return;
    // Fractions of the PICTURE rectangle (the whole client area unless the base-resolution picture is letterboxed inside it), clamped so the
    // pointer stays on screen over the black bars.
    const RenderAngle::Layout lay = RenderAngle::GetLayout(static_cast<int>(cw + 0.5f), static_cast<int>(ch + 0.5f), RenderAngle::ShownRef());
    const float u = (std::max)(0.0f, (std::min)((px - static_cast<float>(lay.rectX)) / static_cast<float>(lay.rectW), 1.0f));
    const float v = (std::max)(0.0f, (std::min)((py - static_cast<float>(lay.rectY)) / static_cast<float>(lay.rectH), 1.0f));
    float s = u, t = v;
    RenderAngle::CanvasUv(RenderAngle::ShownRef(), u, v, s, t);
    const float W = static_cast<float>(renderer->iOrigWidth), H = static_cast<float>(renderer->iOrigHeight);
    m.x = (std::max)(0.0f, (std::min)(s * W, W - 1.0f));
    m.y = (std::max)(0.0f, (std::min)(t * H, H - 1.0f));
}

// Forward Declarations
#if defined(PLATFORM_WINDOWS)
LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
#endif
void SwitchToGamePlay();
void StartGame();
void SwitchToGameIntro();
void SwitchToMovieIntro();
void OpenStartMovieAndPlay();
void OpenMovieAndPlay();
void StopMusicPlayback();
bool LoadAllShaders();
bool Load_Music(wchar_t* wcFileName);
void SetMyKeyUpHandler(KeyboardHandler& keyboard);

// Supressed Warnings
#pragma warning(push)
#pragma warning(disable: 28251)
#pragma warning(disable: 4996)  // Suppress deprecated function warnings
#pragma warning(disable: 4267)  // Suppress size_t conversion warnings
#pragma warning(disable: 4101)  // Suppress warning C4101: 'e': unreferenced local variable

// *----------------------------------------------------------------------------------------------
// Helpers
// *----------------------------------------------------------------------------------------------
#if defined(PLATFORM_WINDOWS)

// Queries all four standard WASAPI endpoints at startup and logs their friendly names and
// hardware form factors. This makes it immediately visible which physical device each audio
// subsystem (SoundManager, ScreenRecorder loopback, mic capture, TTS) will route through,
// and exposes any mismatch between the user's Windows audio settings and what the engine expects.
static void DetectAndLogAudioDevices()
{
    auto GetDeviceName = [](IMMDevice* pDev) -> std::wstring {
        if (!pDev) return L"(none)";
        IPropertyStore* pStore = nullptr;
        if (FAILED(pDev->OpenPropertyStore(STGM_READ, &pStore))) return L"(unknown)";
        PROPVARIANT var;
        PropVariantInit(&var);
        std::wstring name = L"(unknown)";
        if (SUCCEEDED(pStore->GetValue(PKEY_Device_FriendlyName, &var)) && var.vt == VT_LPWSTR)
            name = var.pwszVal;
        PropVariantClear(&var);
        pStore->Release();
        return name;
    };

    auto GetFormFactor = [](IMMDevice* pDev) -> std::wstring {
        if (!pDev) return L"";
        IPropertyStore* pStore = nullptr;
        if (FAILED(pDev->OpenPropertyStore(STGM_READ, &pStore))) return L"";
        PROPVARIANT var;
        PropVariantInit(&var);
        std::wstring ff;
        if (SUCCEEDED(pStore->GetValue(PKEY_AudioEndpoint_FormFactor, &var)) && var.vt == VT_UI4)
        {
            switch (var.uintVal)
            {
            case RemoteNetworkDevice:       ff = L"RemoteNetwork";    break;
            case Speakers:                  ff = L"Speakers";         break;
            case LineLevel:                 ff = L"LineLevel";        break;
            case Headphones:                ff = L"Headphones";       break;
            case Microphone:                ff = L"Microphone";       break;
            case Headset:                   ff = L"Headset";          break;
            case Handset:                   ff = L"Handset";          break;
            case UnknownDigitalPassthrough: ff = L"DigitalPassthru";  break;
            case SPDIF:                     ff = L"SPDIF";            break;
            case DigitalAudioDisplayDevice: ff = L"HDMI/DisplayPort"; break;
            default:                        ff = L"Unknown";          break;
            }
        }
        PropVariantClear(&var);
        pStore->Release();
        return ff;
    };

    IMMDeviceEnumerator* pEnum = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                CLSCTX_ALL, IID_PPV_ARGS(&pEnum))))
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[AudioDevices]: Device enumerator unavailable.");
        return;
    }

    struct Query { EDataFlow flow; ERole role; const wchar_t* label; };
    const Query queries[] = {
        { eRender,  eConsole,        L"Playback  (Default)"       },
        { eRender,  eCommunications, L"Playback  (Communications)" },
        { eCapture, eConsole,        L"Capture   (Default)"        },
        { eCapture, eCommunications, L"Capture   (Communications)" },
    };

    debug.logLevelMessage(LogLevel::LOG_INFO, L"[AudioDevices] ======== Audio Device Report ========");
    for (const auto& q : queries)
    {
        IMMDevice* pDev = nullptr;
        HRESULT hr = pEnum->GetDefaultAudioEndpoint(q.flow, q.role, &pDev);
        if (SUCCEEDED(hr))
        {
            std::wstring name = GetDeviceName(pDev);
            std::wstring ff   = GetFormFactor(pDev);
            std::wstring msg  = std::wstring(q.label) + L": " + name;
            if (!ff.empty()) msg += L"  [" + ff + L"]";
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[AudioDevices] " + msg);
            pDev->Release();
        }
        else
        {
            debug.logLevelMessage(LogLevel::LOG_INFO,
                std::wstring(L"[AudioDevices] ") + q.label + L": (not available)");
        }
    }
    debug.logLevelMessage(LogLevel::LOG_INFO, L"[AudioDevices] ====================================");
    pEnum->Release();
}

// Sets the Windows default audio endpoint master volume. vol64 is 0-MAX_GLOBAL_VOLUME mapped to 0.0-1.0.
void ApplySystemMasterVolume(int vol64)
{
    float scalar = static_cast<float>(std::clamp(vol64, 0, MAX_GLOBAL_VOLUME)) / 64.0f;

    // The options window's sliders (and the keyboard hot-keys) call this from whatever thread is running them, and COM is only initialised on the main thread: on any other
    // thread CoCreateInstance fails (CO_E_NOTINITIALIZED) and the master volume silently never changed.  So make sure THIS thread has COM first (and balance it afterwards).
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(hrInit);                                  // S_OK or S_FALSE: one reference taken that we must release (RPC_E_CHANGED_MODE: already an STA, fine)

    IMMDeviceEnumerator* pEnum = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pEnum));
    IMMDevice* pDevice = nullptr;
    if (SUCCEEDED(hr)) { hr = pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice); pEnum->Release(); }
    if (SUCCEEDED(hr))
    {
        IAudioEndpointVolume* pVol = nullptr;
        hr = pDevice->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&pVol));
        if (SUCCEEDED(hr))
        {
            hr = pVol->SetMasterVolumeLevelScalar(scalar, nullptr);
            pVol->Release();
        }
        pDevice->Release();
    }
    if (FAILED(hr)) debug.logLevelMessage(LogLevel::LOG_WARNING, L"[Audio] The master volume could not be applied to the output device. HRESULT: " + std::to_wstring(static_cast<long>(hr)));
    if (needUninit) CoUninitialize();
}

// Sets DPI awareness before any window or display-mode API call so Win32 APIs report physical
// pixels.  Without this, on 150-200% scaled monitors, the window/surface/display mode can be
// mismatched: DXGI/OpenGL/Vulkan render at physical resolution while the window is positioned
// in logical pixels, producing the "only top-left quarter visible" symptom.
// Tries DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 (Win10 1703+) first, falls back to V1,
// then to the legacy SetProcessDPIAware for older Windows 10 builds.
static void ConfigureProcessDpiAwareness()
{
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return;
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE))
        return;
    SetProcessDPIAware();
}
#endif

// *----------------------------------------------------------------------------------------------
// Platform entry-point helpers (shared by WinMain / main() / RunEngine()).
// ----------------------------------------------------------------------------------------------
// CloseEngineWindow() undoes the window creation done by the entry point:
//   Windows: unregister the window class (exactly the old UnregisterClass call)
//   Linux:   destroy the X11 window and close the display connection
// PumpPlatformMessages() dispatches ONE pending OS message (or X11 event) and
// returns true when it handled one, false when the queue was empty.
// RunEngine()'s main loop calls it once per iteration, mirroring the old
// PeekMessage/else cadence, so a frame still runs only when no message was pending.
// ----------------------------------------------------------------------------------------------
static void CloseEngineWindow(HINSTANCE hInstance);
static bool PumpPlatformMessages();
static int RunEngine(HINSTANCE hInstance, int nCmdShow);  // defined below main()

#if defined(PLATFORM_WINDOWS)

static void CloseEngineWindow(HINSTANCE hInstance)
{
    UnregisterClass(lpDEFAULT_NAME, hInstance);
}

static bool PumpPlatformMessages()
{
    MSG msg{};
    if (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
    {
        if (msg.message == WM_QUIT)
            g_cpgeQuitRequested.store(true);
        else
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        return true;
    }
    return false;
}

#elif defined(PLATFORM_LINUX)

// X11 typedefs KeyCode (unsigned char), which collides with the engine's
// enum class KeyCode (KeyboardHandler.h). Rename the X11 typedef at include
// time so the two can coexist in one translation unit.
#define KeyCode X11KeyCode
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <GL/glx.h>   // inside the dance: Mesa's glx.h includes <X11/Xlib.h>
#undef KeyCode

#if defined(__USE_VULKAN__)
    // XGetXCBConnection(): shares this thread's Xlib display connection with
    // the Vulkan renderer, which needs an xcb_connection_t* for
    // vkCreateXcbSurfaceKHR (see the Linux main() below).
    #include <X11/Xlib-xcb.h>
#endif

// The X11 display connection owned by the main thread. The renderer's GLX
// context opens a second, independent connection in OpenGLRenderer, so this
// one is used only by the window/event code here. (KeyboardHandler has its
// own connection too, in its input thread.)
static Display* g_linuxDisplay = nullptr;
static Atom     g_wmDeleteWindow = None;

// HandleLinuxMouseWheel() — the X11 mirror of WindowProc's WM_MOUSEWHEEL case:
// route the wheel through the GUI first, then zoom the camera (gameplay, and
// the game-title scene in _DEBUG builds) when no GUI window holds focus.
static void HandleLinuxMouseWheel(int delta)
{
    if (bResizeInProgress.load() || bFullScreenTransition.load())
        return;

    guiManager.HandleMouseWheel(delta);
    if (guiManager.GetFocusedWindow())
        return;

    switch (scene.stSceneType)
    {
        #if defined(_DEBUG)
        case SceneType::SCENE_GAMETITLE:
        #endif
        case SceneType::SCENE_GAMEPLAY:
        {
            if (renderer && renderer->bIsInitialized.load() &&
                !threadManager.threadVars.bIsResizing.load())
            {
                const float zoomStep = 1.0f;
                if (delta > 0)
                    renderer->myCamera.MoveIn(zoomStep);
                else if (delta < 0)
                    renderer->myCamera.MoveOut(zoomStep);
            }
            break;
        }
        default:
            break;
    }
}

// HandleLinuxEvent() — the X11 mirror of WindowProc, mapping each X11 event
// onto the same globals and engine calls the Windows messages used, so the
// GUI, camera and scene code below cannot tell which platform delivered the
// input. (KeyPress/KeyRelease are NOT handled here: KeyboardHandler owns the
// keyboard on its own X11 connection/thread. Char input to the GUI console
// is therefore a known Phase A gap — see the Phase A report.)
static void HandleLinuxEvent(const XEvent& ev)
{
    // The games read the pointer from VectorPlatform; record it before any early return below.
    if (ev.type == MotionNotify)
    {
        VectorPlatform::g_pointer.x = static_cast<float>(ev.xmotion.x);
        VectorPlatform::g_pointer.y = static_cast<float>(ev.xmotion.y);
    }
    else if (ev.type == ButtonPress || ev.type == ButtonRelease)
    {
        VectorPlatform::g_pointer.x = static_cast<float>(ev.xbutton.x);
        VectorPlatform::g_pointer.y = static_cast<float>(ev.xbutton.y);
        VectorPlatform::SetButton(static_cast<int>(ev.xbutton.button), ev.type == ButtonPress);
    }
    else if (ev.type == FocusIn || ev.type == FocusOut) VectorPlatform::g_pointer.focused = (ev.type == FocusIn);

    switch (ev.type)
    {
        case MotionNotify:
        {
            // Mirror WM_MOUSEMOVE.
            if (threadManager.threadVars.bSettingFullScreen.load() ||
                bResizeInProgress.load() || !isSystemInitialized ||
                bFullScreenTransition.load())
                return;

            cursorPos.x = ev.xmotion.x;
            cursorPos.y = ev.xmotion.y;
            myMouseCoords.x = static_cast<float>(cursorPos.x);
            myMouseCoords.y = static_cast<float>(cursorPos.y);

            if (cursorPos.x >= winMetrics.width)
                myMouseCoords.x = static_cast<float>(winMetrics.width - 1);
            if (cursorPos.y >= winMetrics.height)
                myMouseCoords.y = static_cast<float>(winMetrics.height - 1);
            if (RenderAngle::Active())                                  // Render Angle: window pixels -> canvas pixels (GUI + menus)
                RenderAnglePointerToCanvas(myMouseCoords, static_cast<float>(cursorPos.x), static_cast<float>(cursorPos.y));

            guiManager.HandleAllInput(myMouseCoords, isLeftClicked);

            if (scene.stSceneType == SceneType::SCENE_GAMEPLAY)
            {
                // Right-mouse camera drag, as in WM_MOUSEMOVE.
                if (isRightClicked && renderer && renderer->bIsInitialized.load())
                {
                    if (lastMousePos.x == 0 && lastMousePos.y == 0)
                    {
                        lastMousePos = cursorPos;
                        return;
                    }
                    int deltaX = cursorPos.x - lastMousePos.x;
                    int deltaY = cursorPos.y - lastMousePos.y;
                    lastMousePos = cursorPos;
                    renderer->myCamera.UpdateCameraFromMouseMovement(
                        static_cast<float>(deltaX),
                        static_cast<float>(deltaY),
                        config.myConfig.moveSensitivity);
                }
            }
            break;
        }

        case ButtonPress:
        {
            if (bResizeInProgress.load() || bFullScreenTransition.load())
                return;
            switch (ev.xbutton.button)
            {
                case Button1: // Mirror WM_LBUTTONDOWN
                    isLeftClicked = true;
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                case Button3: // Mirror WM_RBUTTONDOWN
                    isRightClicked = true;
                    lastMousePos = cursorPos;
                    break;
                case Button2: // Middle button (no Windows equivalent in WindowProc)
                    isMiddleClicked = true;
                    break;
                case Button4: // Wheel up — X11 has no WM_MOUSEWHEEL, it is a button
                    HandleLinuxMouseWheel(120);
                    break;
                case Button5: // Wheel down
                    HandleLinuxMouseWheel(-120);
                    break;
                default:
                    break;
            }
            break;
        }

        case ButtonRelease:
        {
            if (bResizeInProgress.load() || bFullScreenTransition.load())
                return;
            switch (ev.xbutton.button)
            {
                case Button1: // Mirror WM_LBUTTONUP
                    isLeftClicked = false;
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                case Button3: // Mirror WM_RBUTTONUP
                    isRightClicked = false;
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                case Button2:
                    isMiddleClicked = false;
                    break;
                default:
                    break;
            }
            break;
        }

        case ConfigureNotify:
        {
            // Mirror WM_SIZE: user resizing is NOT supported (the window is
            // created at the configured size and the renderer owns geometry),
            // but minimise/restore and renderer-driven transitions still need
            // the same bookkeeping. X11 has no minimise event on the window
            // itself; a ConfigureNotify with zero size is the closest
            // equivalent, and any other ConfigureNotify is a restore/sync.
            if (bResizeInProgress.load())
                return;
            if (threadManager.threadVars.bSettingFullScreen.load())
                return;
            bResizeInProgress.store(true);

            if (ev.xconfigure.width == 0 || ev.xconfigure.height == 0)
            {
                if (renderer && renderer->bIsInitialized.load())
                    renderer->bIsMinimized.store(true);
                bResizeInProgress.store(false);
                return;
            }
            if (renderer && renderer->bIsInitialized.load())
                renderer->bIsMinimized.store(false);

            // Sync winMetrics from the renderer's confirmed back-buffer
            // dimensions, exactly as WM_SIZE does.
            if (isSystemInitialized && renderer && renderer->bIsInitialized.load() &&
                !threadManager.threadVars.bIsShuttingDown.load())
            {
                int w = renderer->iOrigWidth;
                int h = renderer->iOrigHeight;
                if (w > 0 && h > 0)
                {
                    winMetrics.width        = w;
                    winMetrics.height       = h;
                    winMetrics.clientWidth  = w;
                    winMetrics.clientHeight = h;
                    if (winMetrics.isFullScreen)
                    {
                        winMetrics.monitorFullArea = { 0, 0, w, h };
                        winMetrics.monitorWorkArea = { 0, 0, w, h };
                    }
                }
            }
            bResizeInProgress.store(false);
            break;
        }

        case ClientMessage:
        {
            // Mirror WM_CLOSE: the window manager's close button (the
            // WM_DELETE_WINDOW protocol) signals all threads to stop before
            // the window is destroyed, exactly as WM_CLOSE did.
            if (static_cast<Atom>(ev.xclient.data.l[0]) == g_wmDeleteWindow)
            {
                StopMusicPlayback();
                threadManager.threadVars.bIsShuttingDown.store(true);
                g_cpgeQuitRequested.store(true);
            }
            break;
        }

        case FocusIn:
        {
            // Mirror WM_ACTIVATE (activation): mark the system initialised on
            // first activation. MP3 resume is skipped here — the Linux audio
            // backend is a Phase B stub and has nothing to resume.
            if (!isSystemInitialized)
                isSystemInitialized = true;
            break;
        }

        case FocusOut:
        {
            // Mirror WM_ACTIVATE (WA_INACTIVE): MP3 pause is skipped for the
            // same reason as the FocusIn resume above.
            break;
        }

        default:
            break;
    }
}

static void CloseEngineWindow(HINSTANCE /*hInstance*/)
{
    if (g_linuxDisplay)
    {
        if (hwnd)
            XDestroyWindow(g_linuxDisplay,
                static_cast< ::Window>(reinterpret_cast<std::uintptr_t>(hwnd)));
        XCloseDisplay(g_linuxDisplay);
        g_linuxDisplay = nullptr;
    }
    hwnd = nullptr;
}

static bool PumpPlatformMessages()
{
    if (!g_linuxDisplay)
        return false;
    if (!XPending(g_linuxDisplay))
        return false;
    XEvent ev{};
    XNextEvent(g_linuxDisplay, &ev);
    HandleLinuxEvent(ev);
    return true;
}

// CreateLinuxWindow() — create the X11 window for the Linux entry point.
// The framebuffer config is chosen first (same attribs as
// OpenGLRenderer::CreateOpenGLContext) so the window visual matches the GLX
// context visual; the window is centred on the primary display and mapped
// immediately. The Window is stored in the global hwnd (as a void* via
// uintptr_t) so the renderer and WinSystem code can use it unchanged.
static bool CreateLinuxWindow()
{
#if defined(PLATFORM_LINUX)
    // XInitThreads() must be called before any XOpenDisplay() when Xlib is
    // used from more than one thread. The renderer, loader and main threads
    // all use X11 Display connections (the loader thread shares the
    // renderer's Display for its GLX context), so enable Xlib threading
    // here, before the first display is opened.
    if (!XInitThreads())
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[SYSTEM]: XInitThreads failed — X11 calls from worker threads may not be thread-safe");
#endif
    g_linuxDisplay = XOpenDisplay(nullptr);
    if (!g_linuxDisplay)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL,
            L"[SYSTEM]: Failed to open X11 display (is X running?).\n");
        return false;
    }

    const int screen = DefaultScreen(g_linuxDisplay);
    const int width  = config.myConfig.resolutionWidth;
    const int height = config.myConfig.resolutionHeight;
    const bool wantMSAA = config.myConfig.antiAliasingEnabled && config.myConfig.msaaEnabled;

    int fbAttribs[] =
    {
        GLX_X_RENDERABLE, True,
        GLX_DRAWABLE_TYPE, GLX_WINDOW_BIT,
        GLX_RENDER_TYPE, GLX_RGBA_BIT,
        GLX_X_VISUAL_TYPE, GLX_TRUE_COLOR,
        GLX_RED_SIZE, 8,
        GLX_GREEN_SIZE, 8,
        GLX_BLUE_SIZE, 8,
        GLX_ALPHA_SIZE, 8,
        GLX_DEPTH_SIZE, 24,
        GLX_STENCIL_SIZE, 8,
        GLX_DOUBLEBUFFER, True,
        GLX_SAMPLE_BUFFERS, wantMSAA ? 1 : 0,
        GLX_SAMPLES, wantMSAA ? 4 : 0,
        None
    };
    int fbCount = 0;
    GLXFBConfig* fbConfigs = glXChooseFBConfig(g_linuxDisplay, screen, fbAttribs, &fbCount);
    XVisualInfo* visual = nullptr;
    if (fbConfigs && fbCount > 0)
        visual = glXGetVisualFromFBConfig(g_linuxDisplay, fbConfigs[0]);

    ::Window window = 0;
    if (visual)
    {
        XSetWindowAttributes attrs{};
        attrs.colormap = XCreateColormap(g_linuxDisplay, RootWindow(g_linuxDisplay, screen),
                                         visual->visual, AllocNone);
        attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask |
                           ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                           StructureNotifyMask | FocusChangeMask;
        attrs.background_pixel = BlackPixel(g_linuxDisplay, screen);
        attrs.border_pixel = 0;
        const int x = (DisplayWidth(g_linuxDisplay, screen) - width) / 2;
        const int y = (DisplayHeight(g_linuxDisplay, screen) - height) / 2;
        window = XCreateWindow(g_linuxDisplay, RootWindow(g_linuxDisplay, screen),
                               x, y, static_cast<unsigned int>(width),
                               static_cast<unsigned int>(height), 0, visual->depth,
                               InputOutput, visual->visual,
                               CWColormap | CWEventMask | CWBackPixel | CWBorderPixel, &attrs);
        XFree(fbConfigs);
        XFree(visual);
    }
    else
    {
        // No GLX framebuffer config (no GLX on this X server): fall back to a
        // plain window with the default visual so the engine can still start
        // and report the problem through the normal log path.
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[SYSTEM]: No GLX framebuffer config — creating a plain X11 window.\n");
        window = XCreateSimpleWindow(g_linuxDisplay, RootWindow(g_linuxDisplay, screen),
                                     0, 0, static_cast<unsigned int>(width),
                                     static_cast<unsigned int>(height), 0,
                                     BlackPixel(g_linuxDisplay, screen),
                                     BlackPixel(g_linuxDisplay, screen));
        XSelectInput(g_linuxDisplay, window,
                     ExposureMask | KeyPressMask | KeyReleaseMask |
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                     StructureNotifyMask | FocusChangeMask);
    }

    if (!window)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to create X11 window.\n");
        XCloseDisplay(g_linuxDisplay);
        g_linuxDisplay = nullptr;
        return false;
    }

    // Window title (narrow form of MY_WINDOW_TITLE) and the close protocol.
    XStoreName(g_linuxDisplay, window, "CPGE by Daniel J. Hobson of Australia 2023-2026");
    g_wmDeleteWindow = XInternAtom(g_linuxDisplay, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(g_linuxDisplay, window, &g_wmDeleteWindow, 1);
    // CURSOR POLICY (matches Windows' WM_SETCURSOR): the system cursor is hidden over OUR window only - the game area, where the engine
    // draws its own cursor.  An X cursor defined on a window applies inside that window alone, and the title bar, its close / minimise
    // buttons and the borders belong to the window manager's frame around it, so the system cursor still shows there.  The cursor is a
    // 1 x 1 bitmap with an all-zero mask (fully transparent); the server keeps it while the window uses it, so our handles are freed at once.
    {
        static const char kBlankBits[1] = { 0 };
        const Pixmap blankMap = XCreateBitmapFromData(g_linuxDisplay, window, kBlankBits, 1, 1);
        if (blankMap != None)
        {
            XColor black{};
            const ::Cursor blankCursor = XCreatePixmapCursor(g_linuxDisplay, blankMap, blankMap, &black, &black, 0, 0);
            if (blankCursor != None) { XDefineCursor(g_linuxDisplay, window, blankCursor); XFreeCursor(g_linuxDisplay, blankCursor); }
            XFreePixmap(g_linuxDisplay, blankMap);
        }
    }
    XMapWindow(g_linuxDisplay, window);
    XFlush(g_linuxDisplay);

    hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(window));
    return true;
}

#elif defined(PLATFORM_ANDROID)

// Android entry-point helpers (NativeActivity via android_native_app_glue).
// The glue owns the activity lifecycle on its own thread and calls
// android_main() (below); these helpers bridge the glue event loop into the
// engine's RunEngine() main loop, which calls PumpPlatformMessages() once per
// iteration exactly like the Windows/Linux message pumps.
static void CloseEngineWindow(HINSTANCE /*hInstance*/)
{
    // No-op: the ANativeWindow is owned by the activity and is destroyed by
    // the system (APP_CMD_TERM_WINDOW), not by the engine.
}

// Set once android_main() has handed control to RunEngine(); a second
// APP_CMD_INIT_WINDOW after that means the window was recreated, which the
// renderers cannot rebind to (they bind their surface once at startup).
static bool s_androidEngineStarted = false;

// Phones/tablets: keep the screen awake and the system bars hidden. The window
// may only be changed from the Java UI thread, so this calls CpgeStayActive.apply().
// The class is in the APK's classes.dex, hence the activity's class loader
// (FindClass on a native thread only sees system classes). A failure is logged
// and the game carries on.
static void AndroidStayActive(struct android_app* app)
{
    if (!app || !app->activity || !app->activity->vm)
        return;

    JavaVM* vm = app->activity->vm;
    JNIEnv* env = nullptr;
    bool attachedHere = false;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK)
    {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
            return;
        attachedHere = true;            // only detach what we attached: other code may rely on the thread staying attached
    }

    bool applied = false;
    if (env->PushLocalFrame(8) == JNI_OK)   // frees the local references on an already-attached thread
    {
        jobject activity = app->activity->clazz;
        jclass activityClass = env->GetObjectClass(activity);
        jmethodID getLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
        jobject loader = getLoader ? env->CallObjectMethod(activity, getLoader) : nullptr;
        if (loader && !env->ExceptionCheck())
        {
            jclass loaderClass = env->GetObjectClass(loader);
            jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
            jstring name = env->NewStringUTF("com.ultimanium.cpge.CpgeStayActive");
            jclass helper = loadClass ? static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name)) : nullptr;
            if (helper && !env->ExceptionCheck())
            {
                jmethodID apply = env->GetStaticMethodID(helper, "apply", "(Landroid/app/Activity;)V");
                if (apply)
                {
                    env->CallStaticVoidMethod(helper, apply, activity);
                    applied = !env->ExceptionCheck();
                }
            }
        }
        if (env->ExceptionCheck())
            env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (attachedHere)
        vm->DetachCurrentThread();
    if (!applied)
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[Android] Could not apply the stay-active window settings.");
}

static void HandleAndroidAppCmd(struct android_app* app, int32_t cmd)
{
    switch (cmd)
    {
        case APP_CMD_INIT_WINDOW:
            // The window arrived. If the engine is already running, the window
            // was recreated (e.g. after the app was backgrounded): request a
            // clean shutdown instead of rendering into a dead surface.
            if (s_androidEngineStarted)
            {
                debug.logLevelMessage(LogLevel::LOG_WARNING,
                    L"[Android] Window recreated while the engine is running — requesting shutdown.");
                g_cpgeQuitRequested.store(true);
            }
            break;

        case APP_CMD_TERM_WINDOW:
            // The window is going away (the EGL/Vulkan surface is dead with
            // it): shut the engine down cleanly. Relaunching the app starts it
            // again from scratch.
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[Android] Window terminated — requesting shutdown.");
            g_cpgeQuitRequested.store(true);
            break;

        case APP_CMD_DESTROY:
            g_cpgeQuitRequested.store(true);
            break;

        case APP_CMD_LOST_FOCUS:
        case APP_CMD_GAINED_FOCUS:
            VectorPlatform::g_pointer.focused = (cmd == APP_CMD_GAINED_FOCUS);
            VectorPlatform::ClearTouches();         // a finger lifted while unfocused is never reported
            if (cmd == APP_CMD_GAINED_FOCUS)
                AndroidStayActive(app);             // re-applied each time: the system can restore the bars
            break;

        case APP_CMD_PAUSE:
        case APP_CMD_RESUME:
        case APP_CMD_START:
        case APP_CMD_STOP:
        case APP_CMD_WINDOW_RESIZED:
        case APP_CMD_CONTENT_RECT_CHANGED:
            // Lifecycle/focus/resize notifications have no engine hook yet:
            // the main loop keeps running (the OS throttles a backgrounded
            // app) and the renderers do not handle resize on Android yet.
            // Known Phase D limitation, logged at debug level only.
            (void)app;
            break;

        default:
            break;
    }
}

static int32_t HandleAndroidInputEvent(struct android_app* app, AInputEvent* event)
{
    (void)app;
    const int32_t type = AInputEvent_getType(event);

    if (type == AINPUT_EVENT_TYPE_KEY)
    {
        // Keyboard / gamepad button: the keyboard handler owns key events,
        // the joystick backend owns gamepad buttons (same split as Linux,
        // where KeyboardHandler owns the keyboard and evdev owns the pad).
        if (KeyboardHandler::GetInstance().HandleAndroidInputEvent(event))
            return 1;
        if (js.HandleAndroidInputEvent(event))
            return 1;
        return 0;
    }

    if (type == AINPUT_EVENT_TYPE_MOTION)
    {
        const int32_t source = AInputEvent_getSource(event);
        if ((source & AINPUT_SOURCE_JOYSTICK) != 0 || (source & AINPUT_SOURCE_GAMEPAD) != 0)
        {
            // Gamepad stick/trigger motion -> joystick backend.
            return js.HandleAndroidInputEvent(event) ? 1 : 0;
        }
        if ((source & AINPUT_SOURCE_TOUCHSCREEN) != 0)
        {
            // Touchscreen -> pointer (mouse) for the GUI, mirroring the X11
            // MotionNotify/ButtonPress handling in HandleLinuxEvent. Only
            // pointer 0 drives the GUI cursor; extra fingers are ignored.
            const float x = AMotionEvent_getX(event, 0);
            const float y = AMotionEvent_getY(event, 0);
            const int32_t action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
            // ENGINE CONSOLE GESTURES: while it is up, two fingers pinch its text larger or smaller and one finger dragged over the log scrolls it.
            // Neither reaches the game underneath.  conPinch stays set until every finger has lifted, so the finger left behind does nothing.
            static bool conPinch = false, conDrag = false;
            static float conSpread = 0.0f, conDragY = 0.0f;
            if (action == AMOTION_EVENT_ACTION_DOWN)
            {
                conPinch = false; conSpread = 0.0f;
                conDrag = consoleWindow.ContainsTextPoint(x, y);
                conDragY = y;
            }
            if (consoleWindow.bIsVisible && AMotionEvent_getPointerCount(event) >= 2)
            {
                const float dx = AMotionEvent_getX(event, 1) - x, dy = AMotionEvent_getY(event, 1) - y;
                const float spread = std::sqrt(dx * dx + dy * dy);
                // Only movement zooms; a finger arriving or leaving just sets a new starting distance.
                if (action == AMOTION_EVENT_ACTION_MOVE && conSpread > 1.0f && spread > 1.0f) consoleWindow.PinchZoom(spread / conSpread);
                conSpread = (action == AMOTION_EVENT_ACTION_POINTER_UP) ? 0.0f : spread;
                conPinch = true; conDrag = false;
            }
            if (conPinch)
            {
                VectorPlatform::ClearTouches();
                if (isLeftClicked) { isLeftClicked = false; guiManager.HandleAllInput(myMouseCoords, isLeftClicked); }
                if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) conPinch = false;
                return 1;
            }
            if (conDrag && action == AMOTION_EVENT_ACTION_MOVE) { consoleWindow.DragScroll(y - conDragY); conDragY = y; }
            // Every finger goes to the games' touch controls (except one that is scrolling the console).
            if (conDrag || action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL)
                VectorPlatform::ClearTouches();
            else
            {
                const size_t lifted = (action == AMOTION_EVENT_ACTION_POINTER_UP)
                    ? static_cast<size_t>((AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT)
                    : static_cast<size_t>(-1);
                for (size_t i = 0; i < AMotionEvent_getPointerCount(event); ++i)
                    VectorPlatform::SetTouch(AMotionEvent_getPointerId(event, i), AMotionEvent_getX(event, i), AMotionEvent_getY(event, i), i != lifted);
            }
            switch (action)
            {
                case AMOTION_EVENT_ACTION_DOWN:
                    cursorPos.x = static_cast<LONG>(x);
                    cursorPos.y = static_cast<LONG>(y);
                    myMouseCoords.x = x;
                    myMouseCoords.y = y;
                    isLeftClicked = true;
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                case AMOTION_EVENT_ACTION_UP:
                case AMOTION_EVENT_ACTION_CANCEL:
                    cursorPos.x = static_cast<LONG>(x);
                    cursorPos.y = static_cast<LONG>(y);
                    myMouseCoords.x = x;
                    myMouseCoords.y = y;
                    isLeftClicked = false;
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                case AMOTION_EVENT_ACTION_MOVE:
                    cursorPos.x = static_cast<LONG>(x);
                    cursorPos.y = static_cast<LONG>(y);
                    myMouseCoords.x = x;
                    myMouseCoords.y = y;
                    if (cursorPos.x >= winMetrics.width)
                        myMouseCoords.x = static_cast<float>(winMetrics.width - 1);
                    if (cursorPos.y >= winMetrics.height)
                        myMouseCoords.y = static_cast<float>(winMetrics.height - 1);
                    if (RenderAngle::Active())                                  // Render Angle: window pixels -> canvas pixels (GUI + menus)
                        RenderAnglePointerToCanvas(myMouseCoords, static_cast<float>(cursorPos.x), static_cast<float>(cursorPos.y));
                    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
                    break;
                default:
                    break;
            }
            return 1;
        }
    }

    return 0;
}

static bool PumpPlatformMessages()
{
    struct android_app* app = AndroidApp::GetApp();
    if (!app)
        return false;

    // Drain the glue looper without blocking: each pending source is
    // processed (app commands + input events) and the call reports whether
    // anything was handled, mirroring the PeekMessage cadence.
    // (ALooper_pollAll is marked unavailable by the NDK — it may ignore
    // wakes — so the loop polls once per event instead.)
    int ident;
    int events;
    struct android_poll_source* source = nullptr;
    bool handled = false;
    while ((ident = ALooper_pollOnce(0, nullptr, &events, reinterpret_cast<void**>(&source))) >= 0)
    {
        if (source)
            source->process(app, source);
        handled = true;
        if (app->destroyRequested)
        {
            g_cpgeQuitRequested.store(true);
            break;
        }
    }
    return handled;
}

#elif defined(PLATFORM_APPLE)

static void CloseEngineWindow(HINSTANCE /*hInstance*/) {}
// Apple: NSApplication (macOS) / UIApplication (iOS) owns the event loop on
// the main thread — AppleApp.mm runs it there and forwards keyboard / mouse /
// touch input to the engine.  The engine thread's PumpPlatformMessages() is
// therefore a no-op; returning false keeps the main loop's cadence unchanged.
static bool PumpPlatformMessages() { return false; }

#else // neither PLATFORM_WINDOWS, PLATFORM_LINUX, PLATFORM_ANDROID nor PLATFORM_APPLE

static void CloseEngineWindow(HINSTANCE /*hInstance*/) {}
static bool PumpPlatformMessages() { return false; }

#endif // PLATFORM_WINDOWS / PLATFORM_LINUX / PLATFORM_ANDROID / PLATFORM_APPLE


// *----------------------------------------------------------------------------------------------
// Program Start!
// *----------------------------------------------------------------------------------------------
#if defined(PLATFORM_WINDOWS)
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    // No Windows "Critical Error ... Unknown Hard Error" boxes: winmm's joystick driver can raise one when a pad is unplugged / re-found while it is being probed (it loads or touches the
    // device's driver mid-enumeration).  With SEM_FAILCRITICALERRORS the failed call simply returns an error, which the Joystick class already handles.
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    // Only one CPGE game may run: checked before any file, window or device is touched.
    if (!CpgeSingleInstance::Acquire())
    {
        CpgeSingleInstance::ShowAlreadyRunning();
        return EXIT_FAILURE;
    }
    // Initialize local Buffers.
    SecureZeroMemory(&winMetrics, sizeof(WindowMetrics));
    SecureZeroMemory(&errorMsg, sizeof(errorMsg));

    baseDir = sysUtils.Get_Current_Directory();

    // PUNPack first: the configuration file is stored encrypted and checksummed, so the library must be ready before it is read.
    punPack.Initialize();

    // Load in our Configuration file.
    config.loadConfig();

    #if defined(PLATFORM_WINDOWS)
        WindowsVersion winVer = sysUtils.GetWindowsVersion();
        if (winVer < WindowsVersion::WINVER_WIN10)
        {
            CpgeShowCriticalAlert(L"UNSUPPORTED WINDOWS VERSION", L"Please use Windows 10 SP1 64Bit or later.", 2);
            return EXIT_FAILURE;
        }
    #endif

    // Set DPI awareness before any Win32 window creation or display-mode query.
    // Must be called here — before RegisterClassEx / CreateWindowEx / AdjustWindowRect —
    // so every subsequent Win32 call returns physical pixels, matching what DXGI / WGL /
    // Vulkan surface allocation uses.  On a 200% scaled display without this, the window
    // is created at logical (half) dimensions while the swap chain renders at full physical
    // resolution, causing the "top-left quarter visible" fullscreen presentation bug.
    #if defined(PLATFORM_WINDOWS)
        DisableProcessWindowsGhosting();
        ConfigureProcessDpiAwareness();
    #endif

    // Create appropriate Renderer Interface
    if (CreateRendererInstance() != EXIT_SUCCESS)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to Renderer Instance.\n");
        return EXIT_FAILURE;
    }

    // Set up our Primary Window Class
    WNDCLASSEX wc = {};
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    // CS_OWNDC gives each OpenGL window its own persistent DC, required for WGL context creation
    #if defined(__USE_OPENGL__)
    if (renderer && renderer->RenderType == RendererType::RT_OpenGL)
        wc.style |= CS_OWNDC;
    #endif
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(LR_DEFAULTCOLOR);
    wc.lpszClassName = lpDEFAULT_NAME;
    wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION);

    // Did Primary Window Registration fail?
    if (!RegisterClassEx(&wc)) {
        // Yes! Report to User and Exit!
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to register window class.\n");
        return EXIT_FAILURE;
    }

    // Compute outer window size so the CLIENT area equals the configured resolution.
    // Windowed mode uses WS_WINDOWED_FIXED (no resize border / maximize) so the frame
    // is slightly thinner than WS_OVERLAPPEDWINDOW; AdjustWindowRect accounts for this.
    // Borderless and fullscreen override the style after creation so we use the fixed
    // style here — the override makes the initial style irrelevant for those modes.
    int wndOuterW = config.myConfig.resolutionWidth;
    int wndOuterH = config.myConfig.resolutionHeight;
    #if defined(PLATFORM_WINDOWS)
    {
        RECT wndRect = { 0, 0, config.myConfig.resolutionWidth, config.myConfig.resolutionHeight };
        AdjustWindowRect(&wndRect, WS_WINDOWED_FIXED, FALSE);
        wndOuterW = wndRect.right  - wndRect.left;
        wndOuterH = wndRect.bottom - wndRect.top;
    }
    #endif

    // Attempt to create our primary master window for our game!
    hwnd = CreateWindowEx(0, lpDEFAULT_NAME, MY_WINDOW_TITLE, WS_WINDOWED_FIXED,
        CW_USEDEFAULT, CW_USEDEFAULT, wndOuterW, wndOuterH,
        nullptr, nullptr, hInstance, nullptr);

    // Did we fail to create our primary window?
    if (!hwnd) {
        // Yes! Report to User and Exit!
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to create window.\n");
        return EXIT_FAILURE;
    }
    return RunEngine(hInstance, nCmdShow);
}

#elif defined(PLATFORM_LINUX)
// ----------------------------------------------------------------------------------------------
// Linux entry point: the same preamble as WinMain (base directory, config,
// renderer instance, window creation) and then the shared RunEngine() body.
// The X11 window is created by CreateLinuxWindow() above; the GLX context is
// created by OpenGLRenderer::CreateOpenGLContext() inside RunEngine().
// ----------------------------------------------------------------------------------------------
int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    // Only one CPGE game may run: checked before any file, window or device is touched.
    if (!CpgeSingleInstance::Acquire())
    {
        CpgeSingleInstance::ShowAlreadyRunning();
        return EXIT_FAILURE;
    }

    // Initialize local Buffers.
    SecureZeroMemory(&winMetrics, sizeof(WindowMetrics));
    SecureZeroMemory(&errorMsg, sizeof(errorMsg));

    baseDir = sysUtils.Get_Current_Directory();

    punPack.Initialize();                                    // PUNPack first: it decodes the sealed GameConfig.cfg
    // Load in our Configuration file.
    config.loadConfig();

    // Create appropriate Renderer Interface
    if (CreateRendererInstance() != EXIT_SUCCESS)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to Renderer Instance.\n");
        return EXIT_FAILURE;
    }

    // Create the X11 window (with a GLX-compatible visual) for the renderer.
    if (!CreateLinuxWindow())
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to create window.\n");
        return EXIT_FAILURE;
    }

    #if defined(__USE_VULKAN__)
        // VulkanRenderer::Initialize expects hInstance to carry the
        // xcb_connection_t* (hwnd already carries the xcb_window_t — the
        // same XID as the X11 Window created above). Share this thread's
        // Xlib display connection via XGetXCBConnection so Xlib and Vulkan
        // use one connection to the server; passing nullptr here would make
        // vkCreateXcbSurfaceKHR fail at runtime.
        HINSTANCE xcbConnection = reinterpret_cast<HINSTANCE>(XGetXCBConnection(g_linuxDisplay));
        return RunEngine(xcbConnection, 0);
    #else
        return RunEngine(nullptr, 0);
    #endif
}

#elif defined(PLATFORM_ANDROID)
// ----------------------------------------------------------------------------------------------
// Android entry point: NativeActivity via android_native_app_glue.
// The glue (compiled into the .so by Linux/CMakeLists.txt) exports
// ANativeActivity_onCreate, spawns this thread and calls android_main() with
// the android_app. The preamble mirrors WinMain / Linux main() (base directory,
// config, renderer instance) and then hands control to the shared RunEngine()
// body. The ANativeWindow arrives asynchronously through APP_CMD_INIT_WINDOW,
// so android_main blocks on the looper until the window exists.
// ----------------------------------------------------------------------------------------------
void android_main(struct android_app* app)
{
    // Only one CPGE game may run. A refused entry shows the dialog and only pumps its own
    // events until the activity is gone; no engine global is touched.
    if (!CpgeSingleInstance::Acquire())
    {
        CpgeSingleInstance::ShowAlreadyRunning(app);
        while (!app->destroyRequested)
        {
            int events = 0;
            struct android_poll_source* source = nullptr;
            if (ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0 && source)
                source->process(app, source);
        }
        return;
    }
    // Released on every way out, so the next launch in this process can start.
    struct InstanceRelease { ~InstanceRelease() { CpgeSingleInstance::Release(); } } instanceRelease;

    // Every way out of the engine must close the activity: returning from android_main alone leaves a dead
    // window that Android reports as "not responding".  The process is then ended, because the engine's
    // globals are not built to start a second time in the same process.  Declared after instanceRelease
    // so it runs first, and releases the instance itself (_exit runs no destructors).
    struct ActivityClose
    {
        struct android_app* app;
        ~ActivityClose()
        {
            app->onAppCmd = nullptr;                            // the engine is shut down: its handlers must not run
            app->onInputEvent = nullptr;
            if (!app->destroyRequested)
                ANativeActivity_finish(app->activity);
            while (!app->destroyRequested)                      // answer the shutdown commands until destroyed
            {
                int events = 0;
                struct android_poll_source* source = nullptr;
                if (ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0 && source)
                    source->process(app, source);
            }
            CpgeSingleInstance::Release();
            _exit(0);
        }
    } activityClose{ app };

    // The glue's android_app is the single source of truth for the activity
    // (asset manager, internal-storage path, window, input queue); every other
    // subsystem reads it through AndroidApp.
    AndroidApp::SetApp(app);
    app->onAppCmd = HandleAndroidAppCmd;
    app->onInputEvent = HandleAndroidInputEvent;

    // Wait for the window (blocking poll): the renderers bind their surface
    // once at startup, so there is nothing to do before APP_CMD_INIT_WINDOW.
    // (ALooper_pollAll is marked unavailable by the NDK — see
    // PumpPlatformMessages — so each iteration polls once.)
    int ident;
    int events;
    struct android_poll_source* source = nullptr;
    while (!app->window)
    {
        ident = ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source));
        if (ident >= 0 && source)
            source->process(app, source);
        if (app->destroyRequested)
            return;
    }

    // Initialize local Buffers.
    SecureZeroMemory(&winMetrics, sizeof(WindowMetrics));
    SecureZeroMemory(&errorMsg, sizeof(errorMsg));

    // Writable home: the activity's internal-storage directory (see
    // WinSystemAndroid::Get_Current_Directory). Read-only game data comes
    // from the APK asset manager (FileIO), never from here.
    baseDir = sysUtils.Get_Current_Directory();

    // Copy the game data out of the APK and run from internal storage (the games open files by path).
    const bool assetsReady = AndroidApp::InstallAssets([app]()
    {
        int pending = 0;
        struct android_poll_source* next = nullptr;
        while (!app->destroyRequested && ALooper_pollOnce(0, nullptr, &pending, reinterpret_cast<void**>(&next)) >= 0)
            if (next) next->process(app, next);
    });
    if (!assetsReady)
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[Android] Game assets could not be fully installed to internal storage.");
    if (app->destroyRequested)
        return;

    // WAIT FOR THE WINDOW AGAIN.  The asset copy above pumps the activity's commands while it runs (after an update it copies the whole game
    // data, which takes a while), and if the screen goes off or the app is sent to the background meanwhile, APP_CMD_TERM_WINDOW clears
    // app->window.  Starting the renderer with no window crashed in VulkanRenderer::CreateSurface (a null ANativeWindow); so block here until
    // the window is back (the user returns to the app), exactly as before the copy.
    while (!app->window)
    {
        ident = ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source));
        if (ident >= 0 && source)
            source->process(app, source);
        if (app->destroyRequested)
            return;
    }

    // GameConfig.cfg lives in internal storage (writable); a missing file
    // falls back to defaults and is saved there by loadConfig().
    if (!AndroidApp::GetInternalDataPath().empty())
        config.setConfigFile(sysUtils.widen(AndroidApp::GetInternalDataPath() + "/GameConfig.cfg"));

    punPack.Initialize();                                    // PUNPack first: it decodes the sealed GameConfig.cfg
    // Load in our Configuration file.
    config.loadConfig();

    // Create appropriate Renderer Interface
    if (CreateRendererInstance() != EXIT_SUCCESS)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to Renderer Instance.\n");
        return;
    }

    // The ANativeWindow is the engine's window handle (HWND is void* on
    // Android and carries the ANativeWindow* — see Platform.h). Both
    // renderers take it from hwnd: OpenGLRenderer::CreateOpenGLContext and
    // VulkanRenderer::Initialize (which stores it as m_nativeWindow).
    hwnd = reinterpret_cast<HWND>(app->window);

    s_androidEngineStarted = true;
    RunEngine(nullptr, 0);
    s_androidEngineStarted = false;
}

#elif defined(PLATFORM_APPLE)
// ----------------------------------------------------------------------------------------------
// Apple entry point: NSApplicationMain (macOS) / UIApplicationMain (iOS) via
// AppleApp.  AppKit/UIKit owns the main thread's event loop, so
// AppleApp::Run() spawns the engine thread (which waits for the CAMetalLayer,
// then runs the shared preamble + RunEngine() through AppleApp_RunEngine()
// below) and then runs the application loop on this thread; it returns only
// at quit.
// ----------------------------------------------------------------------------------------------
int main(int argc, char* argv[])
{
    return AppleApp::Run(argc, argv);
}

// AppleApp_RunEngine — the engine thread's entry, called by AppleApp.mm once
// the window / CAMetalLayer exists.  Mirrors the WinMain / Linux main() /
// android_main() preamble (buffers, base directory, config, renderer
// instance) and then hands control to the shared RunEngine() body.  The
// CAMetalLayer* arrives as a void* (the .mm side owns it); hwnd carries it
// (HWND is void* on Apple — see Platform.h).
extern "C" int AppleApp_RunEngine(void* metalLayer)
{
    // Only one CPGE game may run (same check as WinMain / Linux main() / android_main()).  SingleInstance.cpp's
    // Apple arm always succeeds today - LaunchServices already keeps one copy of a macOS / iOS app - but the call keeps
    // the entry points identical, so a future Apple lock needs no change here.
    if (!CpgeSingleInstance::Acquire())
    {
        CpgeSingleInstance::ShowAlreadyRunning();
        return EXIT_FAILURE;
    }

    // Initialize local Buffers.
    SecureZeroMemory(&winMetrics, sizeof(WindowMetrics));
    SecureZeroMemory(&errorMsg, sizeof(errorMsg));

    // Writable home (Application Support on macOS, Documents on iOS - see WinSystemMacOS / WinSystemIOS); AppleApp::Run
    // already made it the working directory, so relative paths resolve here too.
    baseDir = sysUtils.Get_Current_Directory();

    // Copy the game data out of the read-only bundle and run from the writable home (the games open AND write files by
    // path: high scores, replays, AI history, saves) - the Apple twin of AndroidApp::InstallAssets.
    if (!AppleApp::InstallAssets())
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[Apple] Game assets could not be fully installed to the writable data directory.");

    punPack.Initialize();                                    // PUNPack first: it decodes the sealed GameConfig.cfg
    // Load in our Configuration file.
    config.loadConfig();

    // Create appropriate Renderer Interface
    if (CreateRendererInstance() != EXIT_SUCCESS)
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to Renderer Instance.\n");
        return EXIT_FAILURE;
    }

    // The CAMetalLayer is the engine's window handle (MetalRenderer::
    // Initialize takes the layer from hwnd).
    hwnd = reinterpret_cast<HWND>(metalLayer);

    return RunEngine(nullptr, 0);
}

// AppleApp_HandleWheel - macOS mouse wheel / trackpad scroll, in the same 120-per-notch units as WM_MOUSEWHEEL (positive = up).  A trackpad
// reports small pixel deltas: about 12 make one notch, and the remainder is kept so slow scrolling still adds up.
extern "C" void AppleApp_HandleWheel(float deltaY, int32_t precise)
{
    static float remainder = 0.0f;
    remainder += precise ? deltaY / 12.0f : deltaY;
    const int notches = static_cast<int>(remainder);              // whole notches only (toward zero)
    if (notches == 0) return;
    remainder -= static_cast<float>(notches);
    guiManager.HandleMouseWheel(notches * 120);
}

#if defined(PLATFORM_IOS)
// AppleApp_HandleTouchEvent - one finger of an iOS touch (AppleApp.mm calls it for EVERY finger).  id = unique while the finger is down;
// action: 0 = down, 1 = up / cancel, 2 = move.  Every finger goes to VectorPlatform's touch table; only the first finger down drives the GUI cursor.
extern "C" void AppleApp_HandlePointerEvent(float x, float y, int32_t action);
extern "C" void AppleApp_HandleTouchEvent(int32_t id, float x, float y, int32_t action)
{
    VectorPlatform::SetTouch(id, x, y, action != 1);
    static int primaryId = -1;                                  // the finger that owns the GUI cursor (-1 = none)
    if (action == 0 && primaryId < 0) primaryId = id;
    if (id != primaryId) return;
    AppleApp_HandlePointerEvent(x, y, action);
    if (action == 1) primaryId = -1;                            // the next finger down takes over
}
#endif // PLATFORM_IOS

// AppleApp_HandlePointerEvent — pointer input bridge for AppleApp.mm
// (macOS mouse, iOS touch). AppleApp.mm converts the event to pixels in
// top-left-origin coordinates (the engine's convention, like Windows /
// Linux); this updates the engine pointer state and feeds the GUI.
// action: 0 = down, 1 = up / cancel, 2 = move. Mirrors the Android touch
// handler (HandleAndroidInputEvent) and the Linux motion handler.
// The view's size in the pointer's pixels, sent by AppleApp.mm with every mouse event (Render Angle pointer mapping on macOS).
extern "C" void AppleApp_SetPointerSpace(float width, float height)
{
    RenderAngle::PointerSpaceWRef() = width;
    RenderAngle::PointerSpaceHRef() = height;
}

extern "C" void AppleApp_HandlePointerEvent(float x, float y, int32_t action)
{
    cursorPos.x = static_cast<LONG>(x);
    cursorPos.y = static_cast<LONG>(y);
    myMouseCoords.x = x;
    myMouseCoords.y = y;
    if (action == 0)
        isLeftClicked = true;
    else if (action == 1)
        isLeftClicked = false;
    // The vector games read the pointer from VectorPlatform on every non-Windows platform (PollGameInput, the arcade menu,
    // How To Play ...), exactly as HandleLinuxEvent feeds it: position always, the left button on down / up.
    VectorPlatform::g_pointer.x = x;
    VectorPlatform::g_pointer.y = y;
    if (action == 0 || action == 1)
        VectorPlatform::SetButton(1, action == 0);
    // Clamp to the window (mirrors the Linux motion handler).
    if (cursorPos.x >= winMetrics.width)
        myMouseCoords.x = static_cast<float>(winMetrics.width - 1);
    if (cursorPos.y >= winMetrics.height)
        myMouseCoords.y = static_cast<float>(winMetrics.height - 1);
    if (RenderAngle::Active())                                  // Render Angle: window pixels -> canvas pixels (GUI + menus)
        RenderAnglePointerToCanvas(myMouseCoords, static_cast<float>(cursorPos.x), static_cast<float>(cursorPos.y));
    guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
}
#endif // PLATFORM_WINDOWS / PLATFORM_LINUX / PLATFORM_ANDROID / PLATFORM_APPLE

// ----------------------------------------------------------------------------------------------
// RunEngine() — the shared engine body used by every platform entry point.
// WinMain (Windows), main() (Linux), android_main() (Android) and
// AppleApp_RunEngine() (Apple) all do the same preamble first
// (base directory, config load, renderer instance, window creation) and
// then call this: exception-handler setup, subsystem init, renderer init,
// the main loop, and shutdown/cleanup. Platform-only calls inside are
// guarded with PLATFORM_WINDOWS / PLATFORM_LINUX so the Windows path is
// byte-for-byte the old WinMain body.
// ----------------------------------------------------------------------------------------------
static int RunEngine(HINSTANCE hInstance, int nCmdShow)
{
#if defined(NDEBUG)
    // Shipped Release build only (debug builds are expected to run under a
    // debugger). Not real protection — see AntiDebug.h — just a cheap check
    // that fails the same way any other startup error does: log, clean
    // shutdown, no special message or altered behaviour.
    if (CpgeAntiDebug::DebuggerAttached())
    {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Startup check failed.\n");
        CloseEngineWindow(hInstance);
        return EXIT_FAILURE;
    }
#endif

    // Initialize the exception handler for comprehensive error tracking
    if (!exceptionHandler.Initialize()) {
        debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to initialize exception handler - Aborting!");
        CloseEngineWindow(hInstance);
        return EXIT_FAILURE;
    }

    exceptionHandler.RecordFunctionCall("RunEngine");

    // On Windows the window is centred and shown here; on Linux the X11
    // window is already mapped by CreateLinuxWindow() (and
    // CenterSystemWindow is a no-op there).
#if defined(PLATFORM_WINDOWS)
    sysUtils.CenterSystemWindow(hwnd);
    ShowWindow(hwnd, nCmdShow);
#endif

    try
    {
    #if defined(PLATFORM_WINDOWS)
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Failed to initialize COM.");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

    #endif // PLATFORM_WINDOWS
    #if defined(PLATFORM_WINDOWS)
        if (FAILED(MFStartup(MF_VERSION))) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[SYSTEM]: Media Foundation startup failed - screen recording unavailable.");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }
    #endif // PLATFORM_WINDOWS

        // Detect and log every active audio endpoint so it is immediately clear which
        // physical device (headphones, speakers, headset mic, built-in mic, etc.) each
        // audio subsystem will route through. Check the debug log if audio goes to the
        // wrong output — the mismatch will be visible here.
        #if defined(PLATFORM_WINDOWS)
            DetectAndLogAudioDevices();
        #endif

        // Query the system logical processor count and log the recommended engine thread
        // layout.  This MUST be called before any SetThread() invocation so that:
        //   (a) the LP count is confirmed and logged as startup diagnostic info,
        //   (b) SetThread() can safely call PreferCore() knowing available LP indices.
        // All renderer, loader, FileIO, AI, and network threads are started after this point.
        #if defined(PLATFORM_WINDOWS) && defined(_DEBUG)
            threadManager.InitialiseThreadAffinity();
        #endif

        // Initialise our Randomizer system.
        if (!myRandomizer.Initialize()) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Randomizer initialization has failed - Aborting!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Initialise our Randomizer system.
        if (!fileIO.Initialize()) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"FileIO initialization has failed - Aborting!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Start the FileIO Thread Handler.
        if (!fileIO.StartFileIOThread()) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to start the FileIO thread");

            CloseEngineWindow(hInstance);
            return false;
        }

        // Initialise our Sound Manager
        if (!soundManager.Initialize(hwnd)) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Sound system initialization or loading failed.");

            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }
        soundManager.LoadAllSFX();

        // Restore audio levels that were saved in the config
        soundManager.SetGlobalVolume(static_cast<float>(config.myConfig.dialogVolume) / 64.0f);
        soundManager.SetAmbientVolume(static_cast<float>(config.myConfig.ambientVolume) / 64.0f);        // the looping background sounds (sirens, buzzes)
        #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
            ApplySystemMasterVolume(config.myConfig.masterVolume);
        #endif

        if (!FAST_MATH.Initialize())
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to initialize MATHPrecalc!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Initialize our Packer / UNPacker class
        if (!punPack.IsInitialized() && !punPack.Initialize())    // normally already initialised above, before the configuration was read
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to initialize PUNPack!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Initialize our GamingAI System.
        #if defined(__USE_GAMINGAI__)
            if (!gamingAI.Initialize())
            {
                debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to initialize GamingAI Management System!");
                CloseEngineWindow(hInstance);
                return EXIT_FAILURE;
            }
            // Keep the legacy behavioral analyzer alive alongside the bounded
            // game-history worker so live strategy snapshots are produced
            // during play, not only after a session has completed.
            if (!gamingAI.StartMonitoring())
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"[GamingAI] Live monitoring could not be started; using history strategy fallback.");
            // Development aid (Includes.h): the strategic AI self test - every scenario plus the benchmark, results in the log.
            #if defined(DEFINE_SIALS_SELFTEST)
                GamingAI::RunStrategySelfTest(true);
            #endif
        #endif

        // Vector game recording uses GamingAI's bounded event interface below.
        // Legacy SCENE_GAMEPLAY monitoring remains explicitly controlled by its API.

        // Obtain Window Metrics
        sysUtils.GetWindowMetrics(hwnd, winMetrics);

        // GetWindowMetrics reads the just-created windowed window, so in fullscreen exclusive
        // mode it returns the windowed size (e.g. 800x600) rather than the target resolution.
        // Override the client dimensions from config immediately so every subsystem initialised
        // before SetFullExclusive() — including renderer->Initialize() — sees the correct target.
        // SetFullExclusive() will re-confirm these from the actual back-buffer and update again.
        #if defined(PLATFORM_WINDOWS)
            if (config.myConfig.displayMode == 2)
            {
                winMetrics.width         = config.myConfig.resolutionWidth;
                winMetrics.height        = config.myConfig.resolutionHeight;
                winMetrics.clientWidth   = config.myConfig.resolutionWidth;
                winMetrics.clientHeight  = config.myConfig.resolutionHeight;
                winMetrics.borderWidth   = 0;
                winMetrics.titleBarHeight = 0;
            }
        #endif

        // Initialize the GamePlayer system with basic initialization
        gamePlayer.Initialize();
        PlayerInfo* player = gamePlayer.GetPlayerInfo(PLAYER_1);                                // Get player information

        // Get Singleton KeyboardHandler instance
        KeyboardHandler& keyboard = KeyboardHandler::GetInstance();

        // Configuration optimized for competitive gaming
        KeyboardConfig gamingConfig;
        gamingConfig.enableKeyLogging = false;                                                  // Disable for maximum performance
        gamingConfig.enableHotKeyBlocking = true;                                               // Block distracting OS shortcuts
        gamingConfig.enableKeyRepeat = false;                                                   // Disable repeat for precise control
        gamingConfig.enableMultiKeyDetection = true;                                            // Enable for complex shortcuts
        gamingConfig.maxCombinationKeys = 4;                                                    // Limit to 4 keys for performance

        // Initialize the keyboard handler with the gaming configuration
        if (!keyboard.Initialize(gamingConfig)) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to initialize Keyboard Management System!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Setup the Keyboard Handlers
        SetMyKeyUpHandler(keyboard);

        // Now Enable the keyboard system
        if (!keyboard.EnableKeyboardSystem())
        {
            // Handle enable failure
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Failed to enable the Keyboard System!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Now Initialise our Renderer
        renderer->Initialize(hwnd, hInstance);

        // Now Initialise our Shader Manager
        if (!shaderManager.Initialize(renderer))
        {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to initialize Shader Management System!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Apply the display mode from config.
        // SetDisplayMode() reads displayMode, resolutionWidth, resolutionHeight, and refreshRate
        // and applies the correct window and swap chain state:
        //   0 = Windowed            — normal window, restores swap chain to config resolution
        //   1 = BorderlessFullscreen — WS_POPUP + SetWindowPos to full monitor, swap chain stays windowed
        //   2 = ExclusiveFullscreen  — DXGI ResizeTarget + SetFullscreenState(TRUE) sequence
        // winMetrics.isFullScreen / isBorderless are written inside SetDisplayMode.
        // Cursor policy:
        //   Windowed / Borderless — OS cursor visible on title bar or outside the window;
        //                           hidden inside the client area by WM_SETCURSOR in WindowProc.
        //   Exclusive fullscreen  — OS cursor fully suppressed; engine renders its own cursor.
        if (!renderer->SetDisplayMode()) {
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[SYSTEM]: Requested display mode failed; restoring a bordered window.");
            if (!renderer->SetDisplayMode(DisplayMode::Windowed, config.myConfig.resolutionWidth,
                config.myConfig.resolutionHeight, config.myConfig.refreshRate)) {
                CpgeShowCriticalAlert(L"DISPLAY MODE FAILED", L"Unable to initialise the requested display mode or recover a windowed renderer.", 2);
                return EXIT_FAILURE;
            }
            config.myConfig.displayMode = 0;
        }
        // A rejected exclusive request must not leave a windowed fallback with
        // the OS cursor globally suppressed.
        if (winMetrics.isFullScreen) sysUtils.DisableMouseCursor();

        #if defined(_DEBUG)
            // Enable hot-reloading in debug builds
            shaderManager.EnableHotReloading(true);
            debug.logLevelMessage(LogLevel::LOG_INFO, L"ShaderManager initialized with hot-reloading enabled.");
        #else
            debug.logLevelMessage(LogLevel::LOG_INFO, L"ShaderManager initialized successfully.");
        #endif

        // Load all required shaders using the ShaderManager system
        if (!LoadAllShaders()) {
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[Initialization] Failed to load required shaders!");
            CloseEngineWindow(hInstance);
            return EXIT_FAILURE;
        }

        // Initialise our GUI Manager
        guiManager.Initialize(renderer.get());

        // Integrate the console window into GUIManager so it participates in the
        // z-order / exclusive-focus system alongside all other GUI windows.
        consoleWindow.CreateInGUIManager(guiManager);

        // Initialise our FX Manager
        fxManager.Initialize();

        // Initialize TTSManager (Text To Speech: Windows SAPI, Linux eSpeak-ng, Android JNI, Apple AVSpeechSynthesizer)
        #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
            // Initialise our TTS Manager
            if (!ttsManager.Initialize()) {
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"TTS system initialization failed - continuing without TTS");
            }
            else {
                #if defined(_DEBUG_TTSMANAGER_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"TTS system initialized successfully");
                #endif
            }
        #endif

        // Initialize Network Manager
        #if defined(__USE_NETWORKING__)
            if (!networkManager.Initialize()) {
                debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Network system initialization failed.");
                return EXIT_FAILURE;
            }
        #endif

        // Initialise our SceneManager
        scene.Initialize(renderer);

        // Load the models geometry cache if present; avoids a full GLTF/GLB re-parse on startup.
        scene.LoadCache(MODELS_CACHE_FILENAME);

        #ifdef __USE_SCRIPT_MANAGER__
            scriptManager.Initialize(&fxManager, &threadManager, &soundManager, &guiManager, &scene, &gamePlayer, nullptr, &js, &renderer->myCamera);

            // Route console command bar input to ScriptManager
            consoleWindow.SetCommandCallback([](const std::wstring& cmd) {
                std::string narrowCmd(cmd.begin(), cmd.end());
                scriptManager.ExecuteCommandLine(narrowCmd);
            });

            scriptManager.LoadSceneScript(SceneType::SCENE_INITIALISE);
            scriptManager.ExecuteScriptAsync();
        #endif

        // Force a Scene Jump Switch to the GAMEPLAY scene when in debug mode,
        // so we can get on with the game testing scene without having to wait
        // for all the other scenes to load & play through.
//        #if defined(_DEBUG)
//            scene.stSceneType = SceneType::SCENE_GAMEPLAY;
//            scene.SetGotoScene(SceneType::SCENE_NONE);
//        #else
            scene.stSceneType = SceneType::SCENE_INTRO;
            scene.SetGotoScene(SceneType::SCENE_INTRO_MOVIE);
            lastScenePhaseChangeTime = std::chrono::steady_clock::now();
//        #endif

        // Crash dumps only in release builds
        #if !defined(_DEBUG)
            exceptionHandler.SetCrashDumpEnabled(true);
        #endif

        // Start renderer and loader threads BEFORE any SetWindowPos call.
        // SetWindowPos with a size change fires WM_SIZE synchronously, which triggers
        // Resize() -> Clean2DTextures() -> m_d2dRenderTarget.Reset() and wipes D2D state
        // before the loader thread has a chance to load the ring texture.  Starting threads
        // first means any subsequent WM_SIZE executes through the designed resize path with
        // the loader already active.
        if (!renderer->StartRendererThreads())
        {
            CpgeShowCriticalAlert(L"CRITICAL ERROR", L"Problem Starting Renderer Threads!!!", 2);
        #if defined(PLATFORM_WINDOWS)
            PostQuitMessage(0);
        #endif
            return EXIT_FAILURE;
        }

        // Linux: the X11 window is created at the configured size by CreateLinuxWindow()
        // and the renderer owns its own geometry; Android uses the native window.
        // SetDisplayMode has already placed the window and sized the render
        // targets. Reapplying config geometry here would undo work-area fitting
        // or move a borderless window back onto the primary monitor.

//        std::wstring alert = L"This is an alert status message.\n\n"
//        L"Congratulations if you're seeing this window!\n"
//        L"It means the system initialized correctly.\n";

//        guiManager.CreateAlertWindow(alert);

        fxManager.FadeToImage(2.0f, 0.06f);
//        fxManager.StartScrollEffect(BlitObj2DIndexType::IMG_SCROLLBG1, FXSubType::ScrollRight, 2, 800, 600, 0.016f);
//        fxManager.StartScrollEffect(BlitObj2DIndexType::IMG_SCROLLBG2, FXSubType::ScrollRight, 4, 800, 600, 0.016f);
//        fxManager.StartScrollEffect(BlitObj2DIndexType::IMG_SCROLLBG3, FXSubType::ScrollRight, 8, 800, 600, 0.016f);

        // Start Sound Manager Thread.
        soundManager.StartPlaybackThread();

        // Initialise our MoviePlayer
        moviePlayer.Initialize(renderer, &threadManager);

        // Bind our Camera to the Joystick Controller.
        js.setCamera(&renderer->myCamera);
        // Configure for 3D usage (Like for FPS, TPS, 3D flight etc)
        js.ConfigureFor3DMovement();

        // Apply saved microphone volume from configuration (monitor and record stay in sync)
        screenRecorder.SetMicMonitorGain(static_cast<float>(config.myConfig.microphoneVolume));
        screenRecorder.SetMicRecordGain (static_cast<float>(config.myConfig.microphoneVolume));

        // Whenever the config window saves, immediately push new values to all live subsystems.
        config.setOnApplyCallback([](const MyConfig& cfg) {
            soundManager.SetGlobalVolume(static_cast<float>(cfg.dialogVolume) / 64.0f);
            soundManager.SetAmbientVolume(static_cast<float>(cfg.ambientVolume) / 64.0f);
            #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
                ApplySystemMasterVolume(cfg.masterVolume);
            #endif
            #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
                if (cfg.playMusic) {
                    if (modPlayer.IsPaused()) {
                        // Restart from pattern 0 with correct volume.
                        // Stop()+Play() is blocking so run it off the main thread.
                        uint8_t vol = static_cast<uint8_t>(std::clamp(cfg.musicVolume, 0, MAX_GLOBAL_VOLUME));
                        std::wstring musicFile = g_currentMusicFile;
                        std::thread([vol, musicFile]() {
                            modPlayer.Stop();
                            if (!musicFile.empty() && modPlayer.Play(musicFile))
                                modPlayer.SetVolume(vol);
                        }).detach();
                    } else if (modPlayer.IsPlaying()) {
                        modPlayer.SetVolume(static_cast<uint8_t>(std::clamp(cfg.musicVolume, 0, MAX_GLOBAL_VOLUME)));
                    }
                } else {
                    if (modPlayer.IsPlaying() && !modPlayer.IsPaused())
                        modPlayer.Pause();
                }
            #endif

            #if defined(__USE_MP3PLAYER__)
                // Music volume only; master volume is already applied to the output device above.
                // '::' selects the global MediaPlayer (WinMain has a local 'player' that shadows it).
                ::player.setVolume(static_cast<float>(std::clamp(cfg.musicVolume, 0, MAX_GLOBAL_VOLUME)) / 64.0f);
                ::player.applyPlayMusic(cfg.playMusic);
            #endif

            screenRecorder.SetMicMonitorGain(static_cast<float>(cfg.microphoneVolume));
            screenRecorder.SetMicRecordGain (static_cast<float>(cfg.microphoneVolume));
            #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
                // Always hand the volume to the speech engine, whether or not Text-to-Speech is switched on right now: the manager remembers it, so a line spoken after the
                // switch is turned on already uses the slider's value (it used to keep the old volume until the slider was moved again).
                if (ttsManager.GetPlaybackState() != TTSPlaybackState::STATE_ERROR)
                    ttsManager.SetVoiceVolume(static_cast<float>(cfg.TTSVolume));
            #endif
        });

        // Add TTS announcement for Startup Splash Screen (Windows SAPI,
        // Linux eSpeak-ng, Android platform TTS, Apple AVSpeechSynthesizer).
    #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
        if (config.myConfig.UseTTS)
        {
            if (ttsManager.GetPlaybackState() != TTSPlaybackState::STATE_ERROR) {
                ttsManager.SetSpeakerChannel(TTSSpeakerChannel::CHANNEL_BOTH);
                ttsManager.SetVoiceVolume(config.myConfig.TTSVolume);
                ttsManager.PlayAsync(L"This system uses the Cross Platform Gaming Engine by Daniel J. Hobson of Australia 2023 to 2026.");
            }
        }
    #endif // PLATFORM_WINDOWS || PLATFORM_LINUX

        //  --------------------------------------------------------------------------
        //  --- Main Loop ---
        //  --------------------------------------------------------------------------
        sysUtils.StartTimer();                                  // Start the system timer
        OpenStartMovieAndPlay();                                // Start the opening movie

        #if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
            // From here the main loop is running: fatal errors may now request
            // a quit (see Debug::EmitMessage). Startup errors above this point
            // are logged only, so a missing intro movie cannot kill the engine
            // before its first frame.
            g_cpgeMainLoopActive.store(true);
        #endif
        
        while (!g_cpgeQuitRequested.load())
        {
            CpgeShowPendingWarning();                          // yellow alert for a queued warning (CriticalAlert.cpp)
            // PumpPlatformMessages() dispatches ONE pending OS message (or X11
            // event) and returns true when it handled one, false when the
            // queue was empty — exactly the old PeekMessage/else cadence, so
            // a frame still runs only when no message was pending.
            if (PumpPlatformMessages())
            {
                if (g_cpgeQuitRequested.load())
                    break;
            }
            else
            //  --------------------------------------------------------------------------
            //  Your Main Loop code goes here!!!!!
            //  --------------------------------------------------------------------------
            {
                // Update key states for edge detection (call once per frame)
                keyboard.UpdateKeyStates();

                // RENDER ANGLE EMERGENCY RESET: Ctrl+Shift+Alt+0 puts the display angle back to 0 (normal), saves and restarts - the keyboard twin
                // of the configuration window's "Reset Angle" button, for when a rotated picture makes the pointer hard to use.  Read straight from
                // the keyboard handler, so an open GUI window cannot swallow it.  Only tested while an angle is set: no cost in normal use.
                #if CPGE_RENDER_ANGLE_SUPPORTED
                if (config.myConfig.renderAngle != 0)
                {
                    // Engine KeyCodes (either side of each modifier) work the same on Windows, Linux and macOS.
                    const KeyboardHandler& kb = KeyboardHandler::GetInstance();
                    const bool ctrl  = kb.IsKeyPressed(KeyCode::KEY_CTRL_LEFT)  || kb.IsKeyPressed(KeyCode::KEY_CTRL_RIGHT);
                    const bool shift = kb.IsKeyPressed(KeyCode::KEY_SHIFT_LEFT) || kb.IsKeyPressed(KeyCode::KEY_SHIFT_RIGHT);
                    const bool alt   = kb.IsKeyPressed(KeyCode::KEY_ALT_LEFT)   || kb.IsKeyPressed(KeyCode::KEY_ALT_RIGHT);
                    static bool angleResetDone = false;                             // one restart request only
                    if (!angleResetDone && ctrl && shift && alt && kb.IsKeyPressed(KeyCode::KEY_0))
                    {
                        angleResetDone = true;
                        RenderAngleResetAndRestart();
                    }
                }
                #endif

                // Poll for joystick connect/disconnect every 3 seconds.
                // joyGetPosEx is inexpensive but scanning all slots on every frame
                // is wasteful, so we throttle to once per 3000 ms.
                {
                    static ULONGLONG jsLastPollMs = 0;
                    ULONGLONG nowMs = GetTickCount64();
                    if (nowMs - jsLastPollMs >= 3000ULL) {
                        js.PollControllers();
                        jsLastPollMs = nowMs;
                    }
                }

                // Determine what Scene we are in, and execute code based on that.
                switch (scene.stSceneType)
                {
                    // Our Starting / CPGE Splash Screen / Movie Playback.
                    case SceneType::SCENE_INTRO:
                    {
                        try {
                            // Check if splash screen duration has elapsed and we haven't started scene switching yet
                            if ((sysUtils.CheckElapsedTime(11)) && (!scene.bSceneSwitching))
                            {
                                // The CPGE intro movie is 10 seconds long, so we give it a generous
                                // 11-second window before forcing the transition to the next scene.
                                // This ensures that even if there are minor hiccups in loading or playback,
                                // we won't cut off the intro prematurely. The extra second acts as a buffer to
                                // accommodate any unexpected delays while still providing a smooth user experience.
                                // OpenMovieAndPlay() now performs a fast per-file resource
                                // release internally, so no Stop()/Reset() is needed here.
                                scene.bSceneSwitching = true;
                                scene.SetGotoScene(SCENE_INTRO_MOVIE);
                                scene.InitiateScene();
                                scene.SetGotoScene(SCENE_NONE);
                                scene.bSceneSwitching = false;  // Prevent main loop from calling SwitchToMovieIntro again
                                OpenMovieAndPlay();
                                fxManager.FadeToImage(0.5f, 0.06f);
                                renderer->ResumeLoader();

                                #if defined(_DEBUG_SCENE_TRANSITION_)
                                    debug.logLevelMessage(LogLevel::LOG_INFO, L"[SCENE] Starting fade out from splash screen");
                                #endif
                            }
                        }
                        catch (const std::exception& e) {
                            debug.logLevelMessage(LogLevel::LOG_ERROR, L"[SCENE] Exception in SCENE_GAMETITLE: " +
                                std::wstring(e.what(), e.what() + strlen(e.what())));

                            // Force scene transition to prevent hanging
                            SwitchToMovieIntro();
                        }

                        // Continue normal splash screen processing if not switching scenes
                        break;
                    }

                    // Our Game Intro Movie Screen
                    case SceneType::SCENE_INTRO_MOVIE:
                    {
                        static bool loggedMovieEntry = false;
                        static int framesSinceMovieStart = 0;
                        static bool movieInitialized = false;

                        if (!loggedMovieEntry)
                        {
                            debug.logLevelMessage(LogLevel::LOG_INFO, L"[SCENE] Entered SCENE_INTRO_MOVIE");
                            loggedMovieEntry = true;
                            framesSinceMovieStart = 0;
                            movieInitialized = false;
                        }

                        framesSinceMovieStart++;

                        // Check if movie has been initialized (has duration > 0)
                        if (!movieInitialized && moviePlayer.GetDuration() > 0.0)
                        {
                            movieInitialized = true;
                            debug.logLevelMessage(LogLevel::LOG_INFO, L"[SCENE] Movie initialized successfully");
                        }

                        // CRITICAL: Only check for movie completion if:
                        // 1. Movie has been properly initialized (has duration > 0)
                        // 2. Movie was actually playing at some point
                        // 3. We've given enough time for the movie to start
                        static bool movieHasStarted = false;

                        // Check if movie has started playing
                        if (moviePlayer.IsPlaying() && moviePlayer.GetDuration() > 0.0)
                        {
                            movieHasStarted = true;
                        }

                        // Only check for completion after movie has started and sufficient time has passed
                        if (movieHasStarted && framesSinceMovieStart > 10 && (!moviePlayer.IsPlaying()) && (!scene.bSceneSwitching))
                        {
                            #if defined(_DEBUG_SCENE_TRANSITION_)
                                debug.logLevelMessage(LogLevel::LOG_INFO, L"[SCENE] Movie finished playing, starting scene transition");
                            #endif

                            scene.bSceneSwitching = true;
                            fxManager.FadeToBlack(1.0f, 0.06f);
                        }

                        if ((fxManager.IsFadeActive()) && (scene.bSceneSwitching))
                        {
                            break;
                        }
                        else
                        {
                            if (scene.bSceneSwitching)
                            {
                                #if defined(_DEBUG_SCENE_TRANSITION_)
                                    debug.logLevelMessage(LogLevel::LOG_INFO, L"[SCENE] Switching to game intro");
                                #endif

                                // Reset static variables for next time
                                framesSinceMovieStart = 0;
                                movieHasStarted = false;
                                movieInitialized = false;

                                SwitchToGameIntro();
                                break;
                            }
                        }

                        break;
                    }

                    // Game Title / Main Menu screen
                    case SceneType::SCENE_GAMETITLE:
                    {
                        guiManager.HandleAllInput(myMouseCoords, isLeftClicked);

                        #if defined(_DEBUG)
                            // Debug camera: gamepad/joystick drives the camera so the ship
                            // position in world space can be observed (debug builds only).
                            if (js.HasActiveControllers())
                            {
                                // Read deadzone-filtered axes; only move the camera when the
                                // stick is actually deflected so an idle pad never disturbs the view.
                                JoystickAxes axes = js.getNormalizedAxes(PLAYER_1);
                                if (axes.x  != 0.0f || axes.y  != 0.0f || axes.z  != 0.0f ||
                                    axes.rx != 0.0f || axes.ry != 0.0f || axes.rz != 0.0f)
                                {
                                    // Apply movement/rotation to the bound camera (3D mode)
                                    js.processJoystickMovement(PLAYER_1);
                                }
                            }
                        #endif
                        break;
                    }

                    // Our Main Game
                    case SceneType::SCENE_GAMEPLAY:
                    {
                        // Collect AI data if monitoring is active
                        if (gamingAI.IsMonitoring()) {
                            // Collect player position data for AI analysis
                            for (int playerID : gamePlayer.GetActivePlayerIDs()) {
                                const PlayerInfo* playerInfo = gamePlayer.GetPlayerInfo(playerID);
                                if (playerInfo != nullptr) {
                                    gamingAI.CollectPlayerPositionData(static_cast<uint32_t>(playerID), playerInfo->position2D);
                                }
                            }
                        }

                        // Handle events for all our Windows.
                        guiManager.HandleAllInput(myMouseCoords, isLeftClicked);

                        // Process joystick input only when at least one controller is active.
                        if (js.HasActiveControllers()) {
                            // Process joystick input for buttons
                            js.processJoystickInput();

                            // Process joystick movement (for the first joystick)
                            // This will update the camera in 3D mode or update internal 2D
                            // position in 2D mode
                            js.processJoystickMovement(PLAYER_1);

                            // If in 2D mode, get the current position (Joystick/Game pad example)
                            if (!js.is3DMode) {
                                float posX = js.getLastX();
                                float posY = js.getLastY();

                                // Use the 2D position to update game objects if using
                                // 2D Gaming preference....


                                #if defined(_DEBUG)
                                    debug.logLevelMessage(LogLevel::LOG_DEBUG,
                                        L"2D Position: X=" + std::to_wstring(posX) +
                                        L" Y=" + std::to_wstring(posY));
                                #endif
                            }
                        }

                        break;
                    }

                    default:
                        break;
                }

                // Recording toggle requested by HOME key — runs every scene.
                // Kept outside the scene switch so demonstration videos can be
                // recorded from splash, intro, gameplay, or any other scene.
                // Heavy MF initialisation happens here, not inside the WH_KEYBOARD_LL
                // hook, so the message pump is never blocked.
                if (bRecordingToggleRequested.exchange(false))
                {
                    // Recording master enable (Game Play option, METAL_DESIGN.md §8):
                    // when OFF, neither the menu entry nor HOME can start a
                    // recording — the request is consumed and ignored.  The menu
                    // entry is hidden in that state; HOME is a silent no-op.
                    // (The master switch only applies on mobile / Apple: on Windows / Linux HOME always works - RecordingGate::kMobileRecordingLimits.)
                    if (RecordingGate::kMobileRecordingLimits && !config.myConfig.enableRecording)
                    {
                        debug.logLevelMessage(LogLevel::LOG_INFO, L"[REC] Recording is disabled in Game Play options — toggle ignored.");
                    }
                    else if (screenRecorder.IsRecording() || gameplayRecorder.IsRecording())
                    {
                        // Stop whichever recorder is running.  gameplayRecorder
                        // has no start path in the CPGE base (its high-score
                        // start lives in Daniel's unmerged vector system), so
                        // in practice this stops screenRecorder; stopping both
                        // keeps the menu label truthful if it ever is running.
                        if (screenRecorder.IsRecording()) screenRecorder.StopRecording();
                        if (gameplayRecorder.IsRecording()) gameplayRecorder.StopRecording();
                        soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                        debug.logLevelMessage(LogLevel::LOG_INFO, L"[REC] Recording stopped.");
                        guiManager.RefreshGameMenuRecordingButton();
                    }
                    else if (!RecordingGate::CanStartRecording())
                    {
                        // 60 fps gate (METAL_DESIGN.md §8): the smoothed frame
                        // time has not held within the 15% recording reserve
                        // for 1.0 s — refuse the start.  One-shot warning,
                        // IsRecording() stays false, no file created, no
                        // encoder started, no throw, no quit.  The menu label
                        // already shows the reason (RECORDING OFF — BELOW
                        // 60 FPS); refresh it in case fps dropped after the
                        // menu was built.  Playback (movie or gameplay replay)
                        // is NOT a refusal condition — only frame rate gates.
                        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[REC] Recording refused — frame time above the 60 fps gate (needs sustained headroom).");
                        guiManager.RefreshGameMenuRecordingButton();
                    }
                    else
                    {
                        // Query the renderer for precise back-buffer dimensions.
                        // GetClientRect can disagree with the swap-chain on DPI-aware setups:
                        // DXGI/Vulkan may allocate in physical pixels while GetClientRect
                        // returns logical pixels. Using the renderer's reported dimensions
                        // avoids dimension mismatches that produce garbled or truncated video.
                        UINT recWidth = 0, recHeight = 0;
                        {
                            #if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
                                // DX11/DX12: read directly from the DXGI swap-chain descriptor.
                                IDXGISwapChain1* pSC = static_cast<IDXGISwapChain1*>(renderer->GetSwapChain());
                                DXGI_SWAP_CHAIN_DESC1 scDesc = {};
                                if (pSC && SUCCEEDED(pSC->GetDesc1(&scDesc)))
                                {
                                    recWidth  = scDesc.Width;
                                    recHeight = scDesc.Height;
                                }
                                else
                            #elif defined(__USE_VULKAN__)
                                // Vulkan: read from the VkExtent2D reported by the swapchain.
                                // m_loaderCommandPool race aside, dimensions must match CaptureFrame's
                                // m_swapchainExtent — GetClientRect returns logical pixels on DPI-scaled
                                // systems and can disagree with the physical swapchain extent.
                                if (auto* vr = dynamic_cast<VulkanRenderer*>(renderer.get()))
                                {
                                    VkExtent2D ext = vr->GetSwapchainExtent();
                                    if (ext.width > 0 && ext.height > 0)
                                    {
                                        recWidth  = ext.width;
                                        recHeight = ext.height;
                                    }
                                }
                                if (recWidth == 0 || recHeight == 0)
                            #endif
                            {
                            #if defined(PLATFORM_WINDOWS)
                                RECT clientRect = {};
                                GetClientRect(hwnd, &clientRect);
                                recWidth  = static_cast<UINT>(clientRect.right  - clientRect.left);
                                recHeight = static_cast<UINT>(clientRect.bottom - clientRect.top);
                            #else
                                // Linux: no GetClientRect — use the renderer's
                                // back-buffer size (winMetrics is synced from
                                // it on every resize).
                                recWidth  = static_cast<UINT>(winMetrics.clientWidth);
                                recHeight = static_cast<UINT>(winMetrics.clientHeight);
                            #endif
                            }
                        }

                        // Generate a unique timestamped filename so successive recordings
                        // never collide with an existing file held open by another process.
                    #if defined(PLATFORM_WINDOWS)
                        SYSTEMTIME st = {};
                        GetLocalTime(&st);
                        wchar_t recFile[64] = {};
                        swprintf_s(recFile, L"Assets\\recording_%04u%02u%02u_%02u%02u%02u.mp4",
                                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
                    #else
                        // POSIX local time (localtime_r); forward slashes: the
                        // Windows backslash path is not a valid Linux filename.
                        std::time_t recNow = std::time(nullptr);
                        std::tm recTm{};
                        localtime_r(&recNow, &recTm);
                        wchar_t recFile[64] = {};
                        swprintf(recFile, ARRAYSIZE(recFile), L"Assets/recording_%04d%02d%02d_%02d%02d%02d.mp4",
                                 recTm.tm_year + 1900, recTm.tm_mon + 1, recTm.tm_mday,
                                 recTm.tm_hour, recTm.tm_min, recTm.tm_sec);
                    #endif
                        std::wstring outPath = recFile;
                        if (screenRecorder.StartRecording(recWidth, recHeight, RecordFPS::FPS_60, outPath, MicMode::Mixed))
                        {
                            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                            debug.logLevelMessage(LogLevel::LOG_INFO, L"[REC] Recording started -> " + outPath);
                            guiManager.RefreshGameMenuRecordingButton();
                        }
                    }
                }

                // Recording stopped by the 60 fps gate on the render thread —
                // refresh the menu label.  The render thread never touches GUI
                // state itself; it only sets the flag (RecordingGate.h).
                if (RecordingGate::ConsumeStateChanged())
                    guiManager.RefreshGameMenuRecordingButton();

                // Close every volume OSD window (used when F2 debug OSD takes over)
                auto dismissAllVolOSDs = [&]() {
                    for (const char* id : {"mic_vol_osd", "music_vol_osd", "sfx_vol_osd", "master_vol_osd", "tts_vol_osd"})
                        if (guiManager.GetWindow(id)) guiManager.RemoveWindow(id);
                };
                // Close every OTHER volume OSD and the debug OSD (used when a volume OSD takes over)
                auto dismissOtherVolOSDs = [&](const std::string& keepID) {
                    renderer->bDebugOSDActive = false;
                    for (const char* id : {"mic_vol_osd", "music_vol_osd", "sfx_vol_osd", "master_vol_osd", "tts_vol_osd"})
                        if (std::string(id) != keepID && guiManager.GetWindow(id)) guiManager.RemoveWindow(id);
                };
                // Consume the F2 signal — close any open volume OSDs before the debug OSD appears
                if (bDismissAllSettingOSDs.exchange(false))
                    dismissAllVolOSDs();

                // Mic monitor volume — NUMPAD+ raises, NUMPAD- lowers, only while recording.
                // OSD sits bottom-centre and is removed automatically after 10 seconds.
                {
                    const std::string MIC_OSD     = "mic_vol_osd";
                    const float       OSD_W        = 380.0f;
                    const float       OSD_H        = 80.0f;
                    const float       OSD_MARGIN_B = 30.0f;   // gap above bottom edge

                    int adj = micVolumeAdjustRequest.exchange(0);
                    if (adj != 0 && screenRecorder.IsRecording())
                    {
                        dismissOtherVolOSDs(MIC_OSD);
                        float gain = screenRecorder.GetMicMonitorGain() + adj * 0.05f;
                        gain = gain < 0.0f ? 0.0f : (gain > 1.0f ? 1.0f : gain);
                        screenRecorder.SetMicMonitorGain(gain);
                        screenRecorder.SetMicRecordGain (gain);
                        config.myConfig.microphoneVolume = gain;

                        if (!guiManager.GetWindow(MIC_OSD))
                        {
                            // Centre horizontally, sit near the bottom of the client area
                            float posX = (winMetrics.width  - OSD_W) * 0.5f;
                            float posY =  winMetrics.height - OSD_H - OSD_MARGIN_B;

                            guiManager.CreateMyWindow(MIC_OSD, GUIWindowType::Standard,
                                Vector2(posX, posY), Vector2(OSD_W, OSD_H),
                                MyColor(15, 15, 15, 220), -1);

                            if (auto w = guiManager.GetWindow(MIC_OSD))
                            {
                                // Title row
                                GUIControl title;
                                title.id          = "mic_vol_title";
                                title.type        = GUIControlType::TextArea;
                                title.position    = Vector2(posX + 12.0f, posY + 8.0f);
                                title.size        = Vector2(OSD_W - 24.0f, 24.0f);
                                title.lblFontSize = 11.0f;
                                title.txtColor    = MyColor(255, 200, 60, 255);
                                title.bgColor     = MyColor(0, 0, 0, 0);
                                title.label       = L"  *  Mic Monitor Settings";
                                w->AddControl(title);

                                // Value row
                                GUIControl value;
                                value.id          = "mic_vol_value";
                                value.type        = GUIControlType::TextArea;
                                value.position    = Vector2(posX + 12.0f, posY + 40.0f);
                                value.size        = Vector2(OSD_W - 24.0f, 28.0f);
                                value.lblFontSize = 14.0f;
                                value.txtColor    = MyColor(255, 255, 255, 255);
                                value.bgColor     = MyColor(0, 0, 0, 0);
                                w->AddControl(value);
                            }
                        }

                        // Update value label (index 1) with current percentage
                        if (auto w = guiManager.GetWindow(MIC_OSD); w && w->controls.size() >= 2)
                        {
                            int pct = static_cast<int>(screenRecorder.GetMicMonitorGain() * 100.0f + 0.5f);
                            w->controls[1].label =
                                L"  Monitor Volume:  " + std::to_wstring(pct) + L"%"
                                + (pct == 0   ? L"  (muted)" :
                                   pct >= 100 ? L"  (max)"   : L"");
                        }
                        micOSDLastShown = std::chrono::steady_clock::now();
                    }

                    // Auto-remove OSD 10 seconds after the last adjustment
                    if (guiManager.GetWindow(MIC_OSD))
                    {
                        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - micOSDLastShown).count();
                        if (elapsed >= 5)
                            guiManager.RemoveWindow(MIC_OSD);
                    }
                }

                // Music volume — ALT+NUMPAD+ raises, ALT+NUMPAD- lowers. Range: 0-MAX_GLOBAL_VOLUME.
                // OSD sits bottom-centre and is removed automatically after 10 seconds.
                {
                    const std::string MUSIC_OSD    = "music_vol_osd";
                    const float       OSD_W        = 380.0f;
                    const float       OSD_H        = 80.0f;
                    const float       OSD_MARGIN_B = 30.0f;

                    int adj = musicVolumeAdjustRequest.exchange(0);
                    if (adj != 0)
                    {
                        dismissOtherVolOSDs(MUSIC_OSD);
                        int vol = config.myConfig.musicVolume + adj;
                        vol = vol < 0 ? 0 : (vol > MAX_GLOBAL_VOLUME ? MAX_GLOBAL_VOLUME : vol);
                        config.myConfig.musicVolume = vol;

                        #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
                            modPlayer.SetVolume(static_cast<uint8_t>(vol));
                        #endif

                        #if defined(__USE_MP3PLAYER__)
                            // '::' selects the global MediaPlayer - WinMain has a local
                            // 'PlayerInfo* player' (game player info) that shadows it here.
                            ::player.setVolume(static_cast<float>(vol) / 64.0f);
                        #endif

                        if (!guiManager.GetWindow(MUSIC_OSD))
                        {
                            float posX = (winMetrics.width  - OSD_W) * 0.5f;
                            float posY =  winMetrics.height - OSD_H - OSD_MARGIN_B;

                            guiManager.CreateMyWindow(MUSIC_OSD, GUIWindowType::Standard,
                                Vector2(posX, posY), Vector2(OSD_W, OSD_H),
                                MyColor(15, 15, 15, 220), -1);

                            if (auto w = guiManager.GetWindow(MUSIC_OSD))
                            {
                                GUIControl title;
                                title.id          = "music_vol_title";
                                title.type        = GUIControlType::TextArea;
                                title.position    = Vector2(posX + 12.0f, posY + 8.0f);
                                title.size        = Vector2(OSD_W - 24.0f, 24.0f);
                                title.lblFontSize = 11.0f;
                                title.txtColor    = MyColor(255, 200, 60, 255);
                                title.bgColor     = MyColor(0, 0, 0, 0);
                                title.label       = L"  *  Music Volume";
                                w->AddControl(title);

                                GUIControl value;
                                value.id          = "music_vol_value";
                                value.type        = GUIControlType::TextArea;
                                value.position    = Vector2(posX + 12.0f, posY + 40.0f);
                                value.size        = Vector2(OSD_W - 24.0f, 28.0f);
                                value.lblFontSize = 14.0f;
                                value.txtColor    = MyColor(255, 255, 255, 255);
                                value.bgColor     = MyColor(0, 0, 0, 0);
                                w->AddControl(value);
                            }
                        }

                        if (auto w = guiManager.GetWindow(MUSIC_OSD); w && w->controls.size() >= 2)
                        {
                            w->controls[1].label =
                                L"  Volume:  " + std::to_wstring(config.myConfig.musicVolume) + L" / 64"
                                + (config.myConfig.musicVolume == 0  ? L"  (muted)" :
                                   config.myConfig.musicVolume == MAX_GLOBAL_VOLUME ? L"  (max)"   : L"");
                        }
                        musicOSDLastShown = std::chrono::steady_clock::now();
                    }

                    if (guiManager.GetWindow(MUSIC_OSD))
                    {
                        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - musicOSDLastShown).count();
                        if (elapsed >= 5)
                            guiManager.RemoveWindow(MUSIC_OSD);
                    }
                }

                // SFX volume — CTRL+NUMPAD+ raises, CTRL+NUMPAD- lowers. Range: 0-${MAX_GLOBAL_VOLUME}.
                // Maps to soundManager.SetGlobalVolume(); OSD auto-removed after 10 seconds.
                {
                    const std::string SFX_OSD     = "sfx_vol_osd";
                    const float       OSD_W        = 380.0f;
                    const float       OSD_H        = 80.0f;
                    const float       OSD_MARGIN_B = 30.0f;

                    int adj = sfxVolumeAdjustRequest.exchange(0);
                    if (adj != 0)
                    {
                        dismissOtherVolOSDs(SFX_OSD);
                        int vol = config.myConfig.dialogVolume + adj;
                        vol = vol < 0 ? 0 : (vol > MAX_GLOBAL_VOLUME ? MAX_GLOBAL_VOLUME : vol);
                        config.myConfig.dialogVolume = vol;
                        soundManager.SetGlobalVolume(static_cast<float>(vol) / 64.0f);

                        if (!guiManager.GetWindow(SFX_OSD))
                        {
                            float posX = (winMetrics.width  - OSD_W) * 0.5f;
                            float posY =  winMetrics.height - OSD_H - OSD_MARGIN_B;

                            guiManager.CreateMyWindow(SFX_OSD, GUIWindowType::Standard,
                                Vector2(posX, posY), Vector2(OSD_W, OSD_H),
                                MyColor(15, 15, 15, 220), -1);

                            if (auto w = guiManager.GetWindow(SFX_OSD))
                            {
                                GUIControl title;
                                title.id          = "sfx_vol_title";
                                title.type        = GUIControlType::TextArea;
                                title.position    = Vector2(posX + 12.0f, posY + 8.0f);
                                title.size        = Vector2(OSD_W - 24.0f, 24.0f);
                                title.lblFontSize = 11.0f;
                                title.txtColor    = MyColor(255, 200, 60, 255);
                                title.bgColor     = MyColor(0, 0, 0, 0);
                                title.label       = L"  *  SFX Volume";
                                w->AddControl(title);

                                GUIControl value;
                                value.id          = "sfx_vol_value";
                                value.type        = GUIControlType::TextArea;
                                value.position    = Vector2(posX + 12.0f, posY + 40.0f);
                                value.size        = Vector2(OSD_W - 24.0f, 28.0f);
                                value.lblFontSize = 14.0f;
                                value.txtColor    = MyColor(255, 255, 255, 255);
                                value.bgColor     = MyColor(0, 0, 0, 0);
                                w->AddControl(value);
                            }
                        }

                        if (auto w = guiManager.GetWindow(SFX_OSD); w && w->controls.size() >= 2)
                        {
                            w->controls[1].label =
                                L"  Volume:  " + std::to_wstring(config.myConfig.dialogVolume) + L" / 64"
                                + (config.myConfig.dialogVolume == 0  ? L"  (muted)" :
                                   config.myConfig.dialogVolume == MAX_GLOBAL_VOLUME ? L"  (max)"   : L"");
                        }
                        sfxOSDLastShown = std::chrono::steady_clock::now();
                    }

                    if (guiManager.GetWindow(SFX_OSD))
                    {
                        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - sfxOSDLastShown).count();
                        if (elapsed >= 5)
                            guiManager.RemoveWindow(SFX_OSD);
                    }
                }

                // Master volume — CTRL+SHIFT+NUMPAD+ raises, CTRL+SHIFT+NUMPAD- lowers. Range: 0-${MAX_GLOBAL_VOLUME}.
                // Applies to the Windows default audio endpoint; OSD auto-removed after 10 seconds.
                {
                    const std::string MASTER_OSD  = "master_vol_osd";
                    const float       OSD_W        = 380.0f;
                    const float       OSD_H        = 80.0f;
                    const float       OSD_MARGIN_B = 30.0f;

                    int adj = masterVolumeAdjustRequest.exchange(0);
                    if (adj != 0)
                    {
                        dismissOtherVolOSDs(MASTER_OSD);
                        int vol = config.myConfig.masterVolume + adj;
                        vol = vol < 0 ? 0 : (vol > MAX_GLOBAL_VOLUME ? MAX_GLOBAL_VOLUME : vol);
                        config.myConfig.masterVolume = vol;
                        #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
                            ApplySystemMasterVolume(vol);
                        #endif

                        if (!guiManager.GetWindow(MASTER_OSD))
                        {
                            float posX = (winMetrics.width  - OSD_W) * 0.5f;
                            float posY =  winMetrics.height - OSD_H - OSD_MARGIN_B;

                            guiManager.CreateMyWindow(MASTER_OSD, GUIWindowType::Standard,
                                Vector2(posX, posY), Vector2(OSD_W, OSD_H),
                                MyColor(15, 15, 15, 220), -1);

                            if (auto w = guiManager.GetWindow(MASTER_OSD))
                            {
                                GUIControl title;
                                title.id          = "master_vol_title";
                                title.type        = GUIControlType::TextArea;
                                title.position    = Vector2(posX + 12.0f, posY + 8.0f);
                                title.size        = Vector2(OSD_W - 24.0f, 24.0f);
                                title.lblFontSize = 11.0f;
                                title.txtColor    = MyColor(255, 200, 60, 255);
                                title.bgColor     = MyColor(0, 0, 0, 0);
                                title.label       = L"  *  Master Volume (System)";
                                w->AddControl(title);

                                GUIControl value;
                                value.id          = "master_vol_value";
                                value.type        = GUIControlType::TextArea;
                                value.position    = Vector2(posX + 12.0f, posY + 40.0f);
                                value.size        = Vector2(OSD_W - 24.0f, 28.0f);
                                value.lblFontSize = 14.0f;
                                value.txtColor    = MyColor(255, 255, 255, 255);
                                value.bgColor     = MyColor(0, 0, 0, 0);
                                w->AddControl(value);
                            }
                        }

                        if (auto w = guiManager.GetWindow(MASTER_OSD); w && w->controls.size() >= 2)
                        {
                            w->controls[1].label =
                                L"  Volume:  " + std::to_wstring(config.myConfig.masterVolume) + L" / " + std::to_wstring(MAX_GLOBAL_VOLUME)
                                + (config.myConfig.masterVolume == 0  ? L"  (muted)" :
                                   config.myConfig.masterVolume == MAX_GLOBAL_VOLUME ? L"  (max)"   : L"");
                        }
                        masterOSDLastShown = std::chrono::steady_clock::now();
                    }

                    if (guiManager.GetWindow(MASTER_OSD))
                    {
                        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - masterOSDLastShown).count();
                        if (elapsed >= 5)
                            guiManager.RemoveWindow(MASTER_OSD);
                    }
                }

                #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_APPLE)
                // TTS volume — CTRL+ALT+NUMPAD+ raises, CTRL+ALT+NUMPAD- lowers. Range: 0.0-1.0 (step 0.05).
                // Applied immediately to ttsManager and persisted in config; OSD auto-removed after 10 seconds.
                {
                    const std::string TTS_OSD     = "tts_vol_osd";
                    const float       OSD_W        = 380.0f;
                    const float       OSD_H        = 80.0f;
                    const float       OSD_MARGIN_B = 30.0f;

                    int adj = ttsVolumeAdjustRequest.exchange(0);
                    if (adj != 0)
                    {
                        dismissOtherVolOSDs(TTS_OSD);
                        long double vol = config.myConfig.TTSVolume + adj * 0.05;
                        vol = vol < 0.0 ? 0.0 : (vol > 1.0 ? 1.0 : vol);
                        config.myConfig.TTSVolume = vol;
                        ttsManager.SetVoiceVolume(static_cast<float>(vol));

                        if (!guiManager.GetWindow(TTS_OSD))
                        {
                            float posX = (winMetrics.width  - OSD_W) * 0.5f;
                            float posY =  winMetrics.height - OSD_H - OSD_MARGIN_B;

                            guiManager.CreateMyWindow(TTS_OSD, GUIWindowType::Standard,
                                Vector2(posX, posY), Vector2(OSD_W, OSD_H),
                                MyColor(15, 15, 15, 220), -1);

                            if (auto w = guiManager.GetWindow(TTS_OSD))
                            {
                                GUIControl title;
                                title.id          = "tts_vol_title";
                                title.type        = GUIControlType::TextArea;
                                title.position    = Vector2(posX + 12.0f, posY + 8.0f);
                                title.size        = Vector2(OSD_W - 24.0f, 24.0f);
                                title.lblFontSize = 11.0f;
                                title.txtColor    = MyColor(255, 200, 60, 255);
                                title.bgColor     = MyColor(0, 0, 0, 0);
                                title.label       = L"  *  TTS Volume";
                                w->AddControl(title);

                                GUIControl value;
                                value.id          = "tts_vol_value";
                                value.type        = GUIControlType::TextArea;
                                value.position    = Vector2(posX + 12.0f, posY + 40.0f);
                                value.size        = Vector2(OSD_W - 24.0f, 28.0f);
                                value.lblFontSize = 14.0f;
                                value.txtColor    = MyColor(255, 255, 255, 255);
                                value.bgColor     = MyColor(0, 0, 0, 0);
                                w->AddControl(value);
                            }
                        }

                        if (auto w = guiManager.GetWindow(TTS_OSD); w && w->controls.size() >= 2)
                        {
                            int pct = static_cast<int>(config.myConfig.TTSVolume * 100.0 + 0.5);
                            w->controls[1].label =
                                L"  Volume:  " + std::to_wstring(pct) + L"%"
                                + (pct == 0   ? L"  (muted)" :
                                   pct == 100 ? L"  (max)"   : L"");
                        }
                        ttsOSDLastShown = std::chrono::steady_clock::now();
                    }

                    if (guiManager.GetWindow(TTS_OSD))
                    {
                        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - ttsOSDLastShown).count();
                        if (elapsed >= 5)
                            guiManager.RemoveWindow(TTS_OSD);
                    }
                }
                #endif // PLATFORM_WINDOWS

				// --- Direct X 11 Rendering inline safety calls NON Threaded ---
                #if !defined(RENDERER_IS_THREAD) && defined(__USE_DIRECTX_11__)
					// Render the frame
                    renderer->RenderFrame();
                #endif

                // --- Direct X 12 Rendering inline safety calls NON Threaded ---
                #if !defined(RENDERER_IS_THREAD) && defined(__USE_DIRECTX_12__)
                    renderer->RenderFrame();
                #endif

                // --- OpenGL Rendering inline safety calls NON Threaded ---
                #if !defined(RENDERER_IS_THREAD) && defined(__USE_OPENGL__)
                    renderer->RenderFrame();
                #endif

                // --- Vulkan Rendering inline safety calls NON Threaded ---
                #if !defined(RENDERER_IS_THREAD) && defined(__USE_VULKAN__)
                    renderer->RenderFrame();
                #endif
            }
            #if !defined(PLATFORM_WINDOWS) && defined(RENDERER_IS_THREAD)
                // Linux / Android: the render thread draws, so this loop only pumps events and watches scenes.  Without a pause it
                // spins a whole core, which heats a phone and slows the render thread through throttling.
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            #endif
        } // End of main loop (exits when g_cpgeQuitRequested is set)

        #if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
            g_cpgeMainLoopActive.store(false);
        #endif
    }
    catch (const std::exception& e)
    {
        // Log the exception with context
        exceptionHandler.LogException(e, "RunEngine");
    }

	// Save our Configuration file, Do this here, in-case cleanup fails
    config.saveConfig();

    if (moviePlayer.IsPlaying())
       moviePlayer.Stop();

//    fxManager.StopScrollEffect(BlitObj2DIndexType::IMG_SCROLLBG1);


    switch (scene.stSceneType)
    {
        case SceneType::SCENE_INTRO:
        {
            // Stop the 3D Starfield effect
            if (fxManager.starfieldID > 0)
            {
                fxManager.StopStarfield();
                break;
            }
        }

        default:
            break;
    }

    // Save the models geometry cache before releasing scene and model data.
    scene.SaveCache(MODELS_CACHE_FILENAME);

    // Now Release FXManager
    fxManager.CleanUp();
    // We are Now finished with Scene Management
    scene.CleanUp();

    // TTS Stop
    #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID) || defined(PLATFORM_APPLE)
        if (config.myConfig.UseTTS)
        {
            ttsManager.Stop();                          // Stop immediately
            ttsManager.CleanUp();
        }
    #endif

    // Release our Shader Management System.
    shaderManager.CleanUp();

    // Stop screen recorder before the renderer releases the D3D11 device,
    // so the staging texture ComPtr is dropped while the device is still alive.
    screenRecorder.StopRecording();

#if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    // Linux/Android shutdown order (crash fix): stop and join the worker
    // threads BEFORE the renderer is torn down. The render thread keeps
    // running frames into freed renderer resources (reflection-probe
    // buffers, GLX context, X11 display) if it is still alive when
    // renderer->Cleanup() runs, and the loader thread can restart music
    // playback after modPlayer.Shutdown() below. threadManager.Cleanup()
    // sets bIsShuttingDown and joins the worker threads; it is idempotent,
    // so the Windows-only call at the end of this function is skipped on
    // these platforms.
    // The AI thread MUST be stopped first: GamingAI::AIThreadTasking()
    // only exits when m_shouldShutdown is set by EndMonitoring()/Cleanup()
    // - it does not watch bIsShuttingDown - so joining it before the AI
    // shutdown deadlocks (verified by gdb: main stuck in join() at
    // ThreadManager.cpp:622 while the AI thread waited on its 500 ms
    // condition-variable timeout). EndMonitoring() and Cleanup() are both
    // idempotent, so the shared calls below become safe no-ops.
    #if defined(__USE_GAMINGAI__)
        gamingAI.EndMonitoring();
        gamingAI.Cleanup();
    #endif
    threadManager.Cleanup();
#elif defined(PLATFORM_MACOS) || defined(PLATFORM_IOS)
    // Apple shutdown order: the same join-before-teardown as Linux/Android
    // — the render thread must not outlive the renderer. No Apple entry
    // point calls RunEngine() yet, so this arm is latent today; it exists
    // so the final Windows-only threadManager.Cleanup() below is not the
    // only join and Apple does not silently skip joining the workers.
    #if defined(__USE_GAMINGAI__)
        gamingAI.EndMonitoring();
        gamingAI.Cleanup();
    #endif
    threadManager.Cleanup();
#endif

    // Release the Renderer System.
    renderer->Cleanup();

    renderer->SetWindowedScreen();

    // Force Stop AI monitoring and Clean-Up
    #if defined(__USE_GAMINGAI__)
        gamingAI.EndMonitoring();
        gamingAI.Cleanup();
    #endif

    // Clean up the GamePlayer Manager
    gamePlayer.Cleanup();

    // Clean up Network Manager
    #if defined(__USE_NETWORKING__)
        networkManager.Cleanup();
    #endif

    // Cleanup Cached Base Models
//    for (int i = 0; i < MAX_MODELS; i++)
//        models[i].DestroyModel();

    // Stop and Cleanup the Keyboard Handler system.
    KeyboardHandler& keyboard = KeyboardHandler::GetInstance();
    keyboard.DisableKeyboardSystem();
    keyboard.Cleanup();

    // Stop and Terminate SoundManager system.
    soundManager.StopPlaybackThread();
    soundManager.CleanUp();

    AssetCache::Flush();                                    // finish any decoded-image cache write before PUNPack goes away
    // Destory our PUNPack Class.
    punPack.Cleanup();

    // Destory our Created system window.
    sysUtils.DestroySystemWindow(hInstance, hwnd, lpDEFAULT_NAME);

    // Stop Music Playback.
    #if defined(__USE_MP3PLAYER__)
        player.stop();
    #endif
    
    #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
        modPlayer.Shutdown();
    #endif

    // -------------------------------
    // Stop the FileIO tasking thread.
    // -------------------------------
    // Check initial state of FileIO queue for any write operations.
    // We need to do this check to ensure we DO NOT corrupt files.
    bool initialHasPendingWrites = fileIO.HasPendingWriteTasks();
    size_t writeCount = fileIO.GetPendingWriteTaskCount();

    // Monitor write task completion over time
    int monitorAttempts = 0;
    const int maxMonitorAttempts = 50;                                  // Monitor for up to 5 seconds

    while (monitorAttempts < maxMonitorAttempts) {
        bool currentHasPendingWrites = fileIO.HasPendingWriteTasks();
        size_t currentWriteCount = fileIO.GetPendingWriteTaskCount();

        if (currentWriteCount != writeCount) {
            // Write task count changed - log the update
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"[FileIO] Write task progress - Previous count: %zu, Current count: %zu",
                writeCount, currentWriteCount);
            writeCount = currentWriteCount;
        }

        // Break if all write tasks completed
        if (!currentHasPendingWrites) {
            #if defined(_DEBUG_FILEIO_DEMO_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[FileIO] All write tasks have now completed successfully");
            #endif
            break;
        }

        // Sleep briefly before next check
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        monitorAttempts++;
    }

    // Final status check
    bool finalHasPendingWrites = fileIO.HasPendingWriteTasks();
    size_t finalWriteCount = fileIO.GetPendingWriteTaskCount();

    // Now we can STOP the fileIO system.
    fileIO.Cleanup();

    // Cleanup our MyRandomizer class instance.
    myRandomizer.Cleanup();

#if defined(PLATFORM_WINDOWS)
    // IMPORTANT: DO THIS LAST!!!
    // Now clean up the Thread Manager. (Windows only: on Linux/Android/
    // macOS/iOS the worker threads are already joined before
    // renderer->Cleanup() above, so they cannot touch freed renderer
    // resources.)
    threadManager.Cleanup();
#endif

	// Finally now remove the Exception Handler.
	exceptionHandler.Cleanup();

#if defined(PLATFORM_WINDOWS)
    MFShutdown();
    CoUninitialize();
#endif
#if defined(PLATFORM_LINUX)
    CloseEngineWindow(nullptr);
#endif
    return EXIT_SUCCESS;
}

#if defined(PLATFORM_WINDOWS)
// THE LAST GOOD OUTER SIZE of the windowed / borderless window (see WM_GETMINMAXINFO and WM_SIZE below).  WM_GETMINMAXINFO used to lock the window to whatever GetWindowRect returned AT THAT
// MOMENT.  A MINIMISED window reports a tiny rectangle (about 160 x 28 at -32000,-32000: just a title bar), so when the message arrived while the window was iconic (minimise / restore, Alt+Tab,
// a display going to sleep) the window was locked to that size and came back as "a small title with no client area".  The size is now remembered only from sane, non-iconic rectangles.
static int g_wndLockW = 0, g_wndLockH = 0;
LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_SETCURSOR:
        {
            // Hide the Windows cursor whenever it is inside our client area so the engine
            // can draw its own.  For windowed mode the non-client area (title bar, resize
            // borders) is left to Windows so the user can still drag / resize the window.
            // For borderless there is no non-client area, so this always fires for HTCLIENT.
            // For fullscreen the cursor was suppressed globally via ShowCursor(FALSE) so this
            // message is irrelevant, but we guard it anyway for correctness.
            if (LOWORD(lParam) == HTCLIENT) {                                              // (fullscreen too: the counter fix below may have left it at 0)
                SetCursor(nullptr);
                return TRUE;
            }
            // NON-CLIENT (title bar, minimise / maximise / close buttons, resize borders) in a window: every renderer calls
            // sysUtils.DisableMouseCursor() (ShowCursor(FALSE)) when it starts, and that display counter hides the cursor over
            // the WHOLE window, title bar included - so the close / minimise buttons could not be seen.  Bring the counter
            // back to exactly 0 (shown) here; the client area stays hidden by SetCursor(nullptr) above, and exclusive
            // fullscreen re-hides it through its own DisableMouseCursor call.  Two ShowCursor calls per WM_SETCURSOR: trivial.
            if (!winMetrics.isFullScreen && LOWORD(lParam) != HTNOWHERE) {
                int shown = ShowCursor(TRUE);
                while (shown < 0) shown = ShowCursor(TRUE);
                while (shown > 0) shown = ShowCursor(FALSE);
            }
            return DefWindowProc(hwnd, uMsg, wParam, lParam);                              // the right arrow / resize cursor for the spot
        }

        case WM_MOUSEMOVE:
        {
            // Check if we are in fullscreen transition or resize - ignore mouse messages
            if (threadManager.threadVars.bSettingFullScreen.load() ||
                bResizeInProgress.load() || !isSystemInitialized ||
                bFullScreenTransition.load()) {
                return 0;
            }

            GetCursorPos(&cursorPos);                                    // Get current cursor position
            ScreenToClient(hwnd, &cursorPos);                            // Convert to client coordinates
            myMouseCoords.x = static_cast<float>(cursorPos.x);           // Store mouse X coordinate
            myMouseCoords.y = static_cast<float>(cursorPos.y);           // Store mouse Y coordinate

            // Clamp logical coords to window bounds; do NOT call SetCursorPos here —
            // cursorPos is already in client space after ScreenToClient, and passing
            // client coordinates to SetCursorPos (which expects screen coordinates)
            // causes the cursor to jump to a wrong screen position.
            if (cursorPos.x >= winMetrics.width)
                myMouseCoords.x = static_cast<float>(winMetrics.width - 1);

            if (cursorPos.y >= winMetrics.height)
                myMouseCoords.y = static_cast<float>(winMetrics.height - 1);
            if (RenderAngle::Active())                                  // Render Angle: window pixels -> canvas pixels (GUI + menus)
                RenderAnglePointerToCanvas(myMouseCoords, static_cast<float>(cursorPos.x), static_cast<float>(cursorPos.y));

            guiManager.HandleAllInput(myMouseCoords, isLeftClicked);

            switch (scene.stSceneType)
            {
                case SceneType::SCENE_GAMEPLAY:
                {
                    // Handle right mouse button camera control
                    if (isRightClicked && renderer && renderer->bIsInitialized.load())
                    {
                        // Ensure we have valid previous mouse position
                        if (lastMousePos.x == 0 && lastMousePos.y == 0)
                        {
                            lastMousePos = cursorPos;                   // Initialize previous position
                            return 0;                                   // Skip first frame to prevent jitter
                        }

                        // Calculate mouse movement delta
                        int deltaX = cursorPos.x - lastMousePos.x;      // X movement delta
                        int deltaY = cursorPos.y - lastMousePos.y;      // Y movement delta
                        lastMousePos = cursorPos;                       // Update previous position

                        // Get sensitivity from configuration
                        float sensitivity = config.myConfig.moveSensitivity; // Get sensitivity from config

                        // Use new camera method that preserves current view
                        renderer->myCamera.UpdateCameraFromMouseMovement(
                            static_cast<float>(deltaX),
                            static_cast<float>(deltaY),
                            sensitivity
                        );

                        #if defined(_DEBUG_CAMERA_) && defined(_DEBUG)
                            debug.logDebugMessage(LogLevel::LOG_DEBUG,
                                L"[MOUSE] Applied mouse delta - X: %d, Y: %d, Sensitivity: %.3f",
                                deltaX, deltaY, sensitivity);
                        #endif
                    }
                    break;
                }

            } // End of switch (scene.stSceneType)
            return 0;
        }

        case WM_LBUTTONDOWN:
            // Ignore input during resize or fullscreen transitions
            if (bResizeInProgress.load() || bFullScreenTransition.load()) {
                return 0;
            }

            isLeftClicked = true;
            guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
            return 0;

        case WM_RBUTTONDOWN:
        {
            // Ignore input during resize or fullscreen transitions
            if (bResizeInProgress.load() || bFullScreenTransition.load()) {
                return 0;
            }

            isRightClicked = true;
            GetCursorPos(&lastMousePos);
            ScreenToClient(hwnd, &lastMousePos);
            return 0;
        }

        case WM_LBUTTONUP:
        {
            // Ignore input during resize or fullscreen transitions
            if (bResizeInProgress.load() || bFullScreenTransition.load()) {
                return 0;
            }

            isLeftClicked = false;
            guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
            return 0;
        }

        case WM_RBUTTONUP:
        {
            // Ignore input during resize or fullscreen transitions
            if (bResizeInProgress.load() || bFullScreenTransition.load()) {
                return 0;
            }

            isRightClicked = false;
            guiManager.HandleAllInput(myMouseCoords, isLeftClicked);
            return 0;
        }

        case WM_GETMINMAXINFO:
        {
            if (threadManager.threadVars.bSettingFullScreen.load())
                return DefWindowProc(hwnd, uMsg, wParam, lParam);
            // Prevent the window from being resized or maximised in Windowed and Borderless modes.
            // Fullscreen is handled by the OS/exclusive mode; no restriction needed there.
            if (!winMetrics.isFullScreen)
            {
                MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);

                // Lock the actual fitted outer size, not an oversized config mode.
                // It already includes this monitor's DPI-specific non-client frame.
                // Refresh the remembered size only from a SANE rectangle: not while iconic / maximised, not the minimised parking spot, not a title-bar-sized rectangle.  Otherwise lock to the
                // last good size; with none yet, lock nothing (never lock to a bogus size).
                RECT rc = {};
                if (!IsIconic(hwnd) && !IsZoomed(hwnd) && GetWindowRect(hwnd, &rc) && rc.left > -30000 && rc.top > -30000 && (rc.right - rc.left) >= 320 && (rc.bottom - rc.top) >= 200)
                { g_wndLockW = rc.right - rc.left; g_wndLockH = rc.bottom - rc.top; }
                if (g_wndLockW <= 0 || g_wndLockH <= 0) return DefWindowProc(hwnd, uMsg, wParam, lParam);
                const int totalW = g_wndLockW;
                const int totalH = g_wndLockH;

                // Lock both min and max to the same size to prevent any resize.
                mmi->ptMinTrackSize.x = totalW;
                mmi->ptMinTrackSize.y = totalH;
                mmi->ptMaxTrackSize.x = totalW;
                mmi->ptMaxTrackSize.y = totalH;
                return 0;
            }
            return DefWindowProc(hwnd, uMsg, wParam, lParam);
        }

        case WM_SIZE:
        {
            // User window-resizing is NOT supported — window geometry is managed entirely by
            // SetFullExclusive() / SetWindowedScreen() in the renderer.  WM_SIZE fires as a
            // side-effect of those transitions (SetFullscreenState, SetWindowPos) and also for
            // system events such as minimise/restore.  All those renderer-internal transitions
            // gate themselves with bSettingFullScreen; the only actions we take here are:
            //   a) minimise   → set bIsMinimized so the render thread skips frames
            //   b) restore    → clear bIsMinimized so rendering resumes
            //   c) anything else → sync winMetrics from the renderer's confirmed back-buffer
            //      dimensions (iOrigWidth / iOrigHeight) so the coordinate spaces used by the
            //      cameras, GUI, FX system, and loader thread remain coherent.

            // Block re-entrant processing (e.g. triggered from within DefWindowProc)
            if (bResizeInProgress.load())
                return 0;

            // Suppress any WM_SIZE that fires during an active fullscreen/windowed transition —
            // the renderer is already handling the resize internally at that point.
            if (threadManager.threadVars.bSettingFullScreen.load())
                return 0;

            bResizeInProgress.store(true);

            // --- Minimise ---
            if (wParam == SIZE_MINIMIZED) {
                #if defined(_DEBUG_WINSYSTEM_) && defined(_DEBUG)
                    debug.logLevelMessage(LogLevel::LOG_INFO, L"[WM_SIZE] Window minimised");
                #endif
                if (renderer && renderer->bIsInitialized.load())
                    renderer->bIsMinimized.store(true);
                bResizeInProgress.store(false);
                return 0;
            }

            // --- Restore from minimise ---
            if (renderer && renderer->bIsInitialized.load())
                renderer->bIsMinimized.store(false);

            // --- SELF-HEAL: a restored window that has collapsed to a title bar (no client area) is put back to its last good size.  (This was the "small title, no client area" bug; the cause is
            //     fixed in WM_GETMINMAXINFO above, this repairs any other path that leaves the window tiny.)  SetWindowPos re-enters WM_SIZE, which bResizeInProgress turns away.
            if (!winMetrics.isFullScreen && g_wndLockW > 0 && g_wndLockH > 0)
            {
                RECT cr = {};
                if (GetClientRect(hwnd, &cr) && !IsIconic(hwnd) && ((cr.right - cr.left) < 200 || (cr.bottom - cr.top) < 120))
                    SetWindowPos(hwnd, nullptr, 0, 0, g_wndLockW, g_wndLockH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }

            // --- Sync winMetrics from the renderer's confirmed back-buffer dimensions ---
            // The renderer's SetFullExclusive / SetWindowedScreen / Resize() methods own the
            // actual back-buffer size.  Update winMetrics from those authoritative values so
            // the camera, GUI, FX, and loader thread all share a coherent coordinate space.
            // This replaces the old GetWindowMetrics() call (which could return stale OS values).
            if (isSystemInitialized && renderer && renderer->bIsInitialized.load() &&
                !threadManager.threadVars.bIsShuttingDown.load()) {

                int w = renderer->iOrigWidth;
                int h = renderer->iOrigHeight;
                if (w > 0 && h > 0) {
                    winMetrics.width        = w;
                    winMetrics.height       = h;
                    winMetrics.clientWidth  = w;
                    winMetrics.clientHeight = h;
                    if (winMetrics.isFullScreen) {
                        // In fullscreen exclusive the monitor rect equals the back-buffer rect
                        winMetrics.monitorFullArea = { 0, 0, w, h };
                        winMetrics.monitorWorkArea = { 0, 0, w, h };
                    }
                    #if defined(_DEBUG_WINSYSTEM_) && defined(_DEBUG)
                        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[WM_SIZE] winMetrics synced to renderer dims %dx%d", w, h);
                    #endif
                }
            }

            bResizeInProgress.store(false);
            return 0;
        }

        case WM_CHAR:
        {
            // Route keyboard characters through GUIManager to the focused window.
            // The console window registers onCharInput; other windows ignore it.
            guiManager.HandleChar(static_cast<wchar_t>(wParam));
            return 0;
        }

        case WM_MOUSEWHEEL:
        {
            // Ignore mouse wheel during resize or fullscreen transitions
            if (bResizeInProgress.load() || bFullScreenTransition.load()) {
                return 0;
            }

            // Route scroll wheel through GUIManager to the focused window (e.g. console scroll).
            guiManager.HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));

            // Any open GUI window (console, config, dialog …) holds exclusive wheel focus.
            // Absorb the event so backend camera zoom never fires while the UI is active.
            if (guiManager.GetFocusedWindow())
                return 0;

            switch (scene.stSceneType)
            {
                #if defined(_DEBUG)
                case SceneType::SCENE_GAMETITLE:
                #endif
                case SceneType::SCENE_GAMEPLAY:
                {
                    // Safe camera zoom with proper validation
                    if (renderer && renderer->bIsInitialized.load() &&
                        !threadManager.threadVars.bIsResizing.load())
                    {
                        short delta = GET_WHEEL_DELTA_WPARAM(wParam);    // Get wheel delta
                        const float zoomStep = 1.0f;                     // Zoom sensitivity

                        if (delta > 0)
                        {
                            renderer->myCamera.MoveIn(zoomStep);         // Zoom in
                            #if defined(_DEBUG_CAMERA_) && defined(_DEBUG)
                                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[CAMERA] Zoom In: delta = %d", delta);
                            #endif
                        }
                        else if (delta < 0)
                        {
                            renderer->myCamera.MoveOut(zoomStep);        // Zoom out
                            #if defined(_DEBUG_CAMERA_) && defined(_DEBUG)
                                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[CAMERA] Zoom Out: delta = %d", delta);
                            #endif
                        }
                    }
                    return 0;
                }
            }
            return 0;
        }

        case WM_ACTIVATE:
        {
            // Handle activation/deactivation, but be careful during resize
            if (wParam == WA_INACTIVE) {
                if (!isSystemInitialized || bResizeInProgress.load()) {
                    return 0;
                }
                #if defined(__USE_MP3PLAYER__)
                    player.pause();
                #endif

                #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
                    // Uncomment if needed:
                    // if (!modPlayer.IsPaused()) modPlayer.Pause();
                #endif
            }

            if (!isSystemInitialized) {
                isSystemInitialized = true;
                return 0;
            }
            else if (wParam == WA_ACTIVE && !bResizeInProgress.load()) {
                #if defined(__USE_MP3PLAYER__)
                    player.resume();
                #endif

                #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
                    // Uncomment if needed:
                    // modPlayer.HardResume();
                #endif
            }

            return 0;
        }

        case WM_CLOSE:
        {
            // Mirror the ESC-key shutdown path (KBHandlersCode.cpp): signal all
            // threads to stop before the window is destroyed so the cleanup code
            // in WinMain can join them without deadlocking.  Without bIsShuttingDown,
            // the renderer and loader threads keep running after WM_QUIT causes the
            // main loop to exit, and Cleanup() blocks waiting for them indefinitely.
            StopMusicPlayback();
            threadManager.threadVars.bIsShuttingDown.store(true);
            {
                // Let a frame already in flight finish while its window (and so its swap chain surface) still exists.  Bounded, so a
                // stuck frame cannot hang the close; the PeekMessage call lets messages the render thread SENDS to this window through.
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                while (threadManager.threadVars.bIsRendering.load() && std::chrono::steady_clock::now() < until)
                {
                    MSG pending;
                    PeekMessage(&pending, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY:
        {
            // Always post WM_QUIT so WinMain's message loop exits regardless of
            // which code path triggered the destroy.  The earlier bIsShuttingDown
            // guard caused a permanent hang when the quit-button callback set
            // bIsShuttingDown=true before PostMessage(WM_CLOSE): WM_DESTROY fired
            // but the guard suppressed PostQuitMessage, so the main loop never saw
            // WM_QUIT and looped forever.  A duplicate WM_QUIT (from the ESC path
            // which also calls PostQuitMessage directly) is harmless — the loop
            // exits on the first one and the second sits unread until process exit.
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProc(hwnd, uMsg, wParam, lParam);

    } // End of switch (uMsg)
}
#endif // PLATFORM_WINDOWS

void SwitchToGamePlay()
{
	threadManager.PauseThread(THREAD_RENDERER); // Pause the Renderer Thread
    fxManager.StopStarfield();
    fxManager.StopTextScroller(textScrollerEffectID);
    StopMusicPlayback();
    // TTS announcement (Windows SAPI, Linux eSpeak-ng)
#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_APPLE)
    if (config.myConfig.UseTTS)
    {
        if (ttsManager.GetPlaybackState() != TTSPlaybackState::STATE_ERROR) {
            ttsManager.SetSpeakerChannel(TTSSpeakerChannel::CHANNEL_BOTH);
            ttsManager.SetVoiceVolume(config.myConfig.TTSVolume);
            ttsManager.PlayAsync(L"Now loading the Scene into Memory,   Please Stand by!");
        }
    }
#endif

    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.StopExecution();
    #endif
    scene.CleanUp();
    scene.SetGotoScene(SCENE_GAMEPLAY);
    scene.InitiateScene();
    scene.SetGotoScene(SCENE_NONE);
    lastScenePhaseChangeTime = std::chrono::steady_clock::now();
    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.LoadSceneScript(SceneType::SCENE_GAMEPLAY);
        scriptManager.ExecuteScriptAsync();
    #endif
    // Reset Camera to default position.
    renderer->myCamera.SetYawPitch(0.0f, 0.0f);

    // Restart the Loader Thread to load in required assets.
    renderer->ResumeLoader();
    // Arm fade-in before resuming so the first rendered frame fires the effect.
    threadManager.threadVars.bInitiateFader.store(true);
    // Resume the Renderer Thread
    threadManager.ResumeThread(THREAD_RENDERER);
}

void OpenMovieAndPlay()
{
#if defined(PLATFORM_WINDOWS)
    auto fileName = baseDir + L"\\Assets\\test1.mp4";
#elif defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    // Linux/Android: forward slashes — the Windows backslash path never
    // resolves on POSIX, so OpenMovie() failed and the engine quit at startup.
    auto fileName = baseDir + L"/Assets/test1.mp4";
#else
    // Other POSIX platforms (macOS/iOS): same forward-slash path as Linux.
    auto fileName = baseDir + L"/Assets/test1.mp4";
#endif
    if (!moviePlayer.OpenMovie(fileName))
    {
        debug.logDebugMessage(LogLevel::LOG_CRITICAL, L"Failed to open Video File for Playback! [%s]", fileName.c_str());
        SwitchToGameIntro();
        return;
    }

    // Start the Movie Playback
    moviePlayer.Play();
}

void OpenStartMovieAndPlay()
{
#if defined(PLATFORM_WINDOWS)
    auto fileName = baseDir + L"\\Assets\\cpge.mp4";
#elif defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
    // Linux/Android: forward slashes — the Windows backslash path never
    // resolves on POSIX, so OpenMovie() failed and the engine quit at startup.
    auto fileName = baseDir + L"/Assets/cpge.mp4";
#else
    // Other POSIX platforms (macOS/iOS): same forward-slash path as Linux.
    auto fileName = baseDir + L"/Assets/cpge.mp4";
#endif
    if (!moviePlayer.OpenMovie(fileName))
    {
        debug.logDebugMessage(LogLevel::LOG_CRITICAL, L"Failed to open Video File for Playback! [%s]", fileName.c_str());
        SwitchToGameIntro();
        return;
    }

    // Start the Movie Playback
    moviePlayer.Play();
}

void SwitchToMovieIntro()
{
    threadManager.PauseThread(THREAD_RENDERER); // Pause the Renderer Thread
    // Add TTS announcement for movie intro
#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_APPLE)
    if (config.myConfig.UseTTS)
    {
        if (ttsManager.GetPlaybackState() != TTSPlaybackState::STATE_ERROR) {
            ttsManager.SetSpeakerChannel(TTSSpeakerChannel::CHANNEL_BOTH);
            ttsManager.SetVoiceVolume(config.myConfig.TTSVolume);
            ttsManager.PlayAsync(L"Attempting to Play Game Introduction Movie");
        }
    }
#endif

    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.StopExecution();
    #endif
    scene.SetGotoScene(SCENE_INTRO_MOVIE);
    scene.InitiateScene();
    scene.SetGotoScene(SCENE_NONE);
    lastScenePhaseChangeTime = std::chrono::steady_clock::now();
    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.LoadSceneScript(SceneType::SCENE_INTRO_MOVIE);
        scriptManager.ExecuteScriptAsync();
    #endif
    // Open and start the movie before the fade so the first frame is decoded
    // and queued by the time the brief fade-in completes.
    OpenMovieAndPlay();
    fxManager.FadeToImage(0.5f, 0.06f);
    // Restart the Loader Thread to load in required assets.
    renderer->ResumeLoader();
    // Resume the Renderer Thread
    threadManager.ResumeThread(THREAD_RENDERER);
}

void SwitchToGameIntro()
{
    threadManager.PauseThread(THREAD_RENDERER); // Pause the Renderer Thread
    // State that the game is to reset!
    threadManager.threadVars.bHasReset.store(true);
    // Stop Music Playback!
    StopMusicPlayback();
    // Add TTS announcement for movie intro
#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || defined(PLATFORM_APPLE)
    if (config.myConfig.UseTTS)
    {
        if (ttsManager.GetPlaybackState() != TTSPlaybackState::STATE_ERROR) {
            ttsManager.SetSpeakerChannel(TTSSpeakerChannel::CHANNEL_BOTH);
            ttsManager.SetVoiceVolume(config.myConfig.TTSVolume);
            ttsManager.PlayAsync(L"Loading Game Assets into Memory!");
        }
    }
#endif

    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.StopExecution();
    #endif
    // Cleanup the current old scene!
    scene.CleanUp();
    // Select our New Scene!
    scene.SetGotoScene(SCENE_GAMETITLE);
    // Set Initialisation for our new Scene
    scene.InitiateScene();
    // No GOTO Scene - User now choses the SCENE of action before deciding!
    scene.SetGotoScene(SCENE_NONE);
    lastScenePhaseChangeTime = std::chrono::steady_clock::now();
    #ifdef __USE_SCRIPT_MANAGER__
        scriptManager.LoadSceneScript(SceneType::SCENE_GAMETITLE);
        scriptManager.ExecuteScriptAsync();
    #endif
    // Restart the Loader Thread to load in required assets.
    renderer->ResumeLoader();
    // Resume Game State
    threadManager.threadVars.bHasReset.store(false);
    // Arm fade-in before resuming so the first rendered frame fires the effect.
    threadManager.threadVars.bInitiateFader.store(true);
    fxManager.FadeToImage(1.0f, 0.06f);
    // Resume the Renderer Thread
    threadManager.ResumeThread(THREAD_RENDERER);
}

void StopMusicPlayback()
{
    #if defined(__USE_MP3PLAYER__)
        // Stop the MP3 player (MediaPlayer::stop() is a no-op when nothing is playing;
        // MediaPlayer has no isPlaying() accessor).
        player.stop();
    #endif

    #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
        // Stop the tracker player
        if (modPlayer.IsPlaying())
            modPlayer.Stop();

        modPlayer.Shutdown();
    #endif
}

bool Load_Music(wchar_t* wcFileName)
{
    #if defined(__USE_MP3PLAYER__)
        auto fileName = AssetsDir / wcFileName;
        if (player.loadFile(fileName))
        {
            player.play();
            player.fadeIn(5000);
        }
        else
        {
            threadManager.threadVars.bLoaderTaskFinished.store(true);
            debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[LOADER]: Failed to load Music File.");
            return false;
        }
    #endif

    #if defined(__USE_XMPLAYER__) || defined(__USE_S3MPLAYER__) || defined(__USE_MPTMPLAYER__) || defined(__USE_ITPLAYER__) || defined(__USE_MODPLAYER__)
        // Attempt to load in our Music Tracker Module for playback.
        switch (scene.stSceneType)
        {
            case SceneType::SCENE_INTRO_MOVIE:
                break;

            case SceneType::SCENE_GAMETITLE:
            {
                std::wstring XMFilename = L"test1.mod";
                auto fileName = AssetsDir / XMFilename;
                if (!modPlayer.Play(fileName))
                {
                    threadManager.threadVars.bLoaderTaskFinished.store(true);
                    debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[LOADER]: Failed to Play the requested Module file.");
                    return false;
                }
                g_currentMusicFile = fileName.wstring();
                if (!config.myConfig.playMusic)
                    modPlayer.Pause();
                break;
            }

            case SceneType::SCENE_GAMEPLAY:
            {
                std::wstring XMFilename = L"test2.mptm";
                auto fileName = AssetsDir / XMFilename;
                if (!modPlayer.Play(fileName))
                {
                    threadManager.threadVars.bLoaderTaskFinished.store(true);
                    debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"[LOADER]: Failed to Play the requested Module file.");
                    return false;
                }
                g_currentMusicFile = fileName.wstring();
                if (!config.myConfig.playMusic)
                    modPlayer.Pause();
                break;
            }
            default:
            {
                break;
            }
        }

    #endif

    return true;
}

void StartGame()
{
    // Start Game
    // Initiate fade to black effect with proper timing
    fxManager.FadeToBlack(1.0f, 0.06f);

    // Wait for fade effect to complete with proper timeout to prevent infinite loop
    int fadeTimeout = 0;
    const int MAX_FADE_TIMEOUT = 300; // 3 seconds maximum wait time (300 * 10ms)
    while (fxManager.IsFadeActive() && fadeTimeout < MAX_FADE_TIMEOUT) {
        Sleep(10); // Sleep for 10 milliseconds
        fadeTimeout++;
    }

    // Remove the game menu window safely before application shutdown
    guiManager.RemoveWindow(GameMenu_WindowName);

    // Initialize Player #1 for Game Play.

    // Switch to GamePlay Scene.
    SwitchToGamePlay();
}

#pragma warning(pop)
