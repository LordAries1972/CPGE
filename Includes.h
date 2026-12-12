/* ---------------------------------------------------------------------------------------------------------
This is your base Includes.h header file for the specified Renderer & other engine sub-systems 
and to only include what is needed on a given platform when requested.

It includes all the necessary headers and libraries for Windows, DirectX, OpenGL, and other platforms.
This is to eliminate the need for multiple includes in your project files.

NOTE:   Becareful to not alter the order of the includes or directive conditional blocks, as some 
        libraries may depend on others being included first.  It also strongly focuses on the
        approach of only including what is needed for the specific platform and renderer being used.

        Be sensible when adding new includes to this file, as it is included in many places and 
        can affect compile times or cause problems, if not managed properly.
        
--------------------------------------------------------------------------------------------------------- */
#pragma once
#include "Platform.h"

// ---------------------------------------------------------------------------
// Game Identity
// Output executable: DX{GAME_NAME}.exe / DX12{GAME_NAME}.exe / OpenGL{GAME_NAME}.exe / Vulkan{GAME_NAME}.exe
// NOTE: Also update <GameName> in CrossPlatformGameEngine.vcxproj and the
//       GAME_NAME cmake cache variable in CMakeLists.txt to match.
// ---------------------------------------------------------------------------
#define GAME_NAME "CPGE"
// ---------------------------------------------------------------------------
// Compile-time identity strings — used in version overlays and log output.
// Overlay format: "<BuildType> <RENDERER_NAME_W> <GAME_NAME_W> v<build> <dd-MM-YYYY>"
// ---------------------------------------------------------------------------
#define GAME_NAME_W L"CPGE"

// ---------------------------------------------------------------------------
// This following define (PROJECT_ONLY_CODE) is used to indicate that this code is only, 
// to be used for this project repository only and to be excluded from the CPGE 
// engine code base.  
// 
// This is used outside the CPGE Engine project to prevent it from being compiled with this code and
// to avoid cross-contamination between any outside project and the CPGE engine 
// project itself.  This is a project specific define and should be used in all project
// specific code files to prevent them from being compiled into the engine 
// project unless stated otherwise.

// When using this directive, use this for when you have new work to be merged into the 
// CPGE Engine project, and to ensure that any new additions to the engine.  This ensures 
// that any new additions to the engine are not accidentally compiled into the engine project 
// itself, and to prevent cross-contamination between the engine and project code bases when using both 
// side-by-side for your development purposes.

// It is also used to prevent the AI system when requesting to update all new additions 
// to the CPGE Engine project, and to NOT include any unnecessary project specific code 
// into the engine project itself.

// So when using this conditional directive, it is used only for this project and not 
// the engine project itself (Is your game, or other system your developing).  
// Your project for such an implementation should be strictly
// outside the CPGE engine project itself.

// Be sure to use this directive in all your external project specific code files, 
// especially if your contributing to the CPGE Engine project, to prevent them from being compiled 
// into the engine project unless authorised.

// This is a very important directive, so please be assured to read our documentation on how to 
// use this directive properly, and to ensure that you are using it correctly in your project code 
// files, and to prevent any cross-contamination between the CPGE Engine itself and your project code bases directly, 
// when using both side-by-side for your development purposes.
// ---------------------------------------------------------------------------
// Do not define this in the CPGE Engine project, only for your project code files outside 
// that work side-by-side with the CPGE Engine Repository.
// ---------------------------------------------------------------------------
// #define PROJECT_ONLY_CODE
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Music Player Configuration
// ---------------------------------------------------------------------------
// Music Play back system we are wanting to use.
// ENSURE YOU DEFINE ONE OF THEM ONLY!
// ---------------------------------------------------------------------------
//#define __USE_XMPLAYER__
//#define __USE_S3MPLAYER__
//#define __USE_ITPLAYER__
#define __USE_MODPLAYER__
//#define __USE_MPTMPLAYER__
//#define __USE_MP3PLAYER__

// Ensure only ONE Music player type is defined only
#if (defined(__USE_XMPLAYER__) + defined(__USE_S3MPLAYER__) + \
    defined(__USE_ITPLAYER__) + defined(__USE_MODPLAYER__) + defined(__USE_MPTMPLAYER__)) > 1 
    #error "Multiple Tracker Music Players are Defined for use. Please define only one if you are wanting Tracker Music Playback."
#endif

// ---------------------------------------------------------------------------
#define __USING_JOYSTICKS__                                                             // Uncomment this line if you want to use Joysticks with this engine.
#define __USE_NETWORKING__                                                              // Uncomment this line if you want to use Networking TCP/UDP Protocols with this engine.
// Enable only for audited, typed CPGE-AI-LISTENER external commands.
// The hyphenated name DEFINE_EXT-CMD-SEQUENCE is not a valid C++ identifier.
//#define DEFINE_EXT_CMD_SEQUENCE
// Development aid: run the strategic AI (SIALS) self test once at start-up - every scenario plus the crowd / learning benchmark, results in the log
// (GamingAI::RunStrategySelfTest). Leave commented out for release builds.
//#define DEFINE_SIALS_SELFTEST
#define __USE_GAMINGAI__                                                                // Uncomment this line if you want to use Gaming AI with this engine.
//#define __USE_SCRIPT_MANAGER__                                                          // Uncomment this line to use the interal Script Manager System.

// -----------------------------------
// Windows Specific Includes
// -----------------------------------
#if defined(_WIN64) || defined(_WIN32)
    #if defined(PLATFORM_WINDOWS)

        // CRITICAL: Define this before any Windows includes to prevent macro conflicts
        #ifndef NOMINMAX
            #define NOMINMAX                                                            // Prevents Windows.h from defining min and max macros which allows then to std::min, std::max
        #endif

        #ifndef WIN32_LEAN_AND_MEAN
            #define WIN32_LEAN_AND_MEAN
        #endif

        #include <windows.h>
        #include <winerror.h>
        #include <wincodec.h>                                                               // WIC
        #include <memory>
        #include <mfapi.h>
        #include <mfidl.h>
        #include <mfobjects.h>
        #include <mfreadwrite.h>
        #include <mfplay.h>
        #include <wrl/client.h>
        #include <comdef.h>                                                                 // For _com_error

        using Microsoft::WRL::ComPtr;

        #ifdef _DEBUG
            #pragma comment(lib, "dbghelp.lib")
        #endif

        #if defined(__USE_NETWORKING__)
            #include <winsock2.h>                                                   // Main Winsock API
            #include <ws2tcpip.h>                                                   // Additional TCP/IP functions
            #include <iphlpapi.h>                                                   // IP Helper API

            // Required Network Link libraries
            #pragma comment(lib, "ws2_32.lib")                                      // Winsock 2 library
            #pragma comment(lib, "iphlpapi.lib")                                    // IP Helper API library
        #endif // __USE_NETWORKING__
        
        // ------------------------------------------------------------------------------------
        // --- Renderer Selection (Windows) ---
        // ------------------------------------------------------------------------------------
        // NOTE: if using CMAKE to build, there is no need to uncomment these lines — 
        // CMAKE will define the appropriate __USE_*__ macro based on the selected renderer 
        // in CMakeLists.txt. If you are building manually, uncomment the line corresponding 
        // to the renderer you want to use.
        // ------------------------------------------------------------------------------------
        // This is the ONLY place the active
        // renderer is chosen — the project file (.vcxproj) passes no renderer
        // define; changing it here is sufficient to switch the compiled backend.
        // Runtime rendererType in GameConfig.cfg selects between multiple compiled
        // renderers at runtime: 0=DX11  1=DX12  2=OpenGL  3=Vulkan  4=RADEON
        //
        // NOTE: When building via cmake-build.bat the CMake project also injects
        // the renderer define into PreprocessorDefinitions so that incremental builds
        // remain self-consistent.  The #ifndef guards below prevent the C4005 macro-
        // redefinition warning that would otherwise fire from that double-definition.
        // ------------------------------------------------------------------------------------
        // Default renderer: only activated when none of the CMake-injected defines are
        // present (e.g. a bare IDE build that bypasses cmake-build.bat).
        // Change the #define below to switch the default for IDE-only builds.
        // cmake-build.bat always injects exactly one __USE_*__ define, so this block is
        // skipped for all CMake builds — preventing accidental double-renderer activation.
        // ------------------------------------------------------------------------------------
        #if !defined(__USE_DIRECTX_11__) && !defined(__USE_DIRECTX_12__) && \
            !defined(__USE_OPENGL__)     && !defined(__USE_VULKAN__)      && \
            !defined(__USE_RADEON__) && !defined(__USE_METAL__)
            #define __USE_DIRECTX_11__  // Change this to switch the default for IDE-only builds
        #endif

        #if !defined(__USE_DIRECTX_11__) && !defined(__USE_DIRECTX_12__) && !defined(__USE_OPENGL__) && !defined(__USE_VULKAN__)
            #error "Includes.h: No renderer selected for Windows — uncomment exactly one __USE_*__ define above."
        #endif

        #if defined(__USE_DIRECTX_11__)
            // DirectX 11 Related includes
            #include <d3d11.h>                      // Core DirectX 11 interface
            #include <d3d11_1.h>                    // DirectX 11.1 extensions
            #include <d3dcompiler.h>                // Shader compilation
            #include <dxgi.h>                       // DirectX Graphics Infrastructure
            #include <dxgi1_2.h>                    // DXGI 1.2 extensions
            #include <DirectXMath.h>                // DirectX Math library
            #include <DirectXColors.h>              // Predefined color constants

            // Audio related includes
            #include <xaudio2.h>                    // XAudio2 for audio processing
            #include <dsound.h>                     // DirectSound for legacy audio support

            // Direct2D and DirectWrite for 2D graphics and text rendering
            #include <d2d1_1.h>                     // Direct2D 1.1 interface
            #include <d2d1_1helper.h>               // Direct2D helper functions
            #include <dwrite.h>                     // DirectWrite for text rendering

            // Link the required DirectX 11 libraries
            #pragma comment(lib, "d3d11.lib")       // Core DirectX 11 library - REQUIRED for D3D11CreateDevice
            #pragma comment(lib, "dxgi.lib")        // DirectX Graphics Infrastructure library
            #pragma comment(lib, "d3dcompiler.lib") // Shader compiler library

            // Audio libraries
            #pragma comment(lib, "xaudio2.lib")     // XAudio2 library
            #pragma comment(lib, "dsound.lib")      // DirectSound library

            // 2D Graphics and Text libraries
            #pragma comment(lib, "d2d1.lib")        // Direct2D library
            #pragma comment(lib, "dwrite.lib")      // DirectWrite library

            // Additional Windows libraries that DirectX depends on
            #pragma comment(lib, "dxguid.lib")      // DirectX GUIDs
            #pragma comment(lib, "winmm.lib")       // Windows Multimedia library

        #elif defined(__USE_DIRECTX_12__)
            // DirectX 12 specific includes
            #include <d3d12.h>
            #include <dxgi1_6.h>
            #include <d3dcompiler.h>
            #include <DirectXMath.h>
            #include <DirectXColors.h>
            #include <wrl.h>                                                                  // For Microsoft::WRL::ComPtr
            #include "d3dx12.h"                                                               // DirectX 12 helper library
            #include <d3dcompiler.h>

            // DirectX 11-12 compatibility and Direct2D/DirectWrite (used by DX12 2D rendering layer)
            #include <d3d11.h>
            #include <d3d11_1.h>
            #include <d3d11on12.h>                                                            // ID3D11On12Device
            #include <d2d1.h>
            #include <d2d1_3.h>                                                               // ID2D1Factory3 / ID2D1Device2 / ID2D1DeviceContext2 / ID2D1Bitmap
            #include <dwrite.h>                                                               // IDWriteFactory

            #pragma comment(lib, "d3d12.lib")
            #pragma comment(lib, "dxgi.lib")
            #pragma comment(lib, "d3dcompiler.lib")

            using namespace DirectX;
            using Microsoft::WRL::ComPtr;

        #elif defined(__USE_OPENGL__)
            // GLEW must be first — it replaces and includes gl.h internally.
            // Fall back to the bare Windows SDK gl.h if GLEW is not installed.
            #if __has_include(<GL/glew.h>)
                #ifndef GLEW_STATIC
                #define GLEW_STATIC         // Required for glew32s.lib; prevents __declspec(dllimport) on all GLEW symbols
                #endif
                #pragma warning(push)
                #pragma warning(disable: 4005)  // wglew.h redefines GLEWAPI already defined in glew.h
                #include <GL/glew.h>
                #pragma warning(pop)
                #pragma comment(lib, "glew32s.lib")
            #else
                #include <GL/gl.h>      // Windows SDK — core OpenGL 1.1
            #endif
            #include <GL/glu.h>         // Windows SDK — GLU utilities

            #pragma comment(lib, "opengl32.lib")
            #pragma comment(lib, "glu32.lib")
            #pragma comment(lib, "user32.lib")
            #pragma comment(lib, "gdi32.lib")
            #pragma comment(lib, "shell32.lib")

        #elif defined(__USE_VULKAN__)
            #define VK_USE_PLATFORM_WIN32_KHR
            #include <vulkan/vulkan.h>
            #include <vulkan/vulkan_win32.h>
            #include <DirectXMath.h>
            #include <DirectXColors.h>
            #include <d2d1_1.h>
            #include <d2d1_1helper.h>
            #include <dwrite.h>

            #if __has_include(<shaderc/shaderc.hpp>)
                #include <shaderc/shaderc.hpp>
            #endif

            #pragma comment(lib, "vulkan-1.lib")
            #pragma comment(lib, "d2d1.lib")
            #pragma comment(lib, "dwrite.lib")
            #pragma comment(lib, "dxguid.lib")
            #pragma comment(lib, "winmm.lib")

            using namespace DirectX;
            // Matrix4x4 storage alias — shared OpenGL/Vulkan code paths (Models.h,
            // BlenderImports.h, etc.) use Matrix4x4 instead of XMMATRIX. XMFLOAT4X4
            // has the same float m[4][4] layout so no data conversion is needed.
            using Matrix4x4 = XMFLOAT4X4;

        #elif defined(__USE_RADEON__)
            // NOTE: TO BE UPDATED LATER!
            // Radeon GPU Analyzer (RGA) support — includes and library for offline shader analysis.
            // RGA provides detailed performance metrics and insights for AMD GPUs, helping you optimize
            // your shaders for better performance on Radeon hardware.
            #include <RadeonGPUAnalyzer/RadeonGPUAnalyzer.h>
            #pragma comment(lib, "RadeonGPUAnalyzer.lib")
        #endif
    #endif // !PLATFORM_WINDOWS
#elif defined(PLATFORM_LINUX)
    #ifndef PLATFORM_LINUX
        #define PLATFORM_LINUX
    #endif

    // Linux — enable renderers you have installed; runtime selection via rendererType: 0=OpenGL  1=Vulkan
    //#define __USE_OPENGL__
    //#define __USE_VULKAN__

    // Vulkan API types (VkImage, VkBuffer, VkShaderModule, ...) are used by
    // shared headers (Models.h, ShaderManager.h, ScreenRecorder.h) under
    // __USE_VULKAN__. On Windows these arrive via the Windows renderer branch
    // above; on Linux nothing includes the Vulkan header, so include it here
    // when the renderer is selected (CMake passes -D__USE_VULKAN__).
    #if defined(__USE_VULKAN__)
        #define VK_USE_PLATFORM_XCB_KHR
        #include <vulkan/vulkan.h>
    #endif
#elif defined(PLATFORM_ANDROID)
    #ifndef PLATFORM_ANDROID
        #define PLATFORM_ANDROID
    #endif // !PLATFORM_ANDROID

    // Android — enable renderers you have installed; runtime selection via rendererType: 0=OpenGL  1=Vulkan
    //#define __USE_OPENGL__
    //#define __USE_VULKAN__

    // Same Vulkan-header gap as Linux above (shared headers need Vk* types
    // under __USE_VULKAN__); the Android surface extension is declared in
    // <vulkan/vulkan_android.h> by VULKAN_Renderer.h.
    #if defined(__USE_VULKAN__)
        #define VK_USE_PLATFORM_ANDROID_KHR
        #include <vulkan/vulkan.h>
    #endif
#elif defined(PLATFORM_MACOS)
    #ifndef PLATFORM_APPLE
        #define PLATFORM_APPLE
    #endif // !PLATFORM_APPLE
    // macOS — OpenGL - For older systems (Now obsolete on newer platforms).
    //#define __USE_OPENGL__
    // macOS — Metal - For newer systems.
    //#define __USE_METAL__
#elif defined(PLATFORM_IOS)
    #ifndef PLATFORM_IOS
        #define PLATFORM_IOS
    #endif // !PLATFORM_IOS
    // iOS — OpenGL only
    //#define __USE_METAL__
#endif // !PLATFORM_WINDOWS, PLATFORM_LINUX, PLATFORM_ANDROID, PLATFORM_APPLE, PLATFORM_IOS


#if defined(PLATFORM_WINDOWS)
    #define PLATFORM_NAME_W L"Windows"
#elif defined(PLATFORM_LINUX)
    #define PLATFORM_NAME_W L"Linux"
#elif defined(PLATFORM_ANDROID)
    #define PLATFORM_NAME_W L"Android"
// iOS is tested BEFORE PLATFORM_APPLE (Metal §10 item 1): iOS defines
// PLATFORM_APPLE too, so the Apple arm below would claim "macOS" on iOS
// if it came first. Windows/Linux/Android arms precede both and are untouched.
#elif defined(PLATFORM_IOS)
    #define PLATFORM_NAME_W L"iOS"
#elif defined(PLATFORM_APPLE)
    #define PLATFORM_NAME_W L"macOS"
#else
    #define PLATFORM_NAME_W L"Unknown"
#endif

#if defined(__USE_DIRECTX_11__)
    #define RENDERER_NAME_W L"DirectX 11"
#elif defined(__USE_DIRECTX_12__)
    #define RENDERER_NAME_W L"DirectX 12"
#elif defined(__USE_OPENGL__)
    #define RENDERER_NAME_W L"OpenGL"
#elif defined(__USE_VULKAN__)
    #define RENDERER_NAME_W L"Vulkan"
#elif defined(__USE_METAL__)
    #define RENDERER_NAME_W L"Metal"
#else
    #define RENDERER_NAME_W L"Unknown"
#endif

// Version overlay build-type prefix: "Debug" in _DEBUG builds, "Release" otherwise.
#if defined(_DEBUG)
    #define BUILD_TYPE_W L"Debug"
#else
    #define BUILD_TYPE_W L"Release"
#endif

// Your General C/C++ Includes
#include <string>
#include <random>                                       // for std::mt19937, std::random_device, std::uniform_real_distribution
#include <stdexcept>
#include <exception>
#include <cstdio>
#include <cstring>                                      // Optional, for string functions if needed
#include <iostream>
#include <sstream>
#include <locale>
#include <codecvt>
#include <fstream>
#include <iomanip>
#include <cmath>
#include <cstdint>
#include <thread>
#include <memory>
#include <algorithm>                                    // Required for std::clamp
#if defined(PLATFORM_WINDOWS)
    #include <mmreg.h>                                  // Windows multimedia headers: do not exist on Linux / Android / Apple
    #include <mmsystem.h>
#endif // PLATFORM_WINDOWS
#include <mutex>                                     // For std::mutex
#include "LoadTrack.h"                                // Loading-screen registry of every file brought into memory
#include <queue>                                        // For std::priority_queue
#include <functional>                                   // For std::function and lambda support
#include <array>                                        // For std::array<uint32_t, 256>
#include <atomic>                                       // For std::atomic
#include <chrono>                                       // For std::chrono
#include <condition_variable>
#include <filesystem>
#if defined(PLATFORM_WINDOWS)
    #include <objbase.h>                                // COM infrastructure (CoCreateInstance)
#endif // PLATFORM_WINDOWS
#include <tuple>
#if defined(PLATFORM_WINDOWS)
    #include <propvarutil.h>
#endif // PLATFORM_WINDOWS
#include <cfloat>                                      // for FLT_MAX
#include <vector>                                       // For std::vector
#include <unordered_map>                                // For std::unordered_map
#include <unordered_set>                                // For std::unordered_set
#include <map>				                            // Used for mapping spec indices to object hierarchy

// ARRAYSIZE is a Windows SDK macro (winnt.h).  Provide the same compile-time element count on every
// other platform so the shared tables below (and any code using it) build everywhere.
#ifndef ARRAYSIZE
    #define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

//------------------------------------------
// Cross-Platform Math Type Aliases
// When NOT using DirectX 11/12, map the DX
// math types to the engine's built-in Vector
// classes so shared headers compile cleanly.
//------------------------------------------
#if !defined(__USE_DIRECTX_11__) && !defined(__USE_DIRECTX_12__) && !(defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
    #include "Vectors.h"    // Vector2, Vector3, Vector4

    // Minimal 4x4 float matrix — identity by default, row-major to match XMMATRIX.
    struct Matrix4x4 {
        union {
            float m[4][4];
            // DX-style _RC named fields (1-based row-column, matches XMFLOAT4X4 layout).
            struct { float _11,_12,_13,_14, _21,_22,_23,_24, _31,_32,_33,_34, _41,_42,_43,_44; };
        };
        Matrix4x4() {
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++)
                    m[i][j] = (i == j) ? 1.0f : 0.0f;
        }
    };

    // Alias DirectX math types to portable engine types so existing code compiles.
    using XMFLOAT2  = Vector2;
    using XMFLOAT3  = Vector3;
    using XMFLOAT4  = Vector4;
    using XMMATRIX  = Matrix4x4;
    using XMVECTOR  = Vector4;
    #ifndef XM_PI
        #define XM_PI 3.141592653589793f
    #endif
    #ifndef XM_2PI
        #define XM_2PI 6.283185307179586f
    #endif
    #ifndef XM_PIDIV2
        #define XM_PIDIV2 1.5707963267948966f
    #endif
    #ifndef XM_PIDIV4
        #define XM_PIDIV4 0.7853981633974483f
    #endif
    #ifndef XMConvertToRadians
        #define XMConvertToRadians(deg) ((deg) * (3.141592653589793f / 180.0f))
    #endif
    #ifndef XMConvertToDegrees
        #define XMConvertToDegrees(rad) ((rad) * (180.0f / 3.141592653589793f))
    #endif

    // Non-DX math function stubs — provide XM* API so shared .cpp files compile
    // without DirectXMath. GLTFAnimator.cpp defines CPGE_MATH_STUBS_DEFINED before
    // its includes to suppress these and use its own local stubs instead.
    #ifndef CPGE_MATH_STUBS_DEFINED
    #define CPGE_MATH_STUBS_DEFINED

    using XMFLOAT4X4 = Matrix4x4;  // DX storage type; same layout as XMMATRIX on non-DX builds

    inline Matrix4x4 operator*(const Matrix4x4& a, const Matrix4x4& b) {
        Matrix4x4 r;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                r.m[i][j] = 0.0f;
                for (int k = 0; k < 4; k++) r.m[i][j] += a.m[i][k] * b.m[k][j];
            }
        return r;
    }
    inline Matrix4x4& operator*=(Matrix4x4& a, const Matrix4x4& b) { a = a * b; return a; }

    inline XMVECTOR XMLoadFloat3(const XMFLOAT3* v) { return XMVECTOR(v->x, v->y, v->z, 0.0f); }
    inline void     XMStoreFloat3(XMFLOAT3* d, XMVECTOR v) { d->x = v.x; d->y = v.y; d->z = v.z; }
    // Overloads for OpenGL/Vulkan Vertex struct where fields are float[N] C-arrays.
    inline XMVECTOR XMLoadFloat3(const float (*v)[3]) { return XMVECTOR((*v)[0], (*v)[1], (*v)[2], 0.0f); }
    inline void     XMStoreFloat3(float (*d)[3], XMVECTOR v) { (*d)[0]=v.x; (*d)[1]=v.y; (*d)[2]=v.z; }

    inline XMMATRIX XMMatrixIdentity() { return XMMATRIX(); }

    inline XMMATRIX XMMatrixScaling(float x, float y, float z) {
        XMMATRIX m; m.m[0][0] = x; m.m[1][1] = y; m.m[2][2] = z; return m;
    }
    inline XMMATRIX XMMatrixRotationX(float a) {
        XMMATRIX m;
        const float c = cosf(a), s = sinf(a);                    // evaluate each trig function once, not twice
        m.m[1][1] = c; m.m[1][2] = s;
        m.m[2][1] = -s; m.m[2][2] = c;
        return m;
    }
    inline XMMATRIX XMMatrixRotationY(float a) {
        XMMATRIX m;
        const float c = cosf(a), s = sinf(a);
        m.m[0][0] = c; m.m[0][2] = -s;
        m.m[2][0] = s; m.m[2][2] = c;
        return m;
    }
    inline XMMATRIX XMMatrixRotationZ(float a) {
        XMMATRIX m;
        const float c = cosf(a), s = sinf(a);
        m.m[0][0] = c; m.m[0][1] = s;
        m.m[1][0] = -s; m.m[1][1] = c;
        return m;
    }
    inline XMMATRIX XMMatrixMultiply(const XMMATRIX& a, const XMMATRIX& b) {
        XMMATRIX r;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                r.m[i][j] = 0.0f;
                for (int k = 0; k < 4; k++) r.m[i][j] += a.m[i][k] * b.m[k][j];
            }
        return r;
    }
    inline XMMATRIX XMMatrixRotationRollPitchYaw(float pitch, float yaw, float roll) {
        return XMMatrixMultiply(XMMatrixMultiply(XMMatrixRotationX(pitch), XMMatrixRotationY(yaw)), XMMatrixRotationZ(roll));
    }
    // Stub: view matrix comes from the renderer's camera, not this math path on non-DX builds.
    inline XMMATRIX XMMatrixLookAtLH(XMVECTOR, XMVECTOR, XMVECTOR) { return XMMATRIX(); }

    inline XMVECTOR XMVector3Normalize(XMVECTOR v) {
        float len = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
        return len > 0.0f ? XMVECTOR(v.x / len, v.y / len, v.z / len, 0.0f) : XMVECTOR();
    }
    inline XMVECTOR XMVector3Dot(XMVECTOR a, XMVECTOR b) {
        float d = a.x * b.x + a.y * b.y + a.z * b.z;
        return XMVECTOR(d, d, d, d);
    }
    inline XMVECTOR XMQuaternionNormalize(XMVECTOR q) {
        float len = sqrtf(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
        return len > 0.0f ? XMVECTOR(q.x/len, q.y/len, q.z/len, q.w/len) : XMVECTOR(0,0,0,1);
    }

    // Vector construction and component extraction
    inline XMVECTOR XMVectorSet(float x, float y, float z, float w) { return XMVECTOR(x, y, z, w); }
    inline float    XMVectorGetX(XMVECTOR v) { return v.x; }
    inline float    XMVectorGetY(XMVECTOR v) { return v.y; }
    inline float    XMVectorGetZ(XMVECTOR v) { return v.z; }
    inline float    XMVectorGetW(XMVECTOR v) { return v.w; }

    // Vector arithmetic
    inline XMVECTOR XMVectorAdd  (XMVECTOR a, XMVECTOR b) { return a + b; }
    inline XMVECTOR XMVectorScale(XMVECTOR v, float s)    { return v * s; }
    inline XMVECTOR XMVectorSubtract(XMVECTOR a, XMVECTOR b) { return a - b; }

    // Transform a direction vector (w=0) by a matrix — ignores translation row.
    inline XMVECTOR XMVector3TransformNormal(XMVECTOR v, const XMMATRIX& m) {
        return XMVECTOR(
            v.x*m.m[0][0] + v.y*m.m[1][0] + v.z*m.m[2][0],
            v.x*m.m[0][1] + v.y*m.m[1][1] + v.z*m.m[2][1],
            v.x*m.m[0][2] + v.y*m.m[1][2] + v.z*m.m[2][2],
            0.0f);
    }

    // Quaternion (x,y,z,w) to 4×4 rotation matrix.
    inline XMMATRIX XMMatrixRotationQuaternion(XMVECTOR q) {
        float x=q.x, y=q.y, z=q.z, w=q.w;
        XMMATRIX m;
        m.m[0][0]=1-2*(y*y+z*z); m.m[0][1]=2*(x*y+w*z); m.m[0][2]=2*(x*z-w*y); m.m[0][3]=0;
        m.m[1][0]=2*(x*y-w*z); m.m[1][1]=1-2*(x*x+z*z); m.m[1][2]=2*(y*z+w*x); m.m[1][3]=0;
        m.m[2][0]=2*(x*z+w*y); m.m[2][1]=2*(y*z-w*x); m.m[2][2]=1-2*(x*x+y*y); m.m[2][3]=0;
        m.m[3][0]=0; m.m[3][1]=0; m.m[3][2]=0; m.m[3][3]=1;
        return m;
    }

    // Left-handed perspective projection (stub — OpenGL camera supplies its own matrix at runtime).
    inline XMMATRIX XMMatrixPerspectiveFovLH(float fovY, float aspect, float nearZ, float farZ) {
        float sy = 1.0f / tanf(fovY * 0.5f);
        float sx = sy / aspect;
        float zz = farZ / (farZ - nearZ);
        XMMATRIX m;
        m.m[0][0]=sx; m.m[0][1]=0;  m.m[0][2]=0;   m.m[0][3]=0;
        m.m[1][0]=0;  m.m[1][1]=sy; m.m[1][2]=0;   m.m[1][3]=0;
        m.m[2][0]=0;  m.m[2][1]=0;  m.m[2][2]=zz;  m.m[2][3]=1;
        m.m[3][0]=0;  m.m[3][1]=0;  m.m[3][2]=-nearZ*zz; m.m[3][3]=0;
        return m;
    }

    // Transposed-matrix vector transform (position, w=1).
    inline XMVECTOR XMVector3Transform(XMVECTOR v, const XMMATRIX& m) {
        return XMVECTOR(
            v.x*m.m[0][0] + v.y*m.m[1][0] + v.z*m.m[2][0] + m.m[3][0],
            v.x*m.m[0][1] + v.y*m.m[1][1] + v.z*m.m[2][1] + m.m[3][1],
            v.x*m.m[0][2] + v.y*m.m[1][2] + v.z*m.m[2][2] + m.m[3][2],
            1.0f);
    }

    // Transform position by matrix and perspective-divide by w.
    inline XMVECTOR XMVector3TransformCoord(XMVECTOR v, const XMMATRIX& m) {
        float x = v.x*m.m[0][0] + v.y*m.m[1][0] + v.z*m.m[2][0] + m.m[3][0];
        float y = v.x*m.m[0][1] + v.y*m.m[1][1] + v.z*m.m[2][1] + m.m[3][1];
        float z = v.x*m.m[0][2] + v.y*m.m[1][2] + v.z*m.m[2][2] + m.m[3][2];
        float w = v.x*m.m[0][3] + v.y*m.m[1][3] + v.z*m.m[2][3] + m.m[3][3];
        float iw = (fabsf(w) > 1e-6f) ? 1.0f/w : 1.0f;
        return XMVECTOR(x*iw, y*iw, z*iw, 1.0f);
    }

    // Broadcast the 3D length of a vector into all four lanes.
    inline XMVECTOR XMVector3Length(XMVECTOR v) {
        float len = sqrtf(v.x*v.x + v.y*v.y + v.z*v.z);
        return XMVECTOR(len, len, len, len);
    }

    // Load/store for 4x4 float matrix (XMMATRIX == XMFLOAT4X4 on non-DX builds).
    inline XMMATRIX  XMLoadFloat4x4(const XMFLOAT4X4* m) { return *m; }
    inline void      XMStoreFloat4x4(XMFLOAT4X4* d, XMMATRIX m) { *d = m; }

    // Load/store for a 4-component float vector.
    inline XMVECTOR  XMLoadFloat4(const XMFLOAT4* v) { return *v; }
    inline void      XMStoreFloat4(XMFLOAT4* d, XMVECTOR v) { *d = v; }

    // Decompose a TRS matrix into scale, rotation quaternion, and translation.
    // Returns true; outScale/outRotQuat/outTrans are XMVECTOR (xyz, xyzw, xyz).
    inline bool XMMatrixDecompose(XMVECTOR* outScale, XMVECTOR* outRotQuat, XMVECTOR* outTrans, const XMMATRIX& M) {
        *outTrans = XMVECTOR(M.m[3][0], M.m[3][1], M.m[3][2], 0.0f);
        float sx = sqrtf(M.m[0][0]*M.m[0][0] + M.m[0][1]*M.m[0][1] + M.m[0][2]*M.m[0][2]);
        float sy = sqrtf(M.m[1][0]*M.m[1][0] + M.m[1][1]*M.m[1][1] + M.m[1][2]*M.m[1][2]);
        float sz = sqrtf(M.m[2][0]*M.m[2][0] + M.m[2][1]*M.m[2][1] + M.m[2][2]*M.m[2][2]);
        *outScale = XMVECTOR(sx, sy, sz, 0.0f);
        if (sx < 1e-6f || sy < 1e-6f || sz < 1e-6f) { *outRotQuat = XMVECTOR(0,0,0,1); return true; }
        float isx=1.f/sx, isy=1.f/sy, isz=1.f/sz;
        float r00=M.m[0][0]*isx, r01=M.m[0][1]*isx, r02=M.m[0][2]*isx;
        float r10=M.m[1][0]*isy, r11=M.m[1][1]*isy, r12=M.m[1][2]*isy;
        float r20=M.m[2][0]*isz, r21=M.m[2][1]*isz, r22=M.m[2][2]*isz;
        float trace=r00+r11+r22;
        float qx,qy,qz,qw;
        if (trace>0) { float s=0.5f/sqrtf(trace+1.f); qw=0.25f/s; qx=(r21-r12)*s; qy=(r02-r20)*s; qz=(r10-r01)*s; }
        else if (r00>r11&&r00>r22) { float s=2.f*sqrtf(1.f+r00-r11-r22); qw=(r21-r12)/s; qx=0.25f*s; qy=(r01+r10)/s; qz=(r02+r20)/s; }
        else if (r11>r22) { float s=2.f*sqrtf(1.f+r11-r00-r22); qw=(r02-r20)/s; qx=(r01+r10)/s; qy=0.25f*s; qz=(r12+r21)/s; }
        else { float s=2.f*sqrtf(1.f+r22-r00-r11); qw=(r10-r01)/s; qx=(r02+r20)/s; qy=(r12+r21)/s; qz=0.25f*s; }
        *outRotQuat = XMVECTOR(qx,qy,qz,qw);
        return true;
    }

    // Translation matrix from x, y, z.
    inline XMMATRIX XMMatrixTranslation(float x, float y, float z) {
        XMMATRIX m; m.m[3][0]=x; m.m[3][1]=y; m.m[3][2]=z; return m;
    }

    // Cross product of two 3D vectors (w=0).
    inline XMVECTOR XMVector3Cross(XMVECTOR a, XMVECTOR b) {
        return XMVECTOR(
            a.y*b.z - a.z*b.y,
            a.z*b.x - a.x*b.z,
            a.x*b.y - a.y*b.x,
            0.0f);
    }

    // Build a 4x4 matrix from 16 individual floats in row-major order.
    inline XMMATRIX XMMatrixSet(
        float m00, float m01, float m02, float m03,
        float m10, float m11, float m12, float m13,
        float m20, float m21, float m22, float m23,
        float m30, float m31, float m32, float m33)
    {
        XMMATRIX m;
        m.m[0][0]=m00; m.m[0][1]=m01; m.m[0][2]=m02; m.m[0][3]=m03;
        m.m[1][0]=m10; m.m[1][1]=m11; m.m[1][2]=m12; m.m[1][3]=m13;
        m.m[2][0]=m20; m.m[2][1]=m21; m.m[2][2]=m22; m.m[2][3]=m23;
        m.m[3][0]=m30; m.m[3][1]=m31; m.m[3][2]=m32; m.m[3][3]=m33;
        return m;
    }

    // Transpose a 4x4 matrix.
    inline XMMATRIX XMMatrixTranspose(const XMMATRIX& src) {
        XMMATRIX r;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                r.m[i][j] = src.m[j][i];
        return r;
    }

    // Extract a unit quaternion (x,y,z,w) from an orthonormal rotation matrix.
    inline XMVECTOR XMQuaternionRotationMatrix(const XMMATRIX& m) {
        float r00=m.m[0][0], r11=m.m[1][1], r22=m.m[2][2];
        float r21=m.m[2][1], r12=m.m[1][2];
        float r02=m.m[0][2], r20=m.m[2][0];
        float r10=m.m[1][0], r01=m.m[0][1];
        float trace = r00+r11+r22;
        float qx, qy, qz, qw;
        if (trace > 0.0f) {
            float s=0.5f/sqrtf(trace+1.f);
            qw=0.25f/s; qx=(r21-r12)*s; qy=(r02-r20)*s; qz=(r10-r01)*s;
        } else if (r00>r11 && r00>r22) {
            float s=2.f*sqrtf(1.f+r00-r11-r22);
            qw=(r21-r12)/s; qx=0.25f*s; qy=(r01+r10)/s; qz=(r02+r20)/s;
        } else if (r11>r22) {
            float s=2.f*sqrtf(1.f+r11-r00-r22);
            qw=(r02-r20)/s; qx=(r01+r10)/s; qy=0.25f*s; qz=(r12+r21)/s;
        } else {
            float s=2.f*sqrtf(1.f+r22-r00-r11);
            qw=(r10-r01)/s; qx=(r02+r20)/s; qy=(r12+r21)/s; qz=0.25f*s;
        }
        return XMVECTOR(qx, qy, qz, qw);
    }

    #endif // CPGE_MATH_STUBS_DEFINED

    // Empty DirectX namespace stub — lets "using namespace DirectX;" in shared
    // headers compile without pulling in any DX symbols.
    namespace DirectX {}
#endif // !__USE_DIRECTX_11__ && !__USE_DIRECTX_12__ && !(VULKAN && PLATFORM_WINDOWS)

// ── Assembly optimisation routines ──────────────────────────────────────────
// MemoryCopy / MemoryZero / MatrixCopy4x4F — ml64.exe MASM routines on Windows
// x64; portable inline memcpy/memset wrappers on every other platform (see
// assembly.h). Included on all platforms so the render-frame files can call
// them without a per-file include; the header itself selects the backend.
#include "assembly.h"

//------------------------------------------
// XM / MP3 Modules
//------------------------------------------
const int MAX_GLOBAL_VOLUME = 64;

#if defined(__USE_MP3PLAYER__)
    inline const std::filesystem::path mp3FilePlaylist[] = { L"game1.mp3" };
    inline const std::filesystem::path SingleMP3Filename = "game1.mp3";
    inline const int MAX_MP3_MODULES = ARRAYSIZE(mp3FilePlaylist);
#endif

#if defined(__USE_XMPLAYER__)
    inline const std::filesystem::path xmFilePlaylist[] = { L"thevoid.xm", L"electro2.xm", L"battle.xm" };
    inline const std::filesystem::path SingleXMFilename = "todie4.xm";
    inline const std::filesystem::path IntroXMFilename = "thevoid.xm";
    inline const int MAX_XM_MODULES = ARRAYSIZE(xmFilePlaylist);
#endif

//------------------------------------------------
// File Tables for Assets (AssetsDir is prepended)
//------------------------------------------------
const std::filesystem::path AssetsDir = L"./Assets/";
const std::filesystem::path WinAssetsDir = L".\\Assets\\";
const std::filesystem::path ShadersDir = L"./Assets/Shaders/";

// Models geometry cache — written on clean exit, loaded on startup to skip full GLTF re-parse.
#define MODELS_CACHE_FILENAME "cache.dat"

// ------------------------------------------------------------------------------------
// Call-Stack Log  (ExceptionHandler.cpp — _DEBUG builds only)
// ------------------------------------------------------------------------------------
// Written immediately after any unhandled exception or fatal signal in _DEBUG builds.
// The log contains a human-readable header (exception type, code, fault address, PID,
// TID, platform) followed by up to 25 annotated stack frames traced back from the
// crash point, and a breadcrumb trail of the last RECORD_FUNCTION_CALL() entries.
//
// How to use:
//   - No manual call needed for crash logging; ExceptionHandler writes it automatically.
//   - Sprinkle  RECORD_FUNCTION_CALL()  in high-level functions you want tracked in
//     the breadcrumb trail (already a no-op in Release builds).
//   - After a crash, open the file in any text editor — no special tools required.
//
// Where the file is written (platform-specific):
//   Windows  : process working directory  (next to the .exe)
//   Linux    : process working directory
//   macOS    : process working directory
//   Android  : /data/local/tmp/
//   iOS      : $TMPDIR  (the app sandbox temp folder, guaranteed writable)
//
// Only produced in _DEBUG builds; Release builds skip writing entirely.
// ------------------------------------------------------------------------------------
#define CALLSTACK_LOG_FILENAME "Except-CallStack.log"

// Shaders (Just the name, without the extension ie. .hlsl or .glsl
const std::vector<std::string> MyShaders = { "ModelVertex", "ModelPixel" };

// Reserved Shader Slots for Render Pipeline ( b? slot )
const int SLOT_CONST_BUFFER = 0;                                                // Constant Buffer Slot
const int SLOT_LIGHT_BUFFER = 1;                                                // Model Light Buffer Slot
const int SLOT_DEBUG_BUFFER = 2;                                                // Debug Buffer Slot
const int SLOT_GLOBAL_LIGHT_BUFFER = 3;                                         // Global Light Buffer Slot
const int SLOT_MATERIAL_BUFFER = 4;                                             // Material Buffer Slot
const int SLOT_ENVIRONMENT_BUFFER = 5;                                          // Environment Settings Buffer Slot
const int SLOT_SHADOW_BUFFER = 6;                                               // Shadow Constant Buffer Slot (b6)

// Reserved Texture Slots for Pixel Shader ( t? slot ).
const int SLOT_diffuseTexture = 0;                                              // Diffuse Textures.
const int SLOT_normalMap = 1;                                                   // Normal Texture Mappings.
const int SLOT_metallicMap = 2;                                                 // Metallic Mappings.
const int SLOT_roughnessMap = 3;                                                // Roughness Mappings.
const int SLOT_aoMap = 4;                                                       // Ambient Occulusion Mapping.
const int SLOT_environmentMap = 5;                                              // Environment Mappings for Reflections.
const int SLOT_glossMap = 6;                                                    // Gloss / Smoothness Map (roughness = 1 - gloss.r)
const int SLOT_emissiveMap = 7;                                                 // Emissive Texture Map (multiplied by EmissiveFactor)
const int SLOT_shadowMap = 8;                                                   // Shadow Depth Map for PCF Shadow Sampling (directional light)
const int SLOT_localShadowMap = 9;                                              // Spot / point shadow depth array (Texture2DArray)
const int SLOT_sceneProbe = 10;                                                 // Scene reflection probe cube map (renderer-owned, see Lights.h)
const int SLOT_planarMap = 11;                                                  // Planar reflection mirror render (renderer-owned, see Lights.h)

// Reserved Sampler Slots for Pixel Shader ( s? slot )
const int SLOT_SAMPLER_STATE = 0;
const int SLOT_ENVIRO_SAMPLER_STATE = 1;
const int SLOT_SHADOW_SAMPLER_STATE = 2;                                        // Shadow Comparison Sampler (PCF)

// Loader text vertical position as a fraction of screen height (all pipelines).
// Platform-independent, so it lives outside the PLATFORM_WINDOWS block below
// (FXManager / IOLoaderThread use it on Linux too).
constexpr float LOADER_TEXT_Y_RATIO = 0.65f;

#if defined(PLATFORM_WINDOWS)
    //------------------------------------------
    // VIDEO & Window Specs: Default Settings
    //------------------------------------------
    const bool START_IN_FULLSCREEN = false;

    const int MAX_WINDOWS = 32;
    const int MAX_SCREEN_MODES = 64;
#endif

// -----------------------------------
// Game Player Relative information
// -----------------------------------
// Player Joystick Controls
const int PLAYER_1 = 0;
const int PLAYER_2 = 1;
//const int PLAYER_3 = 2;
//const int PLAYER_4 = 3;

// 2D Textures
inline const std::wstring texFilename[] = {
    L"cursor1.png", L"bg1.jpg", L"loadingring.png", L"window1.png", L"rectbutton1up.png",
    L"winclosebut1up.png", L"bevel1.png", L"titlebar1a.png", L"titlebar1.png",
    L"splash1.png", L"gameintro1.png",
    L"titlebar2.png", L"winbody2.png", L"button2up.png", L"button2down.png", L"logo.png",
    L"tab2red.png", L"tab1gmg.png", L"loading.png", L"tsoo.png",
    L"tileset1.png"

};

// 3D Textures
inline const std::wstring tex3DFilename[] = {
    L"bricks1.png", L"water1.jpg"
};

// 3D Models
inline const std::wstring modelFilePath[] = {
    L"", L"cube1.obj", L"floor1.obj"
};

const int MAX_TEXTURE_BUFFERS = ARRAYSIZE(texFilename);
const int MAX_TEXTURE_BUFFERS_3D = ARRAYSIZE(tex3DFilename);
const int MAX_MODEL_FILES = ARRAYSIZE(modelFilePath);

// Returns the canonical aspect ratio for a given resolution.
// Matches against the standard display-mode table; falls back to w/h.
inline float LookupAspectRatio(int w, int h)
{
    struct Entry { int w, h; float ar; };
    static constexpr Entry kTable[] = {
        // 16:9
        { 1280,  720, 16.f/9.f }, { 1366,  768, 16.f/9.f }, { 1600,  900, 16.f/9.f },
        { 1920, 1080, 16.f/9.f }, { 2560, 1440, 16.f/9.f }, { 3840, 2160, 16.f/9.f },
        { 7680, 4320, 16.f/9.f },
        // 16:10
        { 1280,  800, 16.f/10.f }, { 1680, 1050, 16.f/10.f },
        { 1920, 1200, 16.f/10.f }, { 2560, 1600, 16.f/10.f },
        // 21:9 ultrawide
        { 2560, 1080, 21.f/9.f }, { 3440, 1440, 21.f/9.f }, { 5120, 2160, 21.f/9.f },
        // 32:9 super-ultrawide
        { 3840, 1080, 32.f/9.f }, { 5120, 1440, 32.f/9.f },
        // 4:3
        {  640,  480, 4.f/3.f }, {  800,  600, 4.f/3.f }, { 1024,  768, 4.f/3.f },
        { 1600, 1200, 4.f/3.f }, { 2048, 1536, 4.f/3.f },
        // 3:2
        {  480,  320, 3.f/2.f }, { 1152,  768, 3.f/2.f }, { 1440,  960, 3.f/2.f },
        // 5:4
        { 1280, 1024, 5.f/4.f }, { 2560, 2048, 5.f/4.f },
        // 17:9 DCI cinema
        { 2048, 1080, 17.f/9.f }, { 4096, 2160, 17.f/9.f },
    };
    for (const auto& e : kTable)
        if (e.w == w && e.h == h) return e.ar;
    return (h > 0) ? static_cast<float>(w) / static_cast<float>(h) : 16.f/9.f;
}

// Model Names
const std::wstring ShipName1 = L"Ship1";

// ----------------------------------------------------------------------------------------------
// Linux/POSIX helpers (non-Windows only; the Windows build is untouched)
// ----------------------------------------------------------------------------------------------
#if !defined(PLATFORM_WINDOWS)
    #include <cwchar>   // std::wcstombs (NarrowPathForFstream)
    #include <cstdlib>  // std::size_t

    // NarrowPathForFstream() — libstdc++ has no std::wstring fstream constructor
    // (that is an MSVC extension), so wide paths must be narrowed before opening
    // a file. Engine paths are ASCII; wcstombs with a byte-wise fallback keeps
    // this correct even in the C locale.
    inline std::string NarrowPathForFstream(const std::wstring& wide)
    {
        std::string narrow(wide.size(), '\0');
        std::size_t converted = std::wcstombs(narrow.data(), wide.c_str(), narrow.size());
        if (converted == static_cast<std::size_t>(-1))
        {
            narrow.clear();
            for (wchar_t ch : wide)
                narrow.push_back(ch <= 0x7F ? static_cast<char>(ch) : '?');
            return narrow;
        }
        narrow.resize(converted);
        return narrow;
    }
#endif // !PLATFORM_WINDOWS
