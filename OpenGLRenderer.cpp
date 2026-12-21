// -------------------------------------------------------------------------------------------------------------
// OpenGLRenderer.cpp - OpenGL Renderer Implementation
// 
// This file contains the complete implementation of the OpenGLRenderer class for cross-platform
// OpenGL rendering support. It handles initialization, resource management, and rendering operations
// for Windows, Linux, Android, iOS, and macOS platforms using conditional compilation.
//
// The implementation follows the same architectural patterns as DX11Renderer but uses OpenGL
// instead of DirectX for graphics operations.
// -------------------------------------------------------------------------------------------------------------

#define NOMINMAX                                                                // Prevent Windows min/max macro conflicts

#include "Includes.h"
#include "VectorAA.h"

// OpenGL Required Headers & Linking
#include "Renderer.h"

// Perform Renderer to USE Test.
// This is done to ensure we only include required code.
// Meaning, if we are NOT using this Renderer, forget it
// and DO NOT include its code.
#if defined(__USE_OPENGL__)
#include "OpenGLRenderer.h"
#include "Debug.h"
#include "WinSystem.h"
#include "Configuration.h"
#include "FXManager.h"
#include "GUIManager.h"
#include "Models.h"
#include "OpenGLModels.h"
#include "Lights.h"
#include "SceneManager.h"
#include "MoviePlayer.h"
#include <cstddef>                                                               // offsetof (batched 2D vertex layout)
#include "MathPrecalculation.h"                                             // FAST_SIN / FAST_COS (table trig) for the unit-circle table of the batched 2D circles
#include "assembly.h"

// Platform-specific linking directives
#if defined(_WIN32) || defined(_WIN64)
#pragma comment(lib, "opengl32.lib")                                            // Link Windows OpenGL library
#pragma comment(lib, "glu32.lib")                                               // Link Windows GLU library
#pragma comment(lib, "glew32s.lib")                                             // Link GLEW static library (GLEW_STATIC is defined in OpenGLRenderer.h)
#pragma comment(lib, "gdiplus.lib")                                             // Link GDI+ for texture loading
#pragma comment(lib, "dxgi.lib")                                                // DXGI — used for GPU VRAM / capability detection
#include <gdiplus.h>
#include <dxgi.h>                                                               // GPU adapter enumeration
#endif

#if defined(PLATFORM_LINUX)
    // GLX_ARB_create_context tokens live in <GL/glxext.h>, which <GL/glx.h>
    // does not pull in on all distros; define them here if they are missing.
    #ifndef GLX_CONTEXT_MAJOR_VERSION_ARB
        #define GLX_CONTEXT_MAJOR_VERSION_ARB   0x2091
        #define GLX_CONTEXT_MINOR_VERSION_ARB   0x2092
        #define GLX_CONTEXT_FLAGS_ARB           0x2094
        #define GLX_CONTEXT_PROFILE_MASK_ARB    0x9126
        #define GLX_CONTEXT_DEBUG_BIT_ARB       0x00000001
        #define GLX_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
    #endif
#endif

// Static member initialization
std::mutex OpenGLRenderer::s_renderMutex;                                      // Initialize static render synchronization mutex
std::mutex OpenGLRenderer::s_loaderMutex;                                      // Initialize static loader synchronization mutex

// Converts one BGRA glyph pixel (from GDI's white-rasterised bitmap) in place to the
// requested RGBA color, using the source luminance as the alpha channel. Shared by
// RenderTextToTexture and DrawMyTextStyled so the per-pixel body of both tight
// text-rasterisation loops lives in one place; inline since it is invoked once per pixel.
// ApplyGlyphColorAlpha moved to windows-opengl-render.cpp with the text-
// rasterisation functions that use it (24 Nov 2026).

class LightsManager;                                                            // Forward declaration for lighting system

// External global references required by the renderer
extern HWND hwnd;                                                               // Main window handle
extern HINSTANCE hInst;                                                         // Application instance handle
extern GUIManager guiManager;                                                   // GUI management system
extern Debug debug;                                                             // Debug logging system
extern SystemUtils sysUtils;                                                    // System utilities
extern SceneManager scene;                                                      // Scene management system
extern ThreadManager threadManager;                                             // Thread management system
extern FXManager fxManager;                                                    // Effects management system
extern Vector2 myMouseCoords;                                                   // Current mouse coordinates
extern Model models[MAX_MODELS];                                                // Global model array
extern LightsManager lightsManager;                                             // Lighting management system
extern MoviePlayer moviePlayer;                                                 // Video playback system
extern WindowMetrics winMetrics;                                                // Window metrics and properties

extern bool bResizing;                                                          // Window resize state flag
extern std::atomic<bool> bResizeInProgress;                                     // Prevents multiple resize operations
extern std::atomic<bool> bFullScreenTransition;                                // Prevents handling during fullscreen transitions

// Constructor/Destructor
OpenGLRenderer::OpenGLRenderer()
{
    // IMPORTANT: Set the RendererType to OpenGL SO that the Engine knows which renderer to use and refer too.
    sName = threadManager.getThreadName(THREAD_RENDERER);                       // Get thread name from thread manager
    RenderType = RendererType::RT_OpenGL;                                       // Set renderer type to OpenGL

    // Initialize OpenGL context structure to zero
    SecureZeroMemory(&m_glContext, sizeof(m_glContext));                        // Clear OpenGL context structure
    SecureZeroMemory(&m_2dTextures, sizeof(m_2dTextures));                      // Clear 2D texture array
    SecureZeroMemory(&m_3dTextures, sizeof(m_3dTextures));                      // Clear 3D texture array
    SecureZeroMemory(&My2DBlitQueue, sizeof(My2DBlitQueue));                    // Clear 2D blit queue
    SecureZeroMemory(&screenModes, sizeof(screenModes));                        // Clear screen modes array
    SecureZeroMemory(&m_uniformBuffers, sizeof(m_uniformBuffers));              // Clear uniform buffer array

    // Initialize OpenGL object IDs to invalid values
    m_framebufferID = 0;                                                        // Initialize framebuffer ID
    m_colorTextureID = 0;                                                       // Initialize color texture ID
    m_depthTextureID = 0;                                                       // Initialize depth texture ID
    m_vertexArrayID = 0;                                                        // Initialize vertex array ID

    // Initialize shader program structure
    m_mainShaderProgram.programID = 0;                                          // Initialize main shader program ID
    m_mainShaderProgram.vertexShaderID = 0;                                     // Initialize vertex shader ID
    m_mainShaderProgram.fragmentShaderID = 0;                                   // Initialize fragment shader ID
    m_mainShaderProgram.isLinked = false;                                       // Set shader program as not linked

#if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
    debug.logLevelMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Constructor initialized successfully"); // Log successful constructor initialization
#endif
}

OpenGLRenderer::~OpenGLRenderer()
{
    if (bIsDestroyed.load()) return;                                            // Prevent double destruction

    Cleanup();                                                                  // Perform cleanup operations
    debug.logLevelMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Cleaned up and Destroyed!"); // Log successful destruction
    bIsDestroyed.store(true);                                                   // Mark as destroyed
}

//-----------------------------------------
// Core Rendering Interface
//-----------------------------------------
void OpenGLRenderer::Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance) {
    // Set the Renderer Name
    RendererName(RENDERER_NAME);                                                // Set renderer identification name
    // Use config as the authoritative back-buffer size — winMetrics.clientWidth/Height
    // reflect the windowed window and would create a windowed-size context even when
    // fullscreen exclusive is requested in the config.
    iOrigWidth  = config.myConfig.resolutionWidth;
    iOrigHeight = config.myConfig.resolutionHeight;

    InitPlatformTextBackend();

    #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
        debug.logDebugMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Initializing with dimensions %dx%d", iOrigWidth, iOrigHeight); // Log initialization parameters
    #endif

    // Seed render-target dimensions before SetupViewport is called
    m_renderTargetWidth  = iOrigWidth;
    m_renderTargetHeight = iOrigHeight;
    m_angle = RenderAngle::Latch(config.myConfig.renderAngle);                 // Render Angle: fixed until the next video restart

    // Initialize OpenGL Context and Extensions
    CreateOpenGLContext(hwnd);                                                  // Create platform-specific OpenGL context
    SetupPlatformSpecificContext();                                             // Configure vsync and platform post-context state
    InitializeOpenGLExtensions();                                               // Initialize OpenGL extensions and function pointers

    // GPU capability detection — GL provides name; DXGI provides VRAM on Windows
    {
        const GLubyte* glRenderer = glGetString(GL_RENDERER);
        const GLubyte* glVendor   = glGetString(GL_VENDOR);
        std::wstring gpuName = L"Unknown";
        if (glRenderer) { std::string s((const char*)glRenderer); gpuName = std::wstring(s.begin(), s.end()); }
        std::wstring vendorName = L"Unknown";
        if (glVendor)   { std::string s((const char*)glVendor);   vendorName = std::wstring(s.begin(), s.end()); }

        DetectPlatformGPUCaps();
        m_isUMA       = (m_dedicatedVRAMMB == 0);
        m_isLowEndGPU = (m_dedicatedVRAMMB < 2048 || m_isUMA);

        debug.logDebugMessage(LogLevel::LOG_INFO,
            L"OpenGLRenderer: GPU Caps: %s (%s), VRAM: %llu MB, Shared: %llu MB, UMA: %s, LowEnd: %s",
            gpuName.c_str(), vendorName.c_str(),
            m_dedicatedVRAMMB, m_sharedSystemMemMB,
            m_isUMA       ? L"Yes" : L"No",
            m_isLowEndGPU ? L"Yes" : L"No");
        if (m_isLowEndGPU)
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"OpenGLRenderer: Low-end GPU detected — reduced VRAM or integrated/UMA architecture.");
    }
    CreateFramebufferObjects();                                                 // Create OpenGL framebuffer objects
    SetupViewport();                                                            // Setup OpenGL viewport configuration
    SetupRenderStates();                                                        // Setup OpenGL rendering pipeline states
    LoadShaders();                                                              // Load and compile OpenGL shaders

    // Create Uniform Buffer Objects for shader data
    for (int i = 0; i < 8; ++i) {                                               // Create 8 uniform buffer objects
        glGenBuffers(1, &m_uniformBuffers[i].bufferID);                         // Generate OpenGL buffer object
        m_uniformBuffers[i].target = GL_UNIFORM_BUFFER;                         // Set buffer target type
        m_uniformBuffers[i].usage = GL_DYNAMIC_DRAW;                            // Set buffer usage pattern
        m_uniformBuffers[i].isAllocated = false;                                // Mark as not yet allocated

        #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
            if (!CheckOpenGLError("Create Uniform Buffer " + std::to_string(i))) {  // Check for OpenGL errors
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"OpenGLRenderer: Failed to create uniform buffer %d", i); // Log error if buffer creation failed
                return;                                                             // Exit initialization on error
            }
        #endif
    }

    // Initialize Camera Uniform Buffer — GLSL binding 0 (ConstantBuffer: world/view/proj/camPos)
    glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_VIEW_MATRIX].bufferID);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(ConstantBuffer), nullptr, GL_DYNAMIC_DRAW);
    m_uniformBuffers[UNIFORM_VIEW_MATRIX].size = sizeof(ConstantBuffer);
    m_uniformBuffers[UNIFORM_VIEW_MATRIX].isAllocated = true;
    glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_CONSTANT_BUFFER, m_uniformBuffers[UNIFORM_VIEW_MATRIX].bufferID);

    #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
        if (!CheckOpenGLError("Camera Uniform Buffer Setup")) {                     // Check for OpenGL errors
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"OpenGLRenderer: Failed to create camera uniform buffer"); // Log error if camera buffer setup failed
            return;                                                                 // Exit initialization on error
        }
    #endif

    // Initialize our Camera to default values
    if (!threadManager.threadVars.bIsResizing.load())                           // Only initialize camera if not resizing
    {
        myCamera.SetupDefaultCamera(iOrigWidth, iOrigHeight);                   // Setup camera with default parameters
    }

    // Create Global Light Uniform Buffer — GLSL binding 3 (GlobalLightBuffer in ModelPixel.glsl).
    // IMPORTANT: use GLSL_BINDING_GLOBAL_LIGHT (3), not the array index UNIFORM_GLOBAL_LIGHT_BUFFER (5).
    // The GLSL shader declares layout(std140, binding=3) uniform GlobalLightBuffer; the binding
    // point in glBindBufferBase must match that declaration exactly.
    glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_GLOBAL_LIGHT_BUFFER].bufferID);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(GlobalLightBuffer), nullptr, GL_DYNAMIC_DRAW);
    m_uniformBuffers[UNIFORM_GLOBAL_LIGHT_BUFFER].size = sizeof(GlobalLightBuffer);
    m_uniformBuffers[UNIFORM_GLOBAL_LIGHT_BUFFER].isAllocated = true;
    glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_GLOBAL_LIGHT, m_uniformBuffers[UNIFORM_GLOBAL_LIGHT_BUFFER].bufferID);

    #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
        if (!CheckOpenGLError("Global Light Buffer Setup")) {                       // Check for OpenGL errors
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"OpenGLRenderer: Failed to create global light buffer"); // Log error if light buffer setup failed
            return;                                                                 // Exit initialization on error
        }
    #endif

    // Initialize LightBuffer UBO — GLSL binding 1 (per-model LightBuffer in ModelPixel.glsl).
    // Scene lights are handled by GlobalLightBuffer (binding 3); this buffer is zeroed so that
    // numLights=0 and the per-model lights loop in the fragment shader contributes nothing,
    // avoiding any undefined behaviour from uninitialised GPU memory.
    glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_LIGHT_BUFFER].bufferID);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(GlobalLightBuffer), nullptr, GL_DYNAMIC_DRAW);
    m_uniformBuffers[UNIFORM_LIGHT_BUFFER].size = sizeof(GlobalLightBuffer);
    m_uniformBuffers[UNIFORM_LIGHT_BUFFER].isAllocated = true;
    glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_LIGHT_BUFFER, m_uniformBuffers[UNIFORM_LIGHT_BUFFER].bufferID);
    {   // Zero the buffer — numLights=0 prevents the per-model light loop in ModelPixel.glsl.
        std::vector<uint8_t> zeros(sizeof(GlobalLightBuffer), 0);
        glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(GlobalLightBuffer), zeros.data());
    }
    glBindBuffer(GL_UNIFORM_BUFFER, 0);

    // Initialize MaterialBuffer UBO — GLSL binding 4 (MaterialBuffer in ModelPixel.glsl).
    // This is updated per-draw in RenderGamePlay().  We allocate storage here and zero it so
    // the shader has consistent defaults (Kd=0, flags=0) until the first frame runs.
    glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].bufferID);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(GLMaterialUBO), nullptr, GL_DYNAMIC_DRAW);
    m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].size = sizeof(GLMaterialUBO);
    m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].isAllocated = true;
    glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_MATERIAL, m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].bufferID);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);

    // Initialize DebugBuffer UBO — GLSL binding 2 (DebugBuffer in ModelPixel.glsl).
    // debugMode=0 means full PBR rendering.  If this buffer is uninitialised the shader
    // could read a garbage mode value and return a debug visualisation instead of the scene.
    {
        glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_PROJECTION_MATRIX].bufferID);
        // DebugBuffer layout: int debugMode + float[3] pad = 16 bytes total.
        constexpr GLsizei kDebugUBOSize = 16;
        glBufferData(GL_UNIFORM_BUFFER, kDebugUBOSize, nullptr, GL_DYNAMIC_DRAW);
        m_uniformBuffers[UNIFORM_PROJECTION_MATRIX].size = kDebugUBOSize;
        m_uniformBuffers[UNIFORM_PROJECTION_MATRIX].isAllocated = true;
        glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_DEBUG_BUFFER, m_uniformBuffers[UNIFORM_PROJECTION_MATRIX].bufferID);
        std::vector<uint8_t> zeros(kDebugUBOSize, 0);           // debugMode=0 = full PBR
        glBufferSubData(GL_UNIFORM_BUFFER, 0, kDebugUBOSize, zeros.data());
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    // Initialize EnvBuffer UBO — GLSL binding 5 (EnvBuffer in ModelPixel.glsl).
    // Provides environment-map intensity, tint, and Fresnel F0 for PBR reflections.
    // Matches DX12 defaults: envIntensity=1.0, envTint=white, fresnel0=0.04 (dielectric).
    {
        GLEnvUBO env = {};
        env.envIntensity   = 1.0f;                          // full environment contribution
        env.envTint[0]     = 1.0f;                          // red   tint = white
        env.envTint[1]     = 1.0f;                          // green tint = white
        env.envTint[2]     = 1.0f;                          // blue  tint = white
        env.mipLODBias     = 0.0f;                          // no LOD bias
        env.fresnel0       = 0.04f;                         // standard dielectric F0
        glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].bufferID);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(GLEnvUBO), &env, GL_DYNAMIC_DRAW);
        m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].size = sizeof(GLEnvUBO);
        m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].isAllocated = true;
        glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_ENV_BUFFER, m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].bufferID);
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    // Initialize ShadowBuffer UBO — GLSL binding 6 (ShadowBuffer in ModelPixel.glsl).
    // useShadowMap=0.0 disables PCF shadow sampling until a shadow map is provided.
    // Matches DX12 behaviour: shadow rendering is off by default; enable by setting useShadowMap=1.0
    // and supplying a valid shadow depth map at texture unit TEXTURE_UNIT_SHADOW (t8).
    {
        GLShadowUBO shadow = {};                            // all zeros: useShadowMap=0.0 = shadows disabled
        glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffers[UNIFORM_SHADOW_BUFFER].bufferID);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(GLShadowUBO), &shadow, GL_DYNAMIC_DRAW);
        m_uniformBuffers[UNIFORM_SHADOW_BUFFER].size = sizeof(GLShadowUBO);
        m_uniformBuffers[UNIFORM_SHADOW_BUFFER].isAllocated = true;
        glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_SHADOW_BUFFER, m_uniformBuffers[UNIFORM_SHADOW_BUFFER].bufferID);
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
        if (!CheckOpenGLError("Material/Light/Debug/Env/Shadow Buffer Setup")) {
            debug.logLevelMessage(LogLevel::LOG_ERROR, L"OpenGLRenderer: Failed to create material/light/debug/env/shadow UBOs");
            return;
        }
    #endif

    sysUtils.DisableMouseCursor();                                              // Hide system mouse cursor for custom rendering

    // Context stays current on the main thread until StartRendererThreads() transfers it.
    // This allows fxManager.Initialize() to compile GL shaders on the main thread.
    bIsInitialized.store(true);                                                 // Mark renderer as initialized
    if (threadManager.threadVars.bIsResizing.load())                            // Check if currently resizing
    {
        debug.logLevelMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Rendering Engine Initialised and Activated."); // Log successful initialization
    }
    else
    {
        // We are resizing the window, so restart the loading sequence.
        threadManager.ResumeThread(THREAD_LOADER);                              // Resume loader thread if not resizing
    }

    threadManager.threadVars.bIsResizing.store(false);                          // Clear resizing flag

    #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Initialization completed successfully"); // Log successful completion
    #endif
}

bool OpenGLRenderer::StartRendererThreads()
{
    bool result = true;                                                         // Initialize success flag
    try
    {
        // Initialise and Start the Loader Thread
        threadManager.SetThread(THREAD_LOADER, [this]() { LoaderTaskThread(); }, true); // Set loader thread with lambda function
        threadManager.StartThread(THREAD_LOADER);                              // Start the loader thread

        // Initialize & start the renderer thread
        #ifdef RENDERER_IS_THREAD
            // Transfer the GL context from the main thread to the render thread.
            // (fxManager.Initialize() already compiled its shaders on the main thread.)
            ReleasePlatformContext();

            threadManager.SetThread(THREAD_RENDERER, [this]() { RenderFrame(); }, true); // Set renderer thread with lambda function
            threadManager.StartThread(THREAD_RENDERER);                            // Start the renderer thread
        #endif

        #if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"OpenGLRenderer: Renderer threads started successfully"); // Log successful thread startup
        #endif
    }
    catch (const std::exception& e)                                             // Catch any exceptions during thread creation
    {
        result = false;
        debug.logDiagMessage(LogLevel::LOG_TERMINATION, L"OpenGLRenderer: Exception in StartRendererThreads: %s",
            std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
    }

    return result;                                                              // Return success/failure status
}

bool OpenGLRenderer::Resize(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0) return false;
    m_renderTargetWidth  = static_cast<int>(width);
    m_renderTargetHeight = static_cast<int>(height);
    iOrigWidth           = static_cast<int>(width);
    iOrigHeight          = static_cast<int>(height);
    // glViewport is called every frame at the top of RenderFrame() using m_renderTargetWidth/Height.
    return true;
}

void OpenGLRenderer::WaitForGPUToFinish()
{
    std::lock_guard<std::mutex> lock(s_renderMutex);
    glFinish();
}

void OpenGLRenderer::WaitToFinishThenPauseThread()
{
    WaitForGPUToFinish();
    threadManager.PauseThread(THREAD_RENDERER);
}

void OpenGLRenderer::Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color)
{
    if (m_renderTargetHeight == 0) return;
    // Render as a small filled rectangle — glBegin/glEnd/glVertex are removed in core 3.3
    int sz = static_cast<int>(std::max(pixelSize, 1.0f));
    MyColor c(
        static_cast<uint8_t>(std::clamp(color.x, 0.0f, 1.0f) * 255.0f),
        static_cast<uint8_t>(std::clamp(color.y, 0.0f, 1.0f) * 255.0f),
        static_cast<uint8_t>(std::clamp(color.z, 0.0f, 1.0f) * 255.0f),
        static_cast<uint8_t>(std::clamp(color.w, 0.0f, 1.0f) * 255.0f));
    Render2DQuad(0, x, y, sz, sz, 0, 0, 0, 0, c, false);
}

// ─────────────────────────────────────────────────────────────────────────────
// GLSL source strings
// ─────────────────────────────────────────────────────────────────────────────
static const char* k_2dVertGLSL = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
out vec2 vUV;
uniform mat4 uOrtho;
void main() {
    gl_Position = uOrtho * vec4(aPos, 0.0, 1.0);
    vUV = aUV;
}
)";

static const char* k_2dFragGLSL = R"(
#version 330 core
in vec2 vUV;
out vec4 fragColor;
uniform sampler2D uTex;
uniform vec4 uColor;
uniform bool uUseTex;
void main() {
    if (uUseTex)
        fragColor = texture(uTex, vUV) * uColor;
    else
        fragColor = uColor;
}
)";

// ---------------------------------------------------------------------------
// BATCHED 2D shader (see "Batched 2D stream" in OpenGLRenderer.h).  The colour travels PER VERTEX (normalised RGBA bytes), so a run of
// differently coloured shapes is still ONE draw; textured runs multiply the texel by that colour exactly as k_2dFragGLSL multiplies by uColor.
// ---------------------------------------------------------------------------
static const char* k_b2dVertGLSL = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
out vec2 vUV;
out vec4 vColor;
uniform mat4 uOrtho;
void main() {
    gl_Position = uOrtho * vec4(aPos, 0.0, 1.0);
    vUV = aUV;
    vColor = aColor;
}
)";

static const char* k_b2dFragGLSL = R"(
#version 330 core
in vec2 vUV;
in vec4 vColor;
out vec4 fragColor;
uniform sampler2D uTex;
uniform bool uUseTex;
void main() {
    fragColor = uUseTex ? texture(uTex, vUV) * vColor : vColor;
}
)";

namespace
{
    // Unit circle in 64 steps (cos, sin), built ONCE from the MathPrecalculation trig tables; entry 64 repeats entry 0 so a ring closes without a modulo.
    // Circles step through it 1, 2 or 4 entries at a time (64 / 32 / 16 segments by size), so no circle ever calls sin / cos.
    struct UnitCircle64
    {
        float c[65], s[65];
        UnitCircle64()
        {
            constexpr float kStep = 6.28318530718f / 64.0f;
            for (int i = 0; i < 64; ++i) { const float a = static_cast<float>(i) * kStep; c[i] = FAST_COS(a); s[i] = FAST_SIN(a); }
            c[64] = c[0]; s[64] = s[0];
        }
    };
    const UnitCircle64& Circle64() { static const UnitCircle64 table; return table; }
    constexpr float kInv255 = 1.0f / 255.0f;                                   // colour bytes -> 0..1 by one multiply instead of a divide
}

// ---------------------------------------------------------------------------
// 3-D vertex shader — left-handed world space, tangent-space normal mapping.
// Attributes match Models.h Vertex layout exactly:
//   loc 0 = position (vec3)
//   loc 1 = normal   (vec3)
//   loc 2 = texCoord (vec2)
//   loc 3 = tangent  (vec3)
// ---------------------------------------------------------------------------
static const char* k_3dVertGLSL = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec3 aTangent;

out vec3 vFragPos;
out vec2 vUV;
out mat3 vTBN;        // tangent-space basis for normal mapping
out vec3 vNormal;     // world-space normal (fallback when no normal map)

uniform mat4 uModel;
uniform mat4 uView;
uniform mat4 uProjection;

void main() {
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    gl_Position   = uProjection * uView * worldPos;
    vFragPos      = worldPos.xyz;
    vUV           = aUV;

    mat3 normalMatrix = mat3(transpose(inverse(uModel)));
    vec3 N = normalize(normalMatrix * aNormal);
    vec3 T = normalize(normalMatrix * aTangent);
    T = normalize(T - dot(T, N) * N);       // Gram-Schmidt re-orthogonalise
    vec3 B = cross(T, N);                  // LH after GLTF Z-flip: swap operands vs RH
    vTBN    = mat3(T, B, N);
    vNormal = N;
}
)";

// ---------------------------------------------------------------------------
// 3-D fragment shader — Blinn-Phong + PBR approximation, up to 8 lights.
// Supports directional (type=0), point (type=1), spot (type=2).
// ---------------------------------------------------------------------------
static const char* k_3dFragGLSL = R"(
#version 330 core

in vec3 vFragPos;
in vec2 vUV;
in mat3 vTBN;
in vec3 vNormal;

out vec4 fragColor;

struct LightData {
    vec3  position;
    vec3  direction;
    vec3  color;
    vec3  ambient;
    float intensity;
    float range;
    float innerCone;
    float outerCone;
    int   type;    // 0=directional, 1=point, 2=spot
    int   active;
};

uniform LightData uLights[8];
uniform int       uLightCount;

// Legacy single-light fallback uniforms (populated by RenderGamePlay)
uniform vec3  uLightDir;
uniform vec3  uLightColor;
uniform vec3  uAmbient;

uniform vec3  uViewPos;
uniform float uAlpha;

// Material
uniform sampler2D uDiffuse;
uniform sampler2D uNormalMap;
uniform float     uMetallic;
uniform float     uRoughness;
uniform float     uNormalScale;
uniform vec3      uKd;
uniform vec3      uKa;
uniform vec3      uKs;
uniform float     uNs;
uniform vec3      uEmissiveFactor;
uniform float     uEmissiveStrength;

// Texture presence flags
uniform bool uHasNormalMap;
uniform bool uHasDiffuse;

// Optional PBR texture maps
uniform sampler2D uGlossMap;
uniform sampler2D uEmissiveMap;
uniform bool      uHasGlossMap;
uniform bool      uHasEmissiveMap;

// Scene reflections (see Lights.h): sky probe cube + planar mirror renders.
uniform samplerCube    uSceneProbe;       // unit 10
uniform sampler2DArray uPlanarMap;        // unit 11
uniform vec3  uReflParams;                // x = probe scale (0 = off), y = max mip, z = blur
uniform vec4  uPlanarParams;              // x = planar scale (0 = off), y = distortion, zw = 1/screen size
uniform float uPlanarStrength;            // per-model mix, 0 = not a reflector
uniform float uPlanarIndex;               // array layer of this reflector's plane
uniform vec4  uPlanarPlanes[4];           // xyz = plane normal, w = d

void main() {
    // Diffuse texture
    vec4 albedo = uHasDiffuse
        ? texture(uDiffuse, vUV)
        : vec4(max(uKd, vec3(0.01)), 1.0);

    if (albedo.a < 0.01) discard;

    // Normal
    vec3 N;
    if (uHasNormalMap) {
        vec3 nm = texture(uNormalMap, vUV).rgb * 2.0 - 1.0;
        nm.y    = -nm.y;                   // DX/Blender G-channel flip to match LH DX11 convention
        nm.xy   *= uNormalScale;
        N = normalize(vTBN * nm);
    } else {
        N = normalize(vNormal);
    }

    vec3 V   = normalize(uViewPos - vFragPos);
    vec3 col = vec3(0.0);

    // Gloss map: derive effective roughness from 1 - gloss.r; overrides uRoughness.
    float effectiveRoughness = uHasGlossMap ? (1.0 - texture(uGlossMap, vUV).r) : uRoughness;

    if (uLightCount > 0) {
        for (int i = 0; i < uLightCount && i < 8; ++i) {
            if (uLights[i].active == 0) continue;

            vec3 L;
            float attenuation = 1.0;

            if (uLights[i].type == 0) {         // directional
                L = normalize(-uLights[i].direction);
            } else {                             // point or spot
                vec3 diff3 = uLights[i].position - vFragPos;
                float dist = length(diff3);
                L = normalize(diff3);
                if (uLights[i].range > 0.0) {
                    float t = clamp(1.0 - (dist / uLights[i].range), 0.0, 1.0);
                    attenuation = t * t;
                }
                if (uLights[i].type == 2) {     // spot cone
                    float cosAngle = dot(L, normalize(-uLights[i].direction));
                    float inner    = cos(radians(uLights[i].innerCone));
                    float outer    = cos(radians(uLights[i].outerCone));
                    attenuation   *= clamp((cosAngle - outer) / (inner - outer + 0.0001), 0.0, 1.0);
                }
            }

            float diff  = max(dot(N, L), 0.0);
            vec3  H     = normalize(L + V);
            float spec  = (diff > 0.0) ? pow(max(dot(N, H), 0.0), max(uNs, 1.0)) : 0.0;
            float metallicSpec = mix(0.04, 1.0, uMetallic);
            float roughFactor  = max(1.0 - effectiveRoughness, 0.0);

            vec3 ambientCont = uLights[i].ambient * albedo.rgb * uKa;
            vec3 diffCont    = diff * uLights[i].color * uLights[i].intensity * albedo.rgb * uKd;
            vec3 specCont    = spec * uLights[i].color * uLights[i].intensity * uKs
                               * metallicSpec * roughFactor;

            col += (ambientCont + (diffCont + specCont) * attenuation);
        }
    } else {
        // Legacy single-light fallback
        vec3 L     = normalize(-uLightDir);
        float diff = max(dot(N, L), 0.0);
        col = (uAmbient + diff * uLightColor) * albedo.rgb;
    }

    // Emissive: sample emissive texture when present, else use material factor.
    if (uHasEmissiveMap)
        col += texture(uEmissiveMap, vUV).rgb * uEmissiveStrength;
    else
        col += uEmissiveFactor * uEmissiveStrength;

    // Sky probe reflection (same model as ModelPixel.glsl: roughness picks the mip, roughness-aware Fresnel).
    if (uReflParams.x > 0.0) {
        vec3  R     = reflect(-V, N);
        float mip   = clamp(effectiveRoughness * uReflParams.y + uReflParams.z, 0.0, uReflParams.y);
        vec3  probe = textureLod(uSceneProbe, R, mip).rgb;
        float NoV   = clamp(dot(N, V), 0.0, 1.0);
        float gloss = 1.0 - effectiveRoughness;
        vec3  F0    = mix(vec3(0.04), albedo.rgb, uMetallic);
        vec3  Fr    = F0 + (max(vec3(gloss), F0) - F0) * pow(1.0 - NoV, 5.0);
        col += probe * Fr * uReflParams.x;
    }

    // Planar reflection (reflector surfaces only; mirrored u, see ModelPixel.glsl).
    if (uPlanarStrength > 0.0 && uPlanarParams.x > 0.0) {
        int  slice   = clamp(int(uPlanarIndex + 0.5), 0, 3);
        vec3 pn      = uPlanarPlanes[slice].xyz;
        vec2 puv     = gl_FragCoord.xy * uPlanarParams.zw;
        puv.x        = 1.0 - puv.x;
        vec3 pt1     = normalize(cross(pn, (abs(pn.y) < 0.99) ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
        vec3 pt2     = cross(pn, pt1);
        vec3 pdelta  = N - normalize(vNormal);
        puv         += vec2(dot(pdelta, pt1), dot(pdelta, pt2)) * (uPlanarParams.y * 0.25);
        puv          = clamp(puv, 0.0, 1.0);
        vec3  pcol   = textureLod(uPlanarMap, vec3(puv, float(slice)), 0.0).rgb;
        float pNoV   = clamp(dot(N, V), 0.0, 1.0);
        float pw     = clamp(uPlanarStrength * uPlanarParams.x * (1.0 - effectiveRoughness)
                             * (0.4 + 0.6 * pow(1.0 - pNoV, 2.0)), 0.0, 1.0);
        col = mix(col, pcol, pw);
    }

    fragColor = vec4(col, albedo.a * uAlpha);
}
)";

// ─────────────────────────────────────────────────────────────────────────────
// Private helpers
// ─────────────────────────────────────────────────────────────────────────────
GLuint OpenGLRenderer::CompileShader(const std::string& source, GLenum type)
{
    GLuint id = glCreateShader(type);
    const char* src = source.c_str();
    glShaderSource(id, 1, &src, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[512]; glGetShaderInfoLog(id, 512, nullptr, buf);
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[OpenGLRenderer] Shader compile error: " +
            std::wstring(buf, buf + strlen(buf)));
        glDeleteShader(id);
        return 0;
    }
    return id;
}

GLuint OpenGLRenderer::CreateShaderProgram(const std::string& vsrc, const std::string& fsrc)
{
    GLuint vs = CompileShader(vsrc, GL_VERTEX_SHADER);
    GLuint fs = CompileShader(fsrc, GL_FRAGMENT_SHADER);
    if (!vs || !fs) { glDeleteShader(vs); glDeleteShader(fs); return 0; }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs); glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDetachShader(prog, vs); glDetachShader(prog, fs);
    glDeleteShader(vs); glDeleteShader(fs);

    GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[512]; glGetProgramInfoLog(prog, 512, nullptr, buf);
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[OpenGLRenderer] Shader link error: " +
            std::wstring(buf, buf + strlen(buf)));
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

bool OpenGLRenderer::CheckOpenGLError(const std::string& op)
{
    GLenum err = glGetError();
    if (err == GL_NO_ERROR) return true;
    debug.logLevelMessage(LogLevel::LOG_ERROR,
        L"[OpenGLRenderer] GL error 0x" + std::to_wstring(err) +
        L" in: " + std::wstring(op.begin(), op.end()));
    return false;
}

inline void OpenGLRenderer::ThrowError(const std::string& msg)
{
    debug.logLevelMessage(LogLevel::LOG_CRITICAL,
        L"[OpenGLRenderer] " + std::wstring(msg.begin(), msg.end()));
    throw std::runtime_error(msg);
}

Vector4 OpenGLRenderer::ConvertColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return Vector4(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
}

// FindMultisamplePixelFormat — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// CreateOpenGLContext — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// InitializeOpenGLExtensions — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// SetupPlatformSpecificContext — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// CleanupPlatformSpecificContext — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// ─────────────────────────────────────────────────────────────────────────────
// CreateFramebufferObjects / SetupViewport / SetupRenderStates / LoadShaders
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::CreateFramebufferObjects()
{
    // Default framebuffer is used for the back buffer.
    // An offscreen FBO is optionally created here for post-processing.
    m_framebufferID  = 0;   // 0 = default back buffer
    m_colorTextureID = 0;
    m_depthTextureID = 0;

    // Create the global VAO used for legacy GL_POINTS draw calls
    if (!m_vertexArrayID) glGenVertexArrays(1, &m_vertexArrayID);
}

void OpenGLRenderer::SetupViewport()
{
    glViewport(0, 0, m_renderTargetWidth, m_renderTargetHeight);
    CheckOpenGLError("SetupViewport");
}

void OpenGLRenderer::SetupRenderStates()
{
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // Anti-aliasing group from the Video settings: line smoothing follows the master switch,
    // multisample rasterization additionally needs MSAA (only effective on a multisampled pixel format).
    // Factored into platform helpers: GL_LINE_SMOOTH / GL_MULTISAMPLE do not exist in OpenGL ES
    // (Android: line smoothing is a no-op, MSAA is an EGL config property).
    SetPlatformLineSmoothing(config.myConfig.antiAliasingEnabled);
    SetPlatformMultisampling(config.myConfig.antiAliasingEnabled && config.myConfig.msaaEnabled);

    // Report what the default framebuffer really got (the pixel format is fixed at window creation)
    {
        GLint sampleBuffers = 0, samples = 0;
        glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
        glGetIntegerv(GL_SAMPLES, &samples);
        m_msaaSampleCount = (sampleBuffers > 0 && samples > 1) ? samples : 1;
        debug.logDebugMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Default framebuffer: %d sample(s)", m_msaaSampleCount);
    }
    CheckOpenGLError("SetupRenderStates");
}

void OpenGLRenderer::LoadShaders()
{
    // 2D shader
    GLuint prog2D = CreateShaderProgram(k_2dVertGLSL, k_2dFragGLSL);
    if (prog2D) {
        m_2dShaderProgram.programID = prog2D;
        m_2dShaderProgram.isLinked  = true;
        m_uniforms2D.uOrtho  = glGetUniformLocation(prog2D, "uOrtho");
        m_uniforms2D.uColor  = glGetUniformLocation(prog2D, "uColor");
        m_uniforms2D.uUseTex = glGetUniformLocation(prog2D, "uUseTex");
        m_uniforms2D.uTex    = glGetUniformLocation(prog2D, "uTex");
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] 2D shader program linked");
    }

    // 3D shader — load from Assets/Shaders/ModelVertex.glsl + ModelPixel.glsl.
    // These are the UBO-based shaders that match the ConstantBuffer/MaterialBuffer/
    // GlobalLightBuffer UBO uploads in RenderGamePlay().  The embedded k_3dVertGLSL /
    // k_3dFragGLSL strings use standalone uniforms and are kept only as a last-resort
    // compile-time fallback in case the asset files are absent.
    GLuint prog3D = 0;
    {
        auto loadText = [](const std::filesystem::path& p) -> std::string {
            std::ifstream f(p);
            return f.is_open()
                ? std::string(std::istreambuf_iterator<char>(f),
                              std::istreambuf_iterator<char>())
                : std::string{};
        };
        std::string vertSrc = loadText(ShadersDir / L"ModelVertex.glsl");
        std::string fragSrc = loadText(ShadersDir / L"ModelPixel.glsl");
        if (vertSrc.empty() || fragSrc.empty())
        {
            // Fall back to embedded strings (standalone-uniform path — matrices will be zero).
            debug.logLevelMessage(LogLevel::LOG_ERROR,
                L"[OpenGLRenderer] ModelVertex.glsl / ModelPixel.glsl not found — using embedded fallback (models may not render correctly)");
            vertSrc = k_3dVertGLSL;
            fragSrc = k_3dFragGLSL;
        }
        else
        {
            debug.logLevelMessage(LogLevel::LOG_INFO,
                L"[OpenGLRenderer] Loaded 3D shaders from Assets/Shaders/");
        }
        GLint blockBytes = 16384;
        glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &blockBytes);
        LightsManager::SetUniformBlockLimit(static_cast<uint64_t>(blockBytes));
        LightsManager::ApplyDeviceLightLimit(fragSrc);                     // no-op on the embedded fallback
        prog3D = CreateShaderProgram(vertSrc, fragSrc);
    }
    if (prog3D) {
        m_3dShaderProgram.programID = prog3D;
        m_3dShaderProgram.isLinked  = true;
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] 3D shader program linked");

        // Explicitly bind UBO blocks to their GLSL layout(binding=N) points.
        // Belt-and-suspenders alongside the extension directive in the shader:
        // glUniformBlockBinding is required on GL 3.3 drivers where
        // GL_ARB_shading_language_420pack is absent or doesn't enable layout(binding=N).
        // For the embedded fallback shaders (no UBO blocks) these calls are harmless
        // because glGetUniformBlockIndex returns GL_INVALID_INDEX and the binding is skipped.
        {
            auto bindBlock = [prog3D](const char* name, GLuint point) {
                GLuint idx = glGetUniformBlockIndex(prog3D, name);                  // GL_INVALID_INDEX if not present
                if (idx != GL_INVALID_INDEX) glUniformBlockBinding(prog3D, idx, point);
            };
            bindBlock("ConstantBuffer",    (GLuint)GLSL_BINDING_CONSTANT_BUFFER);  // binding 0
            bindBlock("LightBuffer",       (GLuint)GLSL_BINDING_LIGHT_BUFFER);     // binding 1
            bindBlock("DebugBuffer",       (GLuint)GLSL_BINDING_DEBUG_BUFFER);     // binding 2
            bindBlock("GlobalLightBuffer", (GLuint)GLSL_BINDING_GLOBAL_LIGHT);     // binding 3
            bindBlock("MaterialBuffer",    (GLuint)GLSL_BINDING_MATERIAL);         // binding 4
            bindBlock("EnvBuffer",         (GLuint)GLSL_BINDING_ENV_BUFFER);       // binding 5
            bindBlock("ShadowBuffer",      (GLuint)GLSL_BINDING_SHADOW_BUFFER);    // binding 6
        }

        // Bind sampler uniforms to fixed texture units (one-time setup after linking).
        // For the UBO-based asset shaders these names match the sampler2D/samplerCube
        // declarations; for the embedded fallback shaders the names differ ("uDiffuse"
        // vs "diffuseTexture") so these calls return -1 and are silently skipped.
        glUseProgram(prog3D);
        {
            auto setUnit = [prog3D](const char* name, int unit) {
                GLint loc = glGetUniformLocation(prog3D, name);
                if (loc >= 0) glUniform1i(loc, unit);
            };
            // Asset-shader sampler names (ModelVertex/ModelPixel.glsl)
            setUnit("diffuseTexture", TEXTURE_UNIT_DIFFUSE);       // t0
            setUnit("normalMap",      TEXTURE_UNIT_NORMAL);         // t1
            setUnit("metallicMap",    TEXTURE_UNIT_METALLIC);       // t2
            setUnit("roughnessMap",   TEXTURE_UNIT_ROUGHNESS);      // t3
            setUnit("aoMap",          TEXTURE_UNIT_AO);             // t4
            setUnit("environmentMap", TEXTURE_UNIT_ENVIRONMENT);    // t5
            setUnit("glossMap",       TEXTURE_UNIT_GLOSS);          // t6
            setUnit("emissiveMap",    TEXTURE_UNIT_EMISSIVE);       // t7
            setUnit("shadowMap",      TEXTURE_UNIT_SHADOW);         // t8  directional (sampler2DShadow)
            setUnit("localShadowMaps",TEXTURE_UNIT_LOCAL_SHADOW);   // t9  spot/point  (sampler2DArrayShadow)
            setUnit("sceneProbe",     TEXTURE_UNIT_SCENE_PROBE);    // t10 scene reflection probe (samplerCube)
            setUnit("planarMap",      TEXTURE_UNIT_PLANAR);         // t11 planar mirror render (sampler2D)
            // Embedded-fallback sampler names (k_3dFragGLSL)
            setUnit("uDiffuse",    TEXTURE_UNIT_DIFFUSE);           // same unit 0
            setUnit("uNormalMap",  TEXTURE_UNIT_NORMAL);            // same unit 1
            setUnit("uGlossMap",   TEXTURE_UNIT_GLOSS);             // unit 6
            setUnit("uEmissiveMap",TEXTURE_UNIT_EMISSIVE);          // unit 7
            setUnit("uSceneProbe", TEXTURE_UNIT_SCENE_PROBE);       // unit 10
            setUnit("uPlanarMap",  TEXTURE_UNIT_PLANAR);            // unit 11
        }
        glUseProgram(0);

        // Populate individual uniform locations — works for both shader variants.
        // For the UBO-based asset shaders (ModelVertex/ModelPixel.glsl) all of these
        // return -1 (no individual matrix/material uniforms exist in those shaders).
        // For the embedded fallback (k_3dVertGLSL / k_3dFragGLSL) the locations are
        // valid and UploadModelUniformsCached will upload the data via glUniform*.
        m_uniforms3D.uModel          = glGetUniformLocation(prog3D, "uModel");
        m_uniforms3D.uView           = glGetUniformLocation(prog3D, "uView");
        m_uniforms3D.uProjection     = glGetUniformLocation(prog3D, "uProjection");
        m_uniforms3D.uViewPos        = glGetUniformLocation(prog3D, "uViewPos");
        m_uniforms3D.uAlpha          = glGetUniformLocation(prog3D, "uAlpha");
        m_uniforms3D.uLightCount     = glGetUniformLocation(prog3D, "uLightCount");
        m_uniforms3D.uDiffuse        = glGetUniformLocation(prog3D, "uDiffuse");
        m_uniforms3D.uNormalMap      = glGetUniformLocation(prog3D, "uNormalMap");
        m_uniforms3D.uHasDiffuse     = glGetUniformLocation(prog3D, "uHasDiffuse");
        m_uniforms3D.uHasNormalMap   = glGetUniformLocation(prog3D, "uHasNormalMap");
        m_uniforms3D.uGlossMap       = glGetUniformLocation(prog3D, "uGlossMap");
        m_uniforms3D.uEmissiveMap    = glGetUniformLocation(prog3D, "uEmissiveMap");
        m_uniforms3D.uHasGlossMap    = glGetUniformLocation(prog3D, "uHasGlossMap");
        m_uniforms3D.uHasEmissiveMap = glGetUniformLocation(prog3D, "uHasEmissiveMap");
        m_uniforms3D.uMetallic       = glGetUniformLocation(prog3D, "uMetallic");
        m_uniforms3D.uRoughness      = glGetUniformLocation(prog3D, "uRoughness");
        m_uniforms3D.uNormalScale    = glGetUniformLocation(prog3D, "uNormalScale");
        m_uniforms3D.uKd             = glGetUniformLocation(prog3D, "uKd");
        m_uniforms3D.uKa             = glGetUniformLocation(prog3D, "uKa");
        m_uniforms3D.uKs             = glGetUniformLocation(prog3D, "uKs");
        m_uniforms3D.uNs             = glGetUniformLocation(prog3D, "uNs");
        m_uniforms3D.uEmissiveFactor = glGetUniformLocation(prog3D, "uEmissiveFactor");
        m_uniforms3D.uEmissiveStr    = glGetUniformLocation(prog3D, "uEmissiveStrength");
        m_uniforms3D.uReflParams     = glGetUniformLocation(prog3D, "uReflParams");
        m_uniforms3D.uPlanarParams   = glGetUniformLocation(prog3D, "uPlanarParams");
        m_uniforms3D.uPlanarStrength = glGetUniformLocation(prog3D, "uPlanarStrength");
        m_uniforms3D.uPlanarIndex    = glGetUniformLocation(prog3D, "uPlanarIndex");
        m_uniforms3D.uPlanarPlanes   = glGetUniformLocation(prog3D, "uPlanarPlanes[0]");
        m_uniforms3D.uLightDir       = glGetUniformLocation(prog3D, "uLightDir");
        m_uniforms3D.uLightColor     = glGetUniformLocation(prog3D, "uLightColor");
        m_uniforms3D.uAmbient        = glGetUniformLocation(prog3D, "uAmbient");
        for (int li = 0; li < 8; ++li) {
            auto& ll = m_uniforms3D.lights[li];
            std::string base = "uLights[" + std::to_string(li) + "].";
            auto g = [&](const char* s) { return glGetUniformLocation(prog3D, (base + s).c_str()); };
            ll.position  = g("position");
            ll.direction = g("direction");
            ll.color     = g("color");
            ll.ambient   = g("ambient");
            ll.intensity = g("intensity");
            ll.range     = g("range");
            ll.innerCone = g("innerCone");
            ll.outerCone = g("outerCone");
            ll.type      = g("type");
            ll.active    = g("active");
        }

        // Mark uniforms as populated — both UBO path and embedded-fallback path are ready.
        m_uniforms3D.populated = true;
    }

    // Shadow maps + depth-only program (non-fatal: shadows stay off if this fails).
    if (!CreateShadowResourcesGL())
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[OpenGLRenderer] Shadow resources unavailable - rendering without shadows.");

    // 2D quad VAO/VBO (6 vertices of float2+float2 = 4 floats each)
    glGenVertexArrays(1, &m_2dVAO);
    glGenBuffers(1, &m_2dVBO);
    glBindVertexArray(m_2dVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_2dVBO);
    glBufferData(GL_ARRAY_BUFFER, 32 * 4 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);                  // room for a 32-vertex polygon fan (DrawFilledPolygon); the quads use the first 6 vertices
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    m_2dOrthoUploaded = 0;                                                      // the 2D program has never received the ortho matrix

    // The batched 2D stream (every 2D primitive in a few draws).  Failure is non-fatal: the immediate one-call paths stay in use.
    if (!CreateBatch2DResources())
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[OpenGLRenderer] Batched 2D shader unavailable - 2D drawing uses the immediate (one draw per shape) path.");
    CheckOpenGLError("LoadShaders");
}

void OpenGLRenderer::UpdateUniformBuffers()
{
    // UBOs are updated per-draw in RenderGamePlay / RenderFrame
}

// ─────────────────────────────────────────────────────────────────────────────
// Render2DQuad — internal helper used by Blit2D* / DrawTexture / DrawRectangle
//
// WINDING NOTE: The Y-flip in the ortho matrix (−2/H) maps screen Y=0 (top)
// to NDC Y=+1, making screen-space vertices appear CLOCKWISE in window coords.
// OpenGL's default front-face is GL_CCW, so without glDisable(GL_CULL_FACE)
// every 2D quad is classified as a back face and culled → completely black screen.
// We disable culling here and restore it after — 3D RenderGamePlay re-enables it.
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::Render2DQuad(GLuint textureID, int x, int y, int w, int h,
                                   int srcX, int srcY, int srcW, int srcH,
                                   const MyColor& tint, bool wrap, int texW, int texH)
{
    if (w <= 0 || h <= 0) return;

    // UV coords — GDI+ stores images top-row-first, which GL places at t=0 (bottom).
    // The Y-flip in the ortho matrix means screen-top samples t=0 (= image top row).
    // So (u0,v0)=(0,0) at screen TL correctly maps to the image's top-left pixel.
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    if (textureID && (srcW > 0 || srcH > 0)) {
        // A sub-rect needs the texture's real size.  Callers that own the texture (the Blit2D* family, the text paths) pass it in texW / texH, so the
        // driver is NOT asked every call (glGetTexLevelParameteriv x 2 plus two binds per quad used to run for every atlas tile and every text line).
        // Only callers that do not know it fall back to the query.  (The query must stay: frame-0 sprite-sheet blits have srcX = 0 but a sheet wider
        // than the frame, so "srcX == 0 means the whole texture" is wrong.)
        GLint tw = texW, th = texH;
        if (tw <= 0 || th <= 0) {
            glBindTexture(GL_TEXTURE_2D, textureID);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH,  &tw);
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        if (tw <= 0) tw = srcW;
        if (th <= 0) th = srcH;
        if (tw > 0 && th > 0) {
            const float iw = 1.0f / static_cast<float>(tw), ih = 1.0f / static_cast<float>(th);      // two divides instead of four
            u0 = static_cast<float>(srcX)        * iw;
            v0 = static_cast<float>(srcY)        * ih;
            u1 = static_cast<float>(srcX + srcW) * iw;
            v1 = static_cast<float>(srcY + srcH) * ih;
        }
    }
    Render2DQuadUV(textureID, x, y, w, h, u0, v0, u1, v1, tint, wrap);
}

// ─────────────────────────────────────────────────────────────────────────────
// Cleanup
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::Cleanup()
{
    if (bHasCleanedUp) return;

    // STOP THE WORKER THREADS FIRST (as the DirectX renderers do): the render and loader threads use the objects released below,
    // so they must be joined before anything is destroyed.  On Linux / Android WinMain has already joined them, and these calls
    // then return at once.
    threadManager.threadVars.bIsShuttingDown.store(true);                       // ends the render loop after its current frame
    try {
        threadManager.StopThread(THREAD_LOADER);
        threadManager.TerminateThread(THREAD_LOADER);
        #ifdef RENDERER_IS_THREAD
            threadManager.StopThread(THREAD_RENDERER);
            threadManager.TerminateThread(THREAD_RENDERER);                     // joins: no frame can be running after this line
        #endif
    }
    catch (const std::exception& e) {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[OpenGLRenderer] Could not stop a worker thread: " +
            std::wstring(e.what(), e.what() + std::strlen(e.what())));
    }


    // Restore screen resolution if we entered exclusive fullscreen.
    RestorePlatformDisplayMode();

    FlushTextCache();

    // Release 2D textures
    for (auto& t : m_2dTextures) {
        if (t.textureID) { glDeleteTextures(1, &t.textureID); t.textureID = 0; t.isLoaded = false; }
    }
    // Release 3D textures
    for (auto& t : m_3dTextures) {
        if (t.textureID) { glDeleteTextures(1, &t.textureID); t.textureID = 0; t.isLoaded = false; }
    }

    ReleaseBatch2DResources();
    if (m_2dVBO)     { glDeleteBuffers(1, &m_2dVBO);             m_2dVBO = 0; }
    if (m_2dVAO)     { glDeleteVertexArrays(1, &m_2dVAO);        m_2dVAO = 0; }
    if (m_vertexArrayID) { glDeleteVertexArrays(1, &m_vertexArrayID); m_vertexArrayID = 0; }

    for (auto& ub : m_uniformBuffers) {
        if (ub.bufferID) { glDeleteBuffers(1, &ub.bufferID); ub.bufferID = 0; ub.isAllocated = false; }
    }

    if (m_2dShaderProgram.programID) {
        glDeleteProgram(m_2dShaderProgram.programID);
        m_2dShaderProgram.programID = 0; m_2dShaderProgram.isLinked = false;
    }
    if (m_3dShaderProgram.programID) {
        glDeleteProgram(m_3dShaderProgram.programID);
        m_3dShaderProgram.programID = 0; m_3dShaderProgram.isLinked = false;
    }

    ReleaseShadowResourcesGL();
    ReleaseReflectionResourcesGL();
    ReleasePlanarResourcesGL();
    ReleaseRenderAngleGL();

    ShutdownPlatformTextBackend();

    CleanupPlatformSpecificContext();
    bHasCleanedUp = true;
    debug.logLevelMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Cleanup complete");
}

// ---------------------------------------------------------------------------------------------------------------
// Shadow mapping resources (see Lights.h for the shared planner / GPU layout)
//   unit 8 : directional depth map    GL_TEXTURE_2D       GL_DEPTH_COMPONENT32F, compare LEQUAL (sampler2DShadow)
//   unit 9 : spot / point depth array GL_TEXTURE_2D_ARRAY GL_DEPTH_COMPONENT32F, compare LEQUAL (sampler2DArrayShadow)
// Border = 1.0 so lookups outside a map read as lit.  Must run on the render (GL context) thread.
// ---------------------------------------------------------------------------------------------------------------
bool OpenGLRenderer::CreateShadowResourcesGL()
{
    ReleaseShadowResourcesGL();

    m_shadowDirSize   = ShadowDirMapSizeFromConfig();
    m_shadowLocalSize = ShadowLocalMapSizeFromConfig();

    const float border[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    // --- Directional depth map ---
    glGenTextures(1, &m_shadowDirTex);
    glBindTexture(GL_TEXTURE_2D, m_shadowDirTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, m_shadowDirSize, m_shadowDirSize, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    SetupPlatformShadowTextureParams(GL_TEXTURE_2D, border);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindTexture(GL_TEXTURE_2D, 0);

    // --- Spot / point depth array ---
    glGenTextures(1, &m_shadowLocalTex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowLocalTex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT32F, m_shadowLocalSize, m_shadowLocalSize,
                 MAX_LOCAL_SHADOW_SLICES, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    SetupPlatformShadowTextureParams(GL_TEXTURE_2D_ARRAY, border);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

    // --- Depth-only FBO (attachment switched per view) ---
    glGenFramebuffers(1, &m_shadowFBO);

    // --- Depth-only program: gl_Position = uWorldLightVP * vec4(pos * uScale, 1) ---
    // uWorldLightVP is uploaded raw (row-major, row-vector); GL reads it column-major,
    // which is the transpose - i.e. the column-vector form used below.
    static const char* kShadowVS =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPosition;\n"
        "uniform mat4 uWorldLightVP;\n"
        "uniform vec3 uScale;\n"
        "void main() { gl_Position = uWorldLightVP * vec4(aPosition * uScale, 1.0); }\n";
    static const char* kShadowFS =
        "#version 330 core\n"
        "void main() { }\n";

    m_shadowProgram = CreateShaderProgram(kShadowVS, kShadowFS);
    if (!m_shadowProgram)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[OpenGLRenderer] Shadow depth program failed to link.");
        ReleaseShadowResourcesGL();
        return false;
    }
    m_shadowLocWorldLVP = glGetUniformLocation(m_shadowProgram, "uWorldLightVP");
    m_shadowLocScale    = glGetUniformLocation(m_shadowProgram, "uScale");

    // Completeness check against the directional map.
    GLint prevFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_shadowDirTex, 0);
    SetPlatformDrawBufferNone();
    glReadBuffer(GL_NONE);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFBO));
    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"[OpenGLRenderer] Shadow FBO incomplete (0x%04X).", static_cast<unsigned>(status));
        ReleaseShadowResourcesGL();
        return false;
    }

    m_shadowResourcesReady = true;
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Shadow resources created (dir %d, local %d x %d slices)",
        m_shadowDirSize, m_shadowLocalSize, MAX_LOCAL_SHADOW_SLICES);
    return true;
}

void OpenGLRenderer::ReleaseShadowResourcesGL()
{
    m_shadowResourcesReady = false;
    if (m_shadowProgram)  { glDeleteProgram(m_shadowProgram);          m_shadowProgram  = 0; }
    if (m_shadowFBO)      { glDeleteFramebuffers(1, &m_shadowFBO);     m_shadowFBO      = 0; }
    if (m_shadowDirTex)   { glDeleteTextures(1, &m_shadowDirTex);      m_shadowDirTex   = 0; }
    if (m_shadowLocalTex) { glDeleteTextures(1, &m_shadowLocalTex);    m_shadowLocalTex = 0; }
    m_shadowLocWorldLVP = -1;
    m_shadowLocScale    = -1;
}

// ---------------------------------------------------------------------------------------------------------------
// Scene reflection probe (see "Scene Reflections" in Lights.h).
// Rebuilds the CPU sky cube when the lighting changed, uploads every face/mip and keeps the cube
// map bound to unit 10 for the frame.  Must run on the render (GL context) thread.
// Failure is non-fatal: the probe stays off and models keep their per-model environment maps.
// ---------------------------------------------------------------------------------------------------------------
void OpenGLRenderer::UpdateReflectionProbeGL(const std::vector<LightStruct>& lights, float deltaTime)
{
    const bool changed = ReflectionProbeUpdate(lights, deltaTime, m_reflProbe);

    if (m_reflProbe.size > 0 && (m_reflTex == 0 || (changed && m_reflUploadedVersion != m_reflProbe.version)))
    {
        const bool create = (m_reflTex == 0);
        if (create)
        {
            glGenTextures(1, &m_reflTex);
            glBindTexture(GL_TEXTURE_CUBE_MAP, m_reflTex);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, m_reflProbe.mipCount - 1);
        }
        else
        {
            glBindTexture(GL_TEXTURE_CUBE_MAP, m_reflTex);
        }

        GLint prevAlign = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevAlign);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);                                  // RGBA8 rows are always 4-byte multiples
        for (int f = 0; f < 6; ++f)
        {
            for (int mip = 0; mip < m_reflProbe.mipCount; ++mip)
            {
                const std::vector<uint8_t>& px = m_reflProbe.data[f][mip];
                if (px.empty()) continue;
                const int ms = ReflectionMipSize(m_reflProbe.size, mip);
                if (create)
                    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, mip, GL_RGBA8, ms, ms, 0,
                                 GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                else
                    glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, mip, 0, 0, ms, ms,
                                    GL_RGBA, GL_UNSIGNED_BYTE, px.data());
            }
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, prevAlign);
        glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

        if (create)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Reflection probe created (%d px, %d mips)",
                m_reflProbe.size, m_reflProbe.mipCount);
        m_reflUploadedVersion = m_reflProbe.version;
    }

    ReflectionFrameSet(m_reflProbe, m_reflTex != 0 && m_reflUploadedVersion != 0);

    // Unit 10 stays bound for every model drawn this frame (the per-model unbind loop only clears 0-7).
    const bool liveReady = g_reflectionCapture.ready && config.myConfig.reflectionLive && m_capTex != 0;
    glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_SCENE_PROBE);
    glBindTexture(GL_TEXTURE_CUBE_MAP, g_reflectionFrame.active ? (liveReady ? m_capTex : m_reflTex) : 0);
    glActiveTexture(GL_TEXTURE0);
}

bool OpenGLRenderer::CreateCaptureResourcesGL()
{
    ReleaseCaptureResourcesGL();
    if (m_reflProbe.size <= 0) return false;

    const int size = m_reflProbe.size;
    glGenTextures(1, &m_capTex);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_capTex);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, m_reflProbe.mipCount - 1);
    for (int f = 0; f < 6; ++f)
        for (int mip = 0; mip < m_reflProbe.mipCount; ++mip)
        {
            const int ms = ReflectionMipSize(size, mip);
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, mip, GL_RGBA8, ms, ms, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

    glGenRenderbuffers(1, &m_capDepthRB);
    glBindRenderbuffer(GL_RENDERBUFFER, m_capDepthRB);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, size, size);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    GLint prevFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFBO);
    glGenFramebuffers(1, &m_capFBO);
    glGenFramebuffers(1, &m_capReadFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, m_capFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X, m_capTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_capDepthRB);
    const GLenum drawBuf = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &drawBuf);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFBO));

    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"[OpenGLRenderer] Live reflection capture FBO incomplete (0x%04X).", static_cast<unsigned>(status));
        ReleaseCaptureResourcesGL();
        m_capFailed = true;
        return false;
    }
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Live reflection capture created (%d px)", size);
    return true;
}

void OpenGLRenderer::ReleaseCaptureResourcesGL()
{
    g_reflectionCapture.ready = false;
    if (m_capFBO)     { glDeleteFramebuffers(1, &m_capFBO);      m_capFBO     = 0; }
    if (m_capReadFBO) { glDeleteFramebuffers(1, &m_capReadFBO);  m_capReadFBO = 0; }
    if (m_capDepthRB) { glDeleteRenderbuffers(1, &m_capDepthRB); m_capDepthRB = 0; }
    if (m_capTex)     { glDeleteTextures(1, &m_capTex);          m_capTex     = 0; }
    m_capFailed = false;
}

void OpenGLRenderer::ReleaseReflectionResourcesGL()
{
    ReleaseCaptureResourcesGL();
    ReflectionCaptureReset();
    g_reflectionFrame.active = false;
    if (m_reflTex) { glDeleteTextures(1, &m_reflTex); m_reflTex = 0; }
    m_reflProbe = ReflectionProbe{};
    m_reflUploadedVersion = 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Planar reflection target (see "Planar Reflections" in Lights.h): RGBA8 colour texture + 24-bit depth
// renderbuffer in one FBO.  Created lazily on the render thread.  Failure is non-fatal: reflectors render
// without the mirror image.
// ---------------------------------------------------------------------------------------------------------------
bool OpenGLRenderer::CreatePlanarResourcesGL()
{
    ReleasePlanarResourcesGL();

    m_planarW = PlanarWidthFromConfig();
    m_planarH = PlanarHeightFromConfig();

    GLint prevFBO = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFBO);

    // One array layer per reflection plane.
    glGenTextures(1, &m_planarTex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, m_planarTex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, m_planarW, m_planarH, MAX_PLANAR_PLANES, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

    glGenRenderbuffers(1, &m_planarDepthRB);
    glBindRenderbuffer(GL_RENDERBUFFER, m_planarDepthRB);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, m_planarW, m_planarH);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &m_planarFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, m_planarFBO);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, m_planarTex, 0, 0);     // layer re-attached per plane
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_planarDepthRB);
    const GLenum drawBuf = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &drawBuf);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFBO));

    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"[OpenGLRenderer] Planar reflection FBO incomplete (0x%04X).", static_cast<unsigned>(status));
        ReleasePlanarResourcesGL();
        m_planarFailed = true;
        return false;
    }
    debug.logDebugMessage(LogLevel::LOG_INFO, L"[OpenGLRenderer] Planar reflection target created (%d x %d x %d planes)",
        m_planarW, m_planarH, MAX_PLANAR_PLANES);
    return true;
}

void OpenGLRenderer::ReleasePlanarResourcesGL()
{
    g_planarFrame.active   = false;
    g_planarFrame.hasImage = false;
    if (m_planarFBO)     { glDeleteFramebuffers(1, &m_planarFBO);     m_planarFBO     = 0; }
    if (m_planarDepthRB) { glDeleteRenderbuffers(1, &m_planarDepthRB); m_planarDepthRB = 0; }
    if (m_planarTex)     { glDeleteTextures(1, &m_planarTex);          m_planarTex     = 0; }
    m_planarFailed = false;
}

void OpenGLRenderer::CleanupTextures()
{
    for (auto& t : m_2dTextures) {
        if (t.textureID) { glDeleteTextures(1, &t.textureID); t.textureID = 0; t.isLoaded = false; }
    }
    for (auto& t : m_3dTextures) {
        if (t.textureID) { glDeleteTextures(1, &t.textureID); t.textureID = 0; t.isLoaded = false; }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Texture loading — OpenGL API storage
//
// 2D (UI) textures:   GL_CLAMP_TO_EDGE wrap, GL_LINEAR[_MIPMAP_LINEAR] filter.
// 3D (scene) textures: GL_REPEAT wrap, anisotropic filtering when supported.
//
// Windows:     decoded via GDI+ (supports PNG, JPG, BMP, GIF, TIFF).
// Other platforms: decoded via stb_image through OpenGLModelUtils.
// ─────────────────────────────────────────────────────────────────────────────
bool OpenGLRenderer::LoadTexture(int textureId, const std::wstring& filename, bool is2D)
{
    LoadTrack::Note(is2D ? LoadTrack::kImage2D : LoadTrack::kTexture3D, filename);   // loading-screen registry
    // Bounds check before any array access
    if (is2D  && (textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS))    return false;
    if (!is2D && (textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS_3D)) return false;

    auto& slot = is2D ? m_2dTextures[textureId] : m_3dTextures[textureId];

    // Release any previously loaded texture in this slot
    if (slot.isLoaded) { UnloadTexture(textureId, is2D); }

    return LoadTextureFromFilePlatform(filename, is2D, slot);
}

bool OpenGLRenderer::LoadAllKnownTextures()
{
    int loadedCount = 0;
    int failedCount = 0;

    for (int i = 0; i < MAX_TEXTURE_BUFFERS; ++i) {
        if (texFilename[i].empty()) continue;

        const std::wstring& name = texFilename[i];
        auto path = (AssetsDir / name).wstring();

        if (LoadTexture(i, path, true)) {
            ++loadedCount;
        } else {
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[OpenGLRenderer] LoadAllKnownTextures: slot " + std::to_wstring(i) +
                L" failed (" + name + L") — rendering may be incomplete");
            ++failedCount;
        }
    }

    debug.logLevelMessage(LogLevel::LOG_INFO,
        L"[OpenGLRenderer] LoadAllKnownTextures: " + std::to_wstring(loadedCount) +
        L" loaded, " + std::to_wstring(failedCount) + L" failed (total slots: " +
        std::to_wstring(MAX_TEXTURE_BUFFERS) + L")");

    return (failedCount == 0);
}

void OpenGLRenderer::UnloadTexture(int textureId, bool is2D)
{
    auto& slot = is2D ? m_2dTextures[textureId] : m_3dTextures[textureId];
    if (slot.isLoaded && slot.textureID) {
        glDeleteTextures(1, &slot.textureID);
        slot.textureID = 0;
        slot.isLoaded  = false;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 2D blit queue
// ─────────────────────────────────────────────────────────────────────────────
bool OpenGLRenderer::Place2DBlitObjectToQueue(BlitObj2DIndexType iIndex, BlitPhaseLevel BlitPhaseLvl,
    BlitObj2DType objType, BlitObj2DDetails objDetails, CanBlitType BlitType)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_2D_IMG_QUEUE_OBJS) return false;
    My2DBlitQueue[idx].BlitPhase      = BlitPhaseLvl;
    My2DBlitQueue[idx].BlitObjType   = objType;
    My2DBlitQueue[idx].BlitObjDetails = objDetails;
    My2DBlitQueue[idx].BlitType      = BlitType;
    My2DBlitQueue[idx].bInUse        = true;
    return true;
}

void OpenGLRenderer::Clear2DBlitQueue()
{
    SecureZeroMemory(&My2DBlitQueue, sizeof(My2DBlitQueue));
}

void OpenGLRenderer::Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;
    Render2DQuad(tex.textureID, iX, iY, tex.width, tex.height,
                 0, 0, tex.width, tex.height, MyColor(255,255,255,255), false, tex.width, tex.height);
}

void OpenGLRenderer::Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iW, int iH)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;
    Render2DQuad(tex.textureID, iX, iY, iW, iH,
                 0, 0, tex.width, tex.height, MyColor(255,255,255,255), false, tex.width, tex.height);
}

// Blits one tile out of a tileset atlas image, selected by tileIndex (0-based, row-major).
// Tiles-per-row is derived from the loaded atlas texture width / iTileSizeX.
void OpenGLRenderer::Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    if (iTileIndex < 0 || iTileSizeX <= 0 || iTileSizeY <= 0) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;

    int tilesPerRow = tex.width  / iTileSizeX;
    int tilesPerCol = tex.height / iTileSizeY;
    if (tilesPerRow <= 0 || tilesPerCol <= 0) return;

    int tileCol = iTileIndex % tilesPerRow;
    int tileRow = iTileIndex / tilesPerRow;
    if (tileRow >= tilesPerCol) return;                                       // Out-of-range index — guard against corrupt map data

    int srcX = tileCol * iTileSizeX;
    int srcY = tileRow * iTileSizeY;

    Render2DQuad(tex.textureID, iDestX, iDestY, iTileSizeX, iTileSizeY,
                 srcX, srcY, iTileSizeX, iTileSizeY, MyColor(255,255,255,255), false, tex.width, tex.height);      // known size: no driver query per tile
}

// Stretches the image to iWidth x iHeight while shifting its sampled content HORIZONTALLY by
// scrollFraction * texture-width pixels, wrapping around the texture width (GL_REPEAT), so the
// image's own colour banding appears to travel sideways across the fixed destination rect.
// reverseDirection=false travels left->right, true travels right->left.
void OpenGLRenderer::Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded || tex.width <= 0) return;

    float wrappedFrac = scrollFraction - std::floor(scrollFraction);
    // xOffFrac is the fraction of the source width sampled at the destination's LEFT edge.
    // Increasing it makes content appear to shift left (right->left travel); using its
    // complement makes content appear to shift right (left->right travel, the default).
    float xOffFrac = reverseDirection ? wrappedFrac : (1.0f - wrappedFrac);
    xOffFrac -= std::floor(xOffFrac);
    int wrappedOffset = static_cast<int>(xOffFrac * static_cast<float>(tex.width));

    Render2DQuad(tex.textureID, iX, iY, iWidth, iHeight,
                 wrappedOffset, 0, tex.width, tex.height, MyColor(255, 255, 255, 255), true, tex.width, tex.height);
}

void OpenGLRenderer::Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iW, int iH, float alpha)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;
    float a = std::clamp(alpha, 0.0f, 1.0f);
    Render2DQuad(tex.textureID, iX, iY, iW, iH,
                 0, 0, tex.width, tex.height,
                 MyColor(255, 255, 255, static_cast<int>(a * 255.0f)), false, tex.width, tex.height);
}

void OpenGLRenderer::Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;

    // Clamp zoom factor to valid range (0.0–0.75)
    float z     = std::clamp(zoomFactor, 0.0f, 0.75f);
    float texW  = static_cast<float>(tex.width);
    float texH  = static_cast<float>(tex.height);
    float srcWf = texW * (1.0f - z);                           // Cropped source width (float — never round)
    float srcHf = texH * (1.0f - z);                           // Cropped source height (float — never round)
    float srcXf = (texW - srcWf) * 0.5f;                       // Centre-crop origin X (float — sub-pixel accurate)
    float srcYf = (texH - srcHf) * 0.5f;                       // Centre-crop origin Y (float — sub-pixel accurate)

    // Compute normalised UV coords from float values so the zoom glides smoothly.
    // Integer conversion (the old path) caused 1-pixel UV jumps every few frames,
    // producing the visible stutter / pixelation on the OpenGL pipeline.
    float u0 = srcXf          / texW;
    float v0 = srcYf          / texH;
    float u1 = (srcXf + srcWf) / texW;
    float v1 = (srcYf + srcHf) / texH;

    // Force bilinear filtering — cropped region is magnified to fill the dest rect;
    // GL_NEAREST would produce a blocky/jaggy appearance during the zoom animation
    FlushBatch2D();                                                            // queued quads of this texture keep the filter they were drawn with
    glBindTexture(GL_TEXTURE_2D, tex.textureID);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);

    Render2DQuadUV(tex.textureID, iDestX, iDestY, iDestW, iDestH, u0, v0, u1, v1,
                   MyColor(255, 255, 255, 255));
}

// ─────────────────────────────────────────────────────────────────────────────
// Render2DQuadUV — variant that accepts pre-computed normalised float UVs.
// Used by Blit2DCenteredZoom to eliminate the integer-truncation stutter
// that the normal Render2DQuad (integer srcX/srcY/srcW/srcH) causes when
// zoom values are small and the source-rect origin changes by sub-pixel amounts.
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::Render2DQuadUV(GLuint textureID, int x, int y, int w, int h,
                                     float u0, float v0, float u1, float v1,
                                     const MyColor& tint, bool wrap)
{
    if (w <= 0 || h <= 0) return;
    const float sx = static_cast<float>(x), sy = static_cast<float>(y);
    const float ex = static_cast<float>(x + w), ey = static_cast<float>(y + h);

    if (m_b2dReady)
    {
        // BATCHED: continue (or start) the run for this texture / wrap mode and append two triangles; nothing reaches GL until the run is flushed.
        Batch2DKey(textureID, wrap);
        Batch2DReserve(6);
        Batch2DQuad(sx, sy, ex, ey, u0, v0, u1, v1, PackRGBA(tint));
        return;
    }

    // IMMEDIATE fallback (the batch shader did not link): one upload and one draw with the 2D quad shader, state restored afterwards.
    if (!m_2dShaderProgram.isLinked || !m_2dVAO || !UpdateCachedOrtho()) return;
    const float vertices[6][4] = {
        { sx, sy, u0, v0 }, { ex, sy, u1, v0 }, { ex, ey, u1, v1 },
        { sx, sy, u0, v0 }, { ex, ey, u1, v1 }, { sx, ey, u0, v1 },
    };
    Enter2DState(m_2dShaderProgram.programID);
    if (m_2dOrthoUploaded != m_orthoVersion) {
        if (m_uniforms2D.uOrtho >= 0) glUniformMatrix4fv(m_uniforms2D.uOrtho, 1, GL_FALSE, m_cachedOrtho);
        if (m_uniforms2D.uTex   >= 0) glUniform1i(m_uniforms2D.uTex, 0);
        m_2dOrthoUploaded = m_orthoVersion;
    }
    if (m_uniforms2D.uColor >= 0) glUniform4f(m_uniforms2D.uColor, tint.r * kInv255, tint.g * kInv255, tint.b * kInv255, tint.a * kInv255);
    if (m_uniforms2D.uUseTex >= 0) glUniform1i(m_uniforms2D.uUseTex, textureID ? 1 : 0);
    if (textureID) {
        const GLint wrapMode = wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textureID);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode);
    }
    glBindVertexArray(m_2dVAO);
    m_2dBoundVAO = m_2dVAO;
    glBindBuffer(GL_ARRAY_BUFFER, m_2dVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    Leave2DState();
}

// =====================================================================================================================================================
//  BATCHED 2D STREAM (see OpenGLRenderer.h).  Render thread only, like every other GL call in this renderer.
// =====================================================================================================================================================
bool OpenGLRenderer::CreateBatch2DResources()
{
    m_b2dReady = false;
    m_b2dProgram = CreateShaderProgram(k_b2dVertGLSL, k_b2dFragGLSL);
    if (!m_b2dProgram) return false;
    m_b2dLocOrtho  = glGetUniformLocation(m_b2dProgram, "uOrtho");
    m_b2dLocUseTex = glGetUniformLocation(m_b2dProgram, "uUseTex");
    m_b2dLocTex    = glGetUniformLocation(m_b2dProgram, "uTex");
    glUseProgram(m_b2dProgram);
    if (m_b2dLocTex >= 0) glUniform1i(m_b2dLocTex, 0);                         // the sampler always reads unit 0: set once, never again
    glUseProgram(0);

    // Vertex layout: aPos (2 floats), aUV (2 floats), aColor (4 normalised bytes) - 20 bytes a vertex.
    glGenVertexArrays(1, &m_b2dVAO);
    glGenBuffers(1, &m_b2dVBO);
    glBindVertexArray(m_b2dVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_b2dVBO);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(kBatch2DMaxVerts * sizeof(Batch2DVertex)), nullptr, GL_STREAM_DRAW);
    const GLsizei stride = static_cast<GLsizei>(sizeof(Batch2DVertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(Batch2DVertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(Batch2DVertex, u)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void*>(offsetof(Batch2DVertex, rgba)));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    // PERFORMANCE: the CPU streams are reserved ONCE at their full size, so appending never reallocates mid-frame.
    m_b2dTris.reserve(kBatch2DMaxVerts);
    m_b2dLines.reserve(kBatch2DMaxVerts >> 3);
    m_b2dOrthoUploaded = 0;
    m_b2dUseTexUploaded = -1;
    m_b2dTex = 0; m_b2dWrap = false;
    m_b2dReady = true;
    return true;
}

void OpenGLRenderer::ReleaseBatch2DResources()
{
    m_b2dReady = false;
    m_b2dTris.clear(); m_b2dLines.clear();
    if (m_b2dVBO)     { glDeleteBuffers(1, &m_b2dVBO);       m_b2dVBO = 0; }
    if (m_b2dVAO)     { glDeleteVertexArrays(1, &m_b2dVAO);  m_b2dVAO = 0; }
    if (m_b2dProgram) { glDeleteProgram(m_b2dProgram);       m_b2dProgram = 0; }
    m_2dStateActive = false; m_2dBoundProgram = 0; m_2dBoundVAO = 0;
}

// The top-left-origin orthographic matrix (screen pixels -> NDC), rebuilt only when the render target changes size.  Every rebuild bumps
// m_orthoVersion so each 2D program re-uploads it exactly once.  (Replaces three identical copies of this block.)
bool OpenGLRenderer::UpdateCachedOrtho()
{
    const float W = static_cast<float>(m_renderTargetWidth  > 0 ? m_renderTargetWidth  : iOrigWidth);
    const float H = static_cast<float>(m_renderTargetHeight > 0 ? m_renderTargetHeight : iOrigHeight);
    if (W <= 0.0f || H <= 0.0f) return false;
    if (W != m_cachedOrthoW || H != m_cachedOrthoH) {
        m_cachedOrthoW = W; m_cachedOrthoH = H;
        m_cachedOrtho[0]  =  2.0f / W; m_cachedOrtho[1]  = 0.0f;       m_cachedOrtho[2]  =  0.0f; m_cachedOrtho[3]  = 0.0f;
        m_cachedOrtho[4]  =  0.0f;     m_cachedOrtho[5]  = -2.0f / H;  m_cachedOrtho[6]  =  0.0f; m_cachedOrtho[7]  = 0.0f;
        m_cachedOrtho[8]  =  0.0f;     m_cachedOrtho[9]  = 0.0f;       m_cachedOrtho[10] = -1.0f; m_cachedOrtho[11] = 0.0f;
        m_cachedOrtho[12] = -1.0f;     m_cachedOrtho[13] = 1.0f;       m_cachedOrtho[14] =  0.0f; m_cachedOrtho[15] = 1.0f;
        ++m_orthoVersion;
    }
    return true;
}

// 2D overlay state.  Culling MUST be off: the ortho Y-flip makes every screen-space triangle clockwise (a back face), so GL_CULL_FACE would silently
// discard all 2D.  Entered once and kept across draws; only a program change is re-issued.
void OpenGLRenderer::Enter2DState(GLuint program)
{
    if (!m_2dStateActive) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        m_2dStateActive = true;
        m_2dBoundProgram = 0; m_2dBoundVAO = 0;
    }
    if (m_2dBoundProgram != program) { glUseProgram(program); m_2dBoundProgram = program; }
}

// Back to the defaults the 3D pass and every other GL user expect (what the old per-quad code restored after EVERY quad).
void OpenGLRenderer::Leave2DState()
{
    if (!m_2dStateActive) return;
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glUseProgram(0);
    m_2dStateActive = false; m_2dBoundProgram = 0; m_2dBoundVAO = 0;
}

// Frame start: anything still queued belongs to a frame that never presented (it may name textures deleted since) - drop it, and forget the bound
// state (another pass may have changed it).  No GL calls.
void OpenGLRenderer::Reset2DFrameState()
{
    m_b2dTris.clear(); m_b2dLines.clear();
    m_b2dTex = 0; m_b2dWrap = false;
    m_2dStateActive = false; m_2dBoundProgram = 0; m_2dBoundVAO = 0;
}

void OpenGLRenderer::Flush2D()
{
    FlushBatch2D();
    Leave2DState();
}

void OpenGLRenderer::FlushBatch2D()
{
    const size_t nt = m_b2dTris.size(), nl = m_b2dLines.size();
    if ((nt | nl) == 0) return;
    if (!m_b2dReady || !UpdateCachedOrtho()) { m_b2dTris.clear(); m_b2dLines.clear(); return; }

    Enter2DState(m_b2dProgram);
    if (m_b2dOrthoUploaded != m_orthoVersion) { if (m_b2dLocOrtho >= 0) glUniformMatrix4fv(m_b2dLocOrtho, 1, GL_FALSE, m_cachedOrtho); m_b2dOrthoUploaded = m_orthoVersion; }
    const int useTex = m_b2dTex ? 1 : 0;
    if (useTex != m_b2dUseTexUploaded) { if (m_b2dLocUseTex >= 0) glUniform1i(m_b2dLocUseTex, useTex); m_b2dUseTexUploaded = useTex; }
    if (m_b2dTex) {
        const GLint wrapMode = m_b2dWrap ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_b2dTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapMode);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapMode);
    }
    if (m_2dBoundVAO != m_b2dVAO) { glBindVertexArray(m_b2dVAO); m_2dBoundVAO = m_b2dVAO; }
    glBindBuffer(GL_ARRAY_BUFFER, m_b2dVBO);

    // ORPHAN the buffer (glBufferData with no data) before writing: the driver hands back fresh storage instead of waiting for the GPU to finish the
    // previous run that is still reading the old contents - the classic stall of re-filling one small VBO thousands of times a frame.
    const size_t stride = sizeof(Batch2DVertex);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>((nt + nl) * stride), nullptr, GL_STREAM_DRAW);
    if (nt) glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(nt * stride), m_b2dTris.data());
    if (nl) glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(nt * stride), static_cast<GLsizeiptr>(nl * stride), m_b2dLines.data());
    if (nt) glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(nt));
    if (nl) {
        // AA with MSAA off: the smoothed one-pixel outlines go on top of the fills they belong to.
        SetPlatformLineSmoothing(true);
        glLineWidth(1.0f);
        glDrawArrays(GL_LINES, static_cast<GLint>(nt), static_cast<GLsizei>(nl));
    }
    m_b2dTris.clear(); m_b2dLines.clear();
}

void OpenGLRenderer::Batch2DKey(GLuint tex, bool wrap)
{
    // The wrap mode only matters for textured runs; solid runs (tex 0) merge whatever their callers passed.
    if (tex != m_b2dTex || (tex != 0 && wrap != m_b2dWrap)) {
        FlushBatch2D();
        m_b2dTex = tex; m_b2dWrap = wrap;
    }
}

void OpenGLRenderer::Batch2DReserve(size_t verts)
{
    if (m_b2dTris.size() + m_b2dLines.size() + verts > kBatch2DMaxVerts) FlushBatch2D();     // full: draw what is queued (order is kept), start again
}

void OpenGLRenderer::Batch2DTri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba)
{
    m_b2dTris.push_back({ x0, y0, 0.0f, 0.0f, rgba });
    m_b2dTris.push_back({ x1, y1, 0.0f, 0.0f, rgba });
    m_b2dTris.push_back({ x2, y2, 0.0f, 0.0f, rgba });
}

void OpenGLRenderer::Batch2DQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t rgba)
{
    m_b2dTris.push_back({ x0, y0, u0, v0, rgba });
    m_b2dTris.push_back({ x1, y0, u1, v0, rgba });
    m_b2dTris.push_back({ x1, y1, u1, v1, rgba });
    m_b2dTris.push_back({ x0, y0, u0, v0, rgba });
    m_b2dTris.push_back({ x1, y1, u1, v1, rgba });
    m_b2dTris.push_back({ x0, y1, u0, v1, rgba });
}

void OpenGLRenderer::Batch2DFan(const Vector2* p, int n, uint32_t rgba)
{
    for (int i = 1; i + 1 < n; ++i) Batch2DTri(p[0].x, p[0].y, p[i].x, p[i].y, p[i + 1].x, p[i + 1].y, rgba);
}

void OpenGLRenderer::Batch2DOutline(const Vector2* p, int n, uint32_t rgba)
{
    for (int i = 0, j = n - 1; i < n; j = i++) {
        m_b2dLines.push_back({ p[j].x, p[j].y, 0.0f, 0.0f, rgba });
        m_b2dLines.push_back({ p[i].x, p[i].y, 0.0f, 0.0f, rgba });
    }
}

// A thick segment as ONE oriented quad.  Both ends are extended by half the width (square caps), which is what the old per-step boxes produced and
// what closes the joins between consecutive segments of a curve.  A zero-length segment draws a width x width square, like before.
void OpenGLRenderer::Batch2DThickSegment(float x0, float y0, float x1, float y1, float width, uint32_t rgba)
{
    const float half = (width > 1.0f ? width : 1.0f) * 0.5f;
    const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float ux = 1.0f, uy = 0.0f;
    if (len2 > 1.0e-6f) { const float inv = 1.0f / std::sqrt(len2); ux = dx * inv; uy = dy * inv; }      // (std::sqrt is one instruction; FAST_SQRT would add a GetInstance() call around the same sqrt)
    const float ex = ux * half, ey = uy * half;                                // along the segment (the caps)
    const float nx = -ey, ny = ex;                                             // across it (half the width)
    const float ax = x0 - ex, ay = y0 - ey, bx = x1 + ex, by = y1 + ey;
    Batch2DReserve(6);
    Batch2DTri(ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, rgba);
    Batch2DTri(ax + nx, ay + ny, bx - nx, by - ny, ax - nx, ay - ny, rgba);
}

void OpenGLRenderer::Blit2DObjectAtOffset(BlitObj2DIndexType iIndex,
    int iBlitX, int iBlitY, int iXOff, int iYOff, int iTileSzX, int iTileSzY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;
    Render2DQuad(tex.textureID, iBlitX, iBlitY, iTileSzX, iTileSzY,
                 iXOff, iYOff, iTileSzX, iTileSzY, MyColor(255,255,255,255), false, tex.width, tex.height);
}

void OpenGLRenderer::Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex,
    int iBlitX, int iBlitY, int iXOff, int iYOff, int iTileSzX, int iTileSzY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS) return;
    const auto& tex = m_2dTextures[idx];
    if (!tex.isLoaded) return;
    Render2DQuad(tex.textureID, iBlitX, iBlitY, iOrigWidth, iOrigHeight,
                 iXOff, iYOff, iTileSzX, iTileSzY, MyColor(255,255,255,255), true, tex.width, tex.height);
}

// ─────────────────────────────────────────────────────────────────────────────
// Video frame rendering
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::DrawVideoFrame(const Vector2& position, const Vector2& size,
                                     const MyColor& tintColor, GLuint textureID)
{
    if (!textureID) return;
    Render2DQuad(textureID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        static_cast<int>(size.x),     static_cast<int>(size.y),
        0, 0, 0, 0, tintColor, false);
}

// ─────────────────────────────────────────────────────────────────────────────
// DrawRectangle
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::DrawRectangle(const Vector2& position, const Vector2& size,
                                    const MyColor& color, bool is2D)
{
    (void)is2D;
    // Integer-snapped like the old Render2DQuad path, so every rectangle lands on the same pixels as before.
    const int x = static_cast<int>(position.x), y = static_cast<int>(position.y);
    const int w = static_cast<int>(size.x),     h = static_cast<int>(size.y);
    if (w <= 0 || h <= 0) return;
    if (!m_b2dReady) { Render2DQuadUV(0, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, color, false); return; }
    Batch2DKey(0, false);
    Batch2DReserve(6);
    Batch2DQuad(static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h), 0.0f, 0.0f, 0.0f, 0.0f, PackRGBA(color));
}

// Circles: ONE batched triangle fan (filled) or a one-pixel ring of quads (outline) instead of one full draw call per scanline (a 200 px circle used
// to cost 400 draws).  The points come from the precalculated 64-step unit circle; small circles take every 2nd / 4th entry (32 / 16 segments).
void OpenGLRenderer::DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled) {
    if (radius <= 0.0f) return;
    if (!m_b2dReady) {
        // Fallback (no batch shader): the original scanline rasteriser.
        if (filled) {
            const int r = static_cast<int>(std::ceil(radius));
            for (int dy = -r; dy <= r; ++dy) {
                const float dx = std::sqrt(std::max(0.0f, radius * radius - static_cast<float>(dy * dy)));
                DrawRectangle(Vector2(center.x - dx, center.y + dy), Vector2(dx * 2.0f, 1.0f), color, true);
            }
        } else {
            const int r = static_cast<int>(radius);
            for (int dy = -r; dy <= r; ++dy) {
                const float dx = std::sqrt(std::max(0.0f, radius * radius - static_cast<float>(dy * dy)));
                DrawRectangle(Vector2(center.x - dx, center.y + dy), Vector2(1.0f, 1.0f), color, true);
                if (dx > 0.5f) DrawRectangle(Vector2(center.x + dx - 1.0f, center.y + dy), Vector2(1.0f, 1.0f), color, true);
            }
        }
        return;
    }
    const UnitCircle64& t = Circle64();
    const int shift = (radius <= 8.0f) ? 2 : ((radius <= 48.0f) ? 1 : 0);    // 16 / 32 / 64 segments
    const int step = 1 << shift, segs = 64 >> shift;
    const uint32_t c = PackRGBA(color);
    const float cx = center.x, cy = center.y;
    Batch2DKey(0, false);
    if (filled) {
        Batch2DReserve(static_cast<size_t>(segs) * 3);
        for (int i = 0; i < 64; i += step)
            Batch2DTri(cx, cy, cx + t.c[i] * radius, cy + t.s[i] * radius, cx + t.c[i + step] * radius, cy + t.s[i + step] * radius, c);
    } else {
        const float ri = (radius > 0.5f) ? radius - 0.5f : 0.0f, ro = radius + 0.5f;     // one pixel wide, centred on the radius
        Batch2DReserve(static_cast<size_t>(segs) * 6);
        for (int i = 0; i < 64; i += step) {
            const int j = i + step;
            const float ix0 = cx + t.c[i] * ri, iy0 = cy + t.s[i] * ri, ix1 = cx + t.c[j] * ri, iy1 = cy + t.s[j] * ri;
            const float ox0 = cx + t.c[i] * ro, oy0 = cy + t.s[i] * ro, ox1 = cx + t.c[j] * ro, oy1 = cy + t.s[j] * ro;
            Batch2DTri(ix0, iy0, ox0, oy0, ox1, oy1, c);
            Batch2DTri(ix0, iy0, ox1, oy1, ix1, iy1, c);
        }
    }
}

// Native filled convex polygon: queued as a triangle fan in the batched stream (one draw per run instead of one per polygon).
void OpenGLRenderer::DrawFilledPolygon(const Vector2* points, int count, const MyColor& color)
{
    if (!points || count < 3) return;
    if (!m_b2dReady) { DrawFilledPolygonImmediate(points, count, color); return; }
    const int n = (count > 4096) ? 4096 : count;                               // sanity cap: no real polygon comes close
    // ANTI-ALIASING (Video settings).  With real multisampling (AA + MSAA on) the hardware smooths every edge and nothing more is needed.  With AA on but MSAA
    // off, a smoothed one-pixel outline in the fill colour is drawn round the polygon: soft silhouettes and no seams between neighbouring faces.  The outline
    // must land on top of its own fill, so in that mode the run is flushed at the end of the call (fills, then outlines: 2 draws).
    const bool aaLines = VectorAAEnabled() && !VectorMSAAEnabled();
    const uint32_t c = PackRGBA(color);
    Batch2DKey(0, false);
    Batch2DReserve(static_cast<size_t>(n - 2) * 3 + (aaLines ? static_cast<size_t>(n) << 1 : 0));
    Batch2DFan(points, n, c);
    if (aaLines) { Batch2DOutline(points, n, c); FlushBatch2D(); }
}

// Many polygons of ONE colour (MyVectorRender's painter batches): all queued in one pass; with the AA outline mode, one flush for the whole batch.
void OpenGLRenderer::DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color)
{
    if (!polys || !counts || n <= 0) return;
    if (!m_b2dReady) { for (int k = 0; k < n; ++k) DrawFilledPolygonImmediate(polys[k], counts[k], color); return; }
    const bool aaLines = VectorAAEnabled() && !VectorMSAAEnabled();
    const uint32_t c = PackRGBA(color);
    Batch2DKey(0, false);
    for (int k = 0; k < n; ++k)
    {
        const Vector2* p = polys[k];
        int cnt = counts[k];
        if (!p || cnt < 3) continue;
        if (cnt > 4096) cnt = 4096;
        Batch2DReserve(static_cast<size_t>(cnt - 2) * 3 + (aaLines ? static_cast<size_t>(cnt) << 1 : 0));
        Batch2DFan(p, cnt, c);
        if (aaLines) Batch2DOutline(p, cnt, c);
    }
    if (aaLines) FlushBatch2D();
}

// The old one-call path, kept for a driver where the batch shader does not link.
void OpenGLRenderer::DrawFilledPolygonImmediate(const Vector2* points, int count, const MyColor& color)
{
    if (!points || count < 3) return;
    if (!m_2dShaderProgram.isLinked || !m_2dVAO || !UpdateCachedOrtho()) return;

    Enter2DState(m_2dShaderProgram.programID);
    if (m_2dOrthoUploaded != m_orthoVersion) {
        if (m_uniforms2D.uOrtho >= 0) glUniformMatrix4fv(m_uniforms2D.uOrtho, 1, GL_FALSE, m_cachedOrtho);
        if (m_uniforms2D.uTex   >= 0) glUniform1i(m_uniforms2D.uTex, 0);
        m_2dOrthoUploaded = m_orthoVersion;
    }
    if (m_uniforms2D.uColor  >= 0) glUniform4f(m_uniforms2D.uColor, color.r * kInv255, color.g * kInv255, color.b * kInv255, color.a * kInv255);
    if (m_uniforms2D.uUseTex >= 0) glUniform1i(m_uniforms2D.uUseTex, 0);     // flat colour, no texture

    glBindVertexArray(m_2dVAO);
    m_2dBoundVAO = m_2dVAO;
    glBindBuffer(GL_ARRAY_BUFFER, m_2dVBO);
    {
        // The whole polygon in ONE upload and ONE draw (a triangle fan).  Capped at the 32 vertices the shared VBO holds.
        const int nv = (count > 32) ? 32 : count;
        float fan[32][4];
        for (int i = 0; i < nv; ++i) { fan[i][0] = points[i].x; fan[i][1] = points[i].y; fan[i][2] = 0.0f; fan[i][3] = 0.0f; }
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * 4 * nv, fan);
        glDrawArrays(GL_TRIANGLE_FAN, 0, nv);
        if (VectorAAEnabled() && !VectorMSAAEnabled())
        {
            SetPlatformLineSmoothing(true);
            glLineWidth(1.0f);
            glDrawArrays(GL_LINE_LOOP, 0, nv);
        }
        else if (!VectorAAEnabled()) SetPlatformLineSmoothing(false);
    }
    Leave2DState();
}

// Quadratic bezier as a chain of oriented thick segments, all in the batched stream.  The tessellation follows the curve's length (about 8 px a step,
// 1 - 64 steps) and the points come from FORWARD DIFFERENCING: p(t) = A t^2 + B t + S, so each step is two vector adds instead of re-evaluating the
// polynomial.  (The old version stamped 8 - 256 axis-aligned boxes, each its own draw call.)
void OpenGLRenderer::DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                                const MyColor& color, float thickness, bool is2D)
{
    (void)is2D;
    if (!m_b2dReady) {
        // Fallback (no batch shader): the original box-stamping rasteriser.
        const float chordLen = std::sqrt((endX - startX) * (endX - startX) + (endY - startY) * (endY - startY));
        const float bulgeLen = std::sqrt((ctrlX - startX) * (ctrlX - startX) + (ctrlY - startY) * (ctrlY - startY))
                              + std::sqrt((endX - ctrlX) * (endX - ctrlX) + (endY - ctrlY) * (endY - ctrlY));
        const int steps = std::clamp(static_cast<int>((chordLen + bulgeLen) * 0.25f), 8, 256);
        const float half = std::max(1.0f, thickness) * 0.5f, inv = 1.0f / static_cast<float>(steps);
        float prevX = startX, prevY = startY;
        for (int i = 1; i <= steps; ++i) {
            const float tt = static_cast<float>(i) * inv, u = 1.0f - tt;
            const float px = u * u * startX + 2.0f * u * tt * ctrlX + tt * tt * endX;
            const float py = u * u * startY + 2.0f * u * tt * ctrlY + tt * tt * endY;
            DrawRectangle(Vector2(std::min(prevX, px) - half, std::min(prevY, py) - half),
                          Vector2(std::abs(px - prevX) + thickness, std::abs(py - prevY) + thickness), color, true);
            prevX = px; prevY = py;
        }
        return;
    }
    const float cdx = endX - startX, cdy = endY - startY;
    const float chordLen = std::sqrt(cdx * cdx + cdy * cdy);
    const float bulgeLen = std::sqrt((ctrlX - startX) * (ctrlX - startX) + (ctrlY - startY) * (ctrlY - startY))
                          + std::sqrt((endX - ctrlX) * (endX - ctrlX) + (endY - ctrlY) * (endY - ctrlY));
    // A straight line (the control point on the chord) is one segment whatever its length.
    const float bend = std::abs((ctrlX - startX) * cdy - (ctrlY - startY) * cdx);
    const int steps = (bend < 0.5f * (chordLen + 1.0f)) ? 1 : std::clamp(static_cast<int>((chordLen + bulgeLen) * 0.0625f), 2, 64);
    const uint32_t c = PackRGBA(color);
    Batch2DKey(0, false);
    Batch2DReserve(static_cast<size_t>(steps) * 6);
    const float h = 1.0f / static_cast<float>(steps), h2 = h * h;
    const float ax = startX - 2.0f * ctrlX + endX, ay = startY - 2.0f * ctrlY + endY;      // A
    const float bx = 2.0f * (ctrlX - startX),      by = 2.0f * (ctrlY - startY);           // B
    float dx = ax * h2 + bx * h, dy = ay * h2 + by * h;                                     // first difference at t = 0
    const float ddx = 2.0f * ax * h2, ddy = 2.0f * ay * h2;                                 // constant second difference
    float px = startX, py = startY;
    for (int i = 0; i < steps; ++i) {
        float nx = px + dx, ny = py + dy;
        if (i == steps - 1) { nx = endX; ny = endY; }                                       // land exactly on the end point (no rounding drift)
        Batch2DThickSegment(px, py, nx, ny, thickness, c);
        px = nx; py = ny; dx += ddx; dy += ddy;
    }
}

// Straight lines and corner cuts are single oriented quads (the base class turned each into a curve of up to 256 boxes).
void OpenGLRenderer::DrawLine(float startX, float startY, float endX, float endY, const MyColor& color, float thickness, bool is2D)
{
    if (!m_b2dReady) { Renderer::DrawLine(startX, startY, endX, endY, color, thickness, is2D); return; }
    Batch2DKey(0, false);
    Batch2DThickSegment(startX, startY, endX, endY, thickness, PackRGBA(color));
}

void OpenGLRenderer::DrawCornerCut(float startX, float startY, float endX, float endY, const MyColor& color, float thickness, bool is2D)
{
    if (!m_b2dReady) { Renderer::DrawCornerCut(startX, startY, endX, endY, color, thickness, is2D); return; }
    Batch2DKey(0, false);
    Batch2DThickSegment(startX, startY, endX, endY, thickness, PackRGBA(color));
}

// ─────────────────────────────────────────────────────────────────────────────
// DrawTexture
// ─────────────────────────────────────────────────────────────────────────────
// Perspective texture quad: a 4 x 4 grid of cells whose corners follow the projective map.
bool OpenGLRenderer::DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1)
{
    if (!quad || textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_2dTextures[textureId].isLoaded) return false;
    constexpr int kN = 4;
    Batch2DKey(m_2dTextures[textureId].textureID, false);
    Batch2DReserve(kN * kN * 6);
    float m[8];
    QuadHomography(quad, m);
    auto put = [&](float s, float t)
    {
        const float w = m[6] * s + m[7] * t + 1.0f;
        m_b2dTris.push_back({ (m[0] * s + m[1] * t + m[2]) / w, (m[3] * s + m[4] * t + m[5]) / w,
                              u0 + (u1 - u0) * s, v0 + (v1 - v0) * t, 0xFFFFFFFFu });
    };
    for (int j = 0; j < kN; ++j)
        for (int i = 0; i < kN; ++i)
        {
            const float s0 = static_cast<float>(i) / kN, s1 = static_cast<float>(i + 1) / kN;
            const float t0 = static_cast<float>(j) / kN, t1 = static_cast<float>(j + 1) / kN;
            put(s0, t0); put(s1, t0); put(s1, t1); put(s0, t0); put(s1, t1); put(s0, t1);
        }
    return true;
}

// Title-screen TV: the frame keeps its logical size; a smaller viewport shrinks it (GL's origin is bottom-left).
bool OpenGLRenderer::BeginInset(float x, float y, float scaleX, float scaleY)
{
    Flush2D();                                                      // the queued 2D belongs to the full viewport
    const float w = static_cast<float>(m_renderTargetWidth) * scaleX, h = static_cast<float>(m_renderTargetHeight) * scaleY;
    glViewport(static_cast<GLint>(x), static_cast<GLint>(static_cast<float>(m_renderTargetHeight) - y - h),
               static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    return true;
}

void OpenGLRenderer::EndInset()
{
    Flush2D();
    SetupViewport();
}

bool OpenGLRenderer::LoadSlotImage(int slot, const std::wstring& assetName)
{
    const std::filesystem::path file = AssetsDir / assetName;
    return LoadTexture(slot, file.wstring(), true);
}

void OpenGLRenderer::DrawTexture(int textureId, const Vector2& position, const Vector2& size,
                                  const MyColor& tintColor, bool is2D)
{
    if (textureId < 0) return;
    GLuint texID = 0;
    if (is2D && textureId < MAX_TEXTURE_BUFFERS && m_2dTextures[textureId].isLoaded)
        texID = m_2dTextures[textureId].textureID;
    else if (!is2D && textureId < MAX_TEXTURE_BUFFERS_3D && m_3dTextures[textureId].isLoaded)
        texID = m_3dTextures[textureId].textureID;

    if (!texID) {
        // Fallback: texture not loaded — draw a solid rectangle with the tint colour
        // so controls are never invisible when their texture isn't present (e.g. the
        // GUI textures that DX11 loaded but OpenGL did not).  This ensures title bars,
        // buttons and content panels always have a visible background.
        DrawRectangle(position, size, tintColor, is2D);
        return;
    }
    Render2DQuad(texID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        static_cast<int>(size.x),     static_cast<int>(size.y),
        0, 0, 0, 0, tintColor, false);
}

// ─────────────────────────────────────────────────────────────────────────────
// Text rendering via GDI-to-texture (Windows)
// ─────────────────────────────────────────────────────────────────────────────
// RenderTextToTexture — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

void OpenGLRenderer::DrawMyText(const std::wstring& text, const Vector2& position,
                                  const MyColor& color, const float fontSize)
{
    if (text.empty()) return;
    int tw = 0, th = 0;
    GLuint texID = AcquireTextTexture(text, L"Arial", fontSize, color, tw, th);
    if (!texID) return;
    Render2DQuad(texID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        tw, th, 0, 0, tw, th, MyColor(255, 255, 255, 255), false, tw, th);
}

void OpenGLRenderer::DrawMyText(const std::wstring& text, const Vector2& position,
                                  const Vector2& size, const MyColor& color, const float fontSize)
{
    if (text.empty()) return;
    int tw = 0, th = 0;
    GLuint texID = AcquireTextTexture(text, L"Arial", fontSize, color, tw, th);
    if (!texID) return;
    // 'size' is a clipping hint (matches DX11/Vulkan DirectWrite rect semantics).
    // Render at natural glyph dimensions — NEVER stretch the texture to fill size.
    // Clip to size.x so text cannot overflow its container; height is always natural.
    int clipW = (size.x > 0.0f) ? std::min(tw, static_cast<int>(size.x)) : tw;
    Render2DQuad(texID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        clipW, th,
        0, 0, clipW, th, MyColor(255, 255, 255, 255), false, tw, th);
}

void OpenGLRenderer::DrawMyTextWithFont(const std::wstring& text, const Vector2& position,
    const MyColor& color, const float fontSize, const std::wstring& fontName)
{
    if (text.empty()) return;
    int tw = 0, th = 0;
    GLuint texID = AcquireTextTexture(text, fontName, fontSize, color, tw, th);
    if (!texID) return;
    Render2DQuad(texID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        tw, th, 0, 0, tw, th, MyColor(255, 255, 255, 255), false, tw, th);
}

// DrawMyTextStyled — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

void OpenGLRenderer::PushClipRect(float x, float y, float w, float h) {
    FlushBatch2D();                                                            // queued 2D belongs to the previous clip region
    // OpenGL scissor: Y is from the bottom of the window
    GLint glY = m_renderTargetHeight - static_cast<GLint>(y + h);
    glScissor(static_cast<GLint>(x), glY, static_cast<GLint>(w), static_cast<GLint>(h));
    glEnable(GL_SCISSOR_TEST);
}

void OpenGLRenderer::PopClipRect() {
    FlushBatch2D();                                                            // queued 2D was meant to be clipped
    glDisable(GL_SCISSOR_TEST);
}

void OpenGLRenderer::DrawMyTextCentered(const std::wstring& text, const Vector2& position,
    const MyColor& color, const float fontSize, float controlWidth, float controlHeight,
    bool bold)
{
    if (text.empty()) return;
    int cw = std::max(1, static_cast<int>(controlWidth));
    int ch = std::max(1, static_cast<int>(controlHeight));
    int tw = 0, th = 0;
    // cw/ch and bold baked into the cache key — each unique combination gets its own entry.
    GLuint texID = AcquireTextTexture(text, L"Arial", fontSize, color, tw, th, cw, ch, bold);
    if (!texID) return;
    Render2DQuad(texID,
        static_cast<int>(position.x), static_cast<int>(position.y),
        cw, ch, 0, 0, cw, ch, MyColor(255, 255, 255, 255), false, tw, th);
}

// ─────────────────────────────────────────────────────────────────────────────
// Text texture cache helpers
// ─────────────────────────────────────────────────────────────────────────────

// Extracts the GDI-rasterise path from DrawMyTextCentered so it can be reused by
// the text cache.  Returns 0 on failure; outW/outH receive the texture dims (= cw, ch).
// RenderTextCenteredToTexture — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

GLuint OpenGLRenderer::AcquireTextTexture(const std::wstring& text,
    const std::wstring& fontName, float fontSize, const MyColor& color,
    int& outW, int& outH, int cw, int ch, bool bold)
{
    uint32_t pack = (static_cast<uint32_t>(color.r) << 24) |
                    (static_cast<uint32_t>(color.g) << 16) |
                    (static_cast<uint32_t>(color.b) <<  8) |
                     static_cast<uint32_t>(color.a);

    TextCacheKey key{ text, fontName, fontSize, pack, cw, ch, bold };
    auto it = m_textCache.find(key);
    if (it != m_textCache.end() && it->second.id != 0) {
        it->second.lastFrame = m_textCacheFrame;
        outW = it->second.w;
        outH = it->second.h;
        return it->second.id;
    }

    GLuint texID = 0;
    int tw = 0, th = 0;
    if (cw > 0 && ch > 0)
        texID = RenderTextCenteredToTexture(text, fontSize, color, cw, ch, tw, th, bold);
    else
        texID = RenderTextToTexture(text, fontName, fontSize, color, tw, th);

    if (!texID) { outW = 0; outH = 0; return 0; }

    // Evict oldest entry if at capacity
    if (m_textCache.size() >= 256) {
        auto oldest = m_textCache.begin();
        for (auto jt = m_textCache.begin(); jt != m_textCache.end(); ++jt)
            if (jt->second.lastFrame < oldest->second.lastFrame) oldest = jt;
        if (oldest->second.id) { FlushBatch2D(); glDeleteTextures(1, &oldest->second.id); }      // a queued run may still draw it
        m_textCache.erase(oldest);
    }

    m_textCache[key] = { texID, tw, th, m_textCacheFrame };
    outW = tw; outH = th;
    return texID;
}

void OpenGLRenderer::EvictStaleTextCache()
{
    ++m_textCacheFrame;
    if (m_textCacheFrame % 60 != 0) return;  // scan every 60 frames

    for (auto it = m_textCache.begin(); it != m_textCache.end(); ) {
        if (m_textCacheFrame - it->second.lastFrame > 120) {
            if (it->second.id) { FlushBatch2D(); glDeleteTextures(1, &it->second.id); }
            it = m_textCache.erase(it);
        } else {
            ++it;
        }
    }
}

void OpenGLRenderer::FlushTextCache()
{
    // Also called from Cleanup / mode changes, possibly away from the render thread: never draw here - drop anything queued instead (it could name these textures).
    m_b2dTris.clear(); m_b2dLines.clear(); m_b2dTex = 0;
    for (auto& [key, entry] : m_textCache)
        if (entry.id) glDeleteTextures(1, &entry.id);
    m_textCache.clear();
    m_textCacheFrame = 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// Text metrics (GDI on Windows)
// ─────────────────────────────────────────────────────────────────────────────
float OpenGLRenderer::GetCharacterWidth(wchar_t character, float fontSize)
{
    return GetCharacterWidth(character, fontSize, L"Arial");
}

// GetCharacterWidth(bool) — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// GetCharacterWidth(wstring) — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// CalculateTextWidth — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// CalculateTextHeight — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// ─────────────────────────────────────────────────────────────────────────────
// Renderer name
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::RendererName(std::string sThisName)
{
    sName = sThisName;
}

// ─────────────────────────────────────────────────────────────────────────────
// Loader resume
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::ResumeLoader(bool isResizing)
{
    wasResizing.store(isResizing);
    threadManager.ResumeThread(THREAD_LOADER);
}

// ─────────────────────────────────────────────────────────────────────────────
// Background image
// ─────────────────────────────────────────────────────────────────────────────
void OpenGLRenderer::RenderBackgroundImage()
{
    // Scene-aware background image rendering — mirrors DXRenderFrame::RenderBackgroundImage().
    // Called before 3D scene rendering each frame.

    // Guard: skip if system state makes rendering unsafe (mirrors DX11 guard)
    if (threadManager.threadVars.bIsShuttingDown.load() ||
        bIsMinimized.load()                             ||
        threadManager.threadVars.bIsResizing.load()     ||
        !bIsInitialized.load())
        return;

    switch (scene.stSceneType)
    {
        case SceneType::SCENE_GAMETITLE:
        {
            if (threadManager.threadVars.bLoaderTaskFinished.load())
            {
                // Game title background — zoom-aware so the zoomed blit lands before the starfield
                if (m_2dTextures[int(BlitObj2DIndexType::IMG_GAMEINTRO1)].isLoaded) {
                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_GAMEINTRO1)))
                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_GAMEINTRO1), 0, 0, iOrigWidth, iOrigHeight);
                    else
                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_GAMEINTRO1, 0, 0, iOrigWidth, iOrigHeight);
                }

                // Company logo — half size, bottom-left corner (mirrors DX11)
                int logoIdx = int(BlitObj2DIndexType::IMG_COMPANYLOGO);
                if (m_2dTextures[logoIdx].isLoaded) {
                    int halfW = m_2dTextures[logoIdx].width  >> 1;   // width/height are always >= 0, so >>1 == /2 exactly
                    int halfH = m_2dTextures[logoIdx].height >> 1;
                    Blit2DObjectToSize(BlitObj2DIndexType::IMG_COMPANYLOGO,
                                       0, iOrigHeight - halfH, halfW, halfH);
                }

                // Starfield and warp-dot tunnel (mirrors DX11 fxManager.RenderFX calls).
                // FXManager::RenderFX takes XMMATRIX (= Matrix4x4, row-major on Windows OpenGL).
                // Convert glm::mat4 (column-major): result.m[row][col] = glm[col][row].
                {
                    glm::mat4 glmView = myCamera.GetViewMatrix();
                    XMMATRIX viewXM;
                    for (int r = 0; r < 4; ++r)
                        for (int c = 0; c < 4; ++c)
                            viewXM.m[r][c] = glmView[c][r];

                    if (fxManager.starfieldID > 0)
                        fxManager.RenderFX(fxManager.starfieldID, viewXM);

                    if (fxManager.tunnelID > 0)
                        fxManager.RenderFX(fxManager.tunnelID, viewXM);
                }

                // Fireworks pass — matches DX11 RenderBackgroundImage order.
                // Note: IMG_TSOO is rendered as a post-3D overlay in OpenGLRenderFrame.cpp
                // (with ImageFadeStrobe support) — do NOT blit it here in the background pass.
                fxManager.RenderFireworks();
            }
            else
            {
                // Still loading: show loading screen background
                if (m_2dTextures[int(BlitObj2DIndexType::IMG_LOADING)].isLoaded) {
                    // Consume (but no longer act on) the legacy black-fade-in trigger --
                    // the end-of-load pixel fader now owns the loading-screen reveal.
                    if (threadManager.threadVars.bInitiateFader.load())
                        threadManager.threadVars.bInitiateFader.store(false);
                    Blit2DObjectToSize(BlitObj2DIndexType::IMG_LOADING, 0, 0, iOrigWidth, iOrigHeight);
                }
            }
            break;
        }

        case SceneType::SCENE_GAMEPLAY:
        {
            if (!threadManager.threadVars.bLoaderTaskFinished.load())
            {
                if (m_2dTextures[int(BlitObj2DIndexType::IMG_LOADING)].isLoaded) {
                    // Consume (but no longer act on) the legacy black-fade-in trigger --
                    // the end-of-load pixel fader now owns the loading-screen reveal.
                    if (threadManager.threadVars.bInitiateFader.load())
                        threadManager.threadVars.bInitiateFader.store(false);
                    Blit2DObjectToSize(BlitObj2DIndexType::IMG_LOADING, 0, 0, iOrigWidth, iOrigHeight);
                }
            }
            break;
        }

    #if defined(_DEBUG)
        case SceneType::SCENE_EXPERIMENT:
        {
            if (threadManager.threadVars.bLoaderTaskFinished.load())
            {
                // Black background; tunnel rendered via FX manager (mirrors DX11 SCENE_EXPERIMENT path).
                // Convert glm::mat4 → XMMATRIX (= Matrix4x4 row-major on Windows OpenGL).
                if (fxManager.tunnelID > 0) {
                    glm::mat4 glmView = myCamera.GetViewMatrix();
                    XMMATRIX viewXM;
                    for (int r = 0; r < 4; ++r)
                        for (int c = 0; c < 4; ++c)
                            viewXM.m[r][c] = glmView[c][r];
                    fxManager.RenderFX(fxManager.tunnelID, viewXM);
                }
            }
            break;
        }
    #endif

        default:
            break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Display mode transition helpers
// ─────────────────────────────────────────────────────────────────────────────
// EnforceFullscreenWindowPlacement — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).
void OpenGLRenderer::OnBeforeResizeOrModeChange()
{
    // Flush all outstanding GPU commands before changing the window or display mode.
    WaitForGPUToFinish();
}

void OpenGLRenderer::OnAfterResizeOrModeChange(int width, int height, DisplayMode /*mode*/)
{
    // Update the logical dimensions; the render thread picks these up on its next frame.
    // Do NOT call wglMakeCurrent here — this function is called from the main thread while
    // the render thread already holds the GL context.  Cross-thread wglMakeCurrent is
    // undefined behaviour; the render thread handles the context rebind itself via
    // m_pendingContextRebind when the flag has been set by the caller (SetFullExclusive /
    // SetWindowedScreen) before returning.
    m_renderTargetWidth  = width;
    m_renderTargetHeight = height;
    iOrigWidth  = width;
    iOrigHeight = height;
}

// ─────────────────────────────────────────────────────────────────────────────
// Display mode switching (Windows)
// ─────────────────────────────────────────────────────────────────────────────
// SetFullScreen — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// SetFullExclusive — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

// SetWindowedScreen — implemented per-platform in the windows/linux/android renderer files (platform split, 24 Nov 2026).

bool OpenGLRenderer::SetDisplayMode()
{
    const DisplayMode mode = static_cast<DisplayMode>(std::clamp(config.myConfig.displayMode, 0, 2));
    return SetDisplayMode(
        mode,
        config.myConfig.resolutionWidth,
        config.myConfig.resolutionHeight,
        config.myConfig.refreshRate);
}

bool OpenGLRenderer::SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz)
{
    // Flush GPU work before changing window or display mode (guide: OnBeforeResizeOrModeChange).
    OnBeforeResizeOrModeChange();

    bool result = false;
    switch (mode)
    {
        case DisplayMode::Windowed:
            result = SetWindowedScreen();
            break;

        case DisplayMode::BorderlessFullscreen:
            // Release the exclusive desktop mode before measuring the borderless
            // monitor. Otherwise borderless inherits the exclusive resolution.
        #if defined(PLATFORM_WINDOWS)
            if (m_isExclusiveFullscreen && !SetWindowedScreen()) return false;      // exclusive mode only exists on Windows
        #endif
            result = SetFullScreen();
            break;

        case DisplayMode::ExclusiveFullscreen:
            if (width > 0 && height > 0)
                result = SetFullExclusive(static_cast<uint32_t>(width), static_cast<uint32_t>(height), refreshHz);
            else {
                debug.logLevelMessage(LogLevel::LOG_ERROR,
                    L"[OpenGLRenderer] SetDisplayMode: invalid exclusive fullscreen dimensions");
                return false;
            }
            break;

        default:
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[OpenGLRenderer] SetDisplayMode: unknown mode — ignoring");
            return false;
    }

    if (result) {
        const float aspect = LookupAspectRatio(iOrigWidth, iOrigHeight);
        config.myConfig.aspectRatio = aspect;
        myCamera.UpdateResolution(static_cast<uint32_t>(iOrigWidth), static_cast<uint32_t>(iOrigHeight), aspect);
        // Re-bind GL context and update viewport for the new surface dimensions.
        OnAfterResizeOrModeChange(iOrigWidth, iOrigHeight, mode);
        // Reposition the GameMenu to the far right of the new resolution.
        guiManager.OnWindowResize(iOrigWidth, iOrigHeight);
    }

    return result;
}

#endif // __USE_OPENGL__
