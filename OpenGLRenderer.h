// -------------------------------------------------------------------------------------------------------------
// Notes Last Modified: 27-05-2025
//
// This is the implementation of the OpenGLRenderer class, which is a concrete implementation of the Renderer.
// It uses OpenGL for rendering 3D graphics and platform-specific APIs for 2D graphics and text rendering.
// The class is responsible for initializing the rendering pipeline, loading shaders, and rendering 3D/2D objects.
// 
// The OpenGLRenderer class is designed to be used in a multithreaded environment, where the rendering is done
// in a separate thread to avoid blocking the main thread. The class provides methods for rendering 2D and 3D
// objects, as well as text rendering and texture loading.
// 
// PLATFORM SUPPORT:
// ==================
// This implementation supports Windows, Linux, Android, iOS, and macOS systems with proper conditional
// compilation directives for each platform's specific OpenGL and windowing requirements.
// -------------------------------------------------------------------------------------------------------------
#pragma once

//-------------------------------------------------------------------------------------------------
// OpenGLRenderer.h - OpenGL Renderer Interface
//-------------------------------------------------------------------------------------------------
#include "Includes.h"
#include "Renderer.h"                               // We must include the abstract base class here!!!!

#if defined(__USE_OPENGL__)

// Platform-specific includes for OpenGL context creation and management
#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#include <GL/GL.h>
#include <GL/GLU.h>
// Include modern OpenGL extensions for Windows
#ifndef GLEW_STATIC
#define GLEW_STATIC
#endif
#pragma warning(push)
#pragma warning(disable: 4005)
#include <GL/glew.h>
#include <GL/wglew.h>
#pragma warning(pop)
// NOTE: test PLATFORM_ANDROID before PLATFORM_LINUX — Android also defines
// __linux__, so the Linux branch would otherwise swallow the Android one.
#elif defined(PLATFORM_ANDROID)
#include <GLES3/gl3.h>
#include <GLES3/gl31.h>      // GL_TEXTURE_WIDTH / GL_TEXTURE_HEIGHT (ES 3.1; not in gl3.h)
#include <GLES3/gl3ext.h>
#include <EGL/egl.h>
#include <android/native_window.h>
#elif defined(PLATFORM_LINUX)
// GLEW must be included BEFORE gl.h/glu.h/glx.h: the vendored glew.h
// #errors if gl.h came first, and Mesa's gl.h pulls in glext.h whose
// PFN typedefs then conflict with this older vendored glew.h. glew.h
// defines __glext_h_ itself, so including it first keeps glext.h out.
#include <GL/glew.h>
#include <GL/gl.h>
#include <GL/glu.h>
// X11 typedefs KeyCode (unsigned char), which collides with the engine's
// enum class KeyCode (KeyboardHandler.h). Rename the X11 typedef at include
// time so the two can coexist in one translation unit. The rename must come
// BEFORE glx.h: Mesa's glx.h includes <X11/Xlib.h> itself.
#define KeyCode X11KeyCode
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#undef KeyCode
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    // iOS
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
    // macOS
#include <OpenGL/gl3.h>
#include <OpenGL/gl3ext.h>
#include <OpenGL/OpenGL.h>
#endif
#endif

#include "Vectors.h"
#include "Color.h"
#include "Models.h"
#include "ThreadManager.h"
#include "ConstantBuffer.h"

#ifndef RENDERER_NAME_DEFINED
#define RENDERER_NAME_DEFINED
const std::string RENDERER_NAME = "OpenGLRenderer";
#endif

// m_uniformBuffers[] array indices — do NOT use these as glBindBufferBase binding points.
const int UNIFORM_VIEW_MATRIX          = 0;   // ConstantBuffer (world/view/proj/camPos)
const int UNIFORM_PROJECTION_MATRIX    = 1;   // DebugBuffer (reused legacy slot)
const int UNIFORM_SHADOW_BUFFER        = 2;   // ShadowBuffer (binding 6)
const int UNIFORM_CAMERA_POSITION      = 3;   // (legacy index, reserved)
const int UNIFORM_LIGHT_BUFFER         = 4;   // per-model LightBuffer
const int UNIFORM_GLOBAL_LIGHT_BUFFER  = 5;   // scene GlobalLightBuffer
const int UNIFORM_MATERIAL_BUFFER      = 6;   // MaterialBuffer
const int UNIFORM_ENVIRONMENT_BUFFER   = 7;   // EnvBuffer

// GLSL layout(binding=N) slots — these are the UBO binding points the shaders actually read.
// ModelPixel.glsl declares: binding 0=ConstantBuffer, 1=LightBuffer, 2=DebugBuffer,
//   3=GlobalLightBuffer, 4=MaterialBuffer, 5=EnvBuffer, 6=ShadowBuffer.
// MUST match the layout(std140, binding=N) declarations in ModelPixel.glsl / ModelVertex.glsl.
const int GLSL_BINDING_CONSTANT_BUFFER  = 0;  // layout(binding=0) ConstantBuffer
const int GLSL_BINDING_LIGHT_BUFFER     = 1;  // layout(binding=1) LightBuffer
const int GLSL_BINDING_DEBUG_BUFFER     = 2;  // layout(binding=2) DebugBuffer
const int GLSL_BINDING_GLOBAL_LIGHT     = 3;  // layout(binding=3) GlobalLightBuffer
const int GLSL_BINDING_MATERIAL         = 4;  // layout(binding=4) MaterialBuffer
const int GLSL_BINDING_ENV_BUFFER       = 5;  // layout(binding=5) EnvBuffer
const int GLSL_BINDING_SHADOW_BUFFER    = 6;  // layout(binding=6) ShadowBuffer

// Reserved Texture Units for Fragment Shader
const int TEXTURE_UNIT_DIFFUSE = 0;                                             // Diffuse Textures Unit
const int TEXTURE_UNIT_NORMAL = 1;                                              // Normal Texture Mappings Unit
const int TEXTURE_UNIT_METALLIC = 2;                                            // Metallic Mappings Unit
const int TEXTURE_UNIT_ROUGHNESS = 3;                                           // Roughness Mappings Unit
const int TEXTURE_UNIT_AO = 4;                                                  // Ambient Occlusion Mapping Unit
const int TEXTURE_UNIT_ENVIRONMENT = 5;                                         // Environment Mappings for Reflections Unit
const int TEXTURE_UNIT_GLOSS = 6;                                               // Gloss/Smoothness Map Unit
const int TEXTURE_UNIT_EMISSIVE = 7;                                            // Emissive Map Unit
const int TEXTURE_UNIT_SHADOW = 8;                                              // Directional Shadow Map Unit (sampler2DShadow)
const int TEXTURE_UNIT_LOCAL_SHADOW = 9;                                        // Spot/Point Shadow Array Unit (sampler2DArrayShadow)
const int TEXTURE_UNIT_SCENE_PROBE = 10;                                        // Scene reflection probe cube map Unit (samplerCube sceneProbe)
const int TEXTURE_UNIT_PLANAR = 11;                                             // Planar mirror render Unit (sampler2D planarMap)

// GLMaterialUBO — CPU-side mirror of ModelPixel.glsl MaterialBuffer (std140, binding 4).
// Field order and types MUST match the GLSL layout exactly (vec3 = float[3]+pad).
// Total size: 112 bytes.
struct alignas(16) GLMaterialUBO {
    float Ka[3];                float receiveShadows;       // ambient colour; 1.0 = model receives shadows (GLSL ReceiveShadows)
    float Kd[3];                float planarStrength;       // diffuse colour; planar reflection mix, 0 = none (GLSL PlanarStrength)
    float Ks[3];                float planarIndex;          // specular colour; planar array layer of this reflector (GLSL PlanarIndex)
    float Ns;                                               // shininess exponent
    float Metallic;                                         // base metallic factor [0-1]
    float Roughness;                                        // base roughness factor [0-1]
    float ReflectionStrength;                               // reflection multiplier
    float useMetallicMap;                                   // 1.0 = sample t2 for metallic
    float useRoughnessMap;                                  // 1.0 = sample t3 for roughness
    float useAOMap;                                         // 1.0 = sample t4 for AO
    float useEnvMap;                                        // 1.0 = sample t5 env cube
    float EmissiveFactor[3];    float EmissiveStrength;     // emissive colour * strength
    float NormalScale;                                      // <=0 disables normal map
    float useDiffuseMap;                                    // 1.0 = sample t0 * Kd
    float useGlossMap;                                      // 1.0 = roughness from 1-t6.r
    float useEmissiveMap;                                   // 1.0 = sample t7 emissive
};
static_assert(sizeof(GLMaterialUBO) == 112, "GLMaterialUBO must be 112 bytes to match GLSL std140 layout");

// GLEnvUBO — CPU-side mirror of ModelPixel.glsl EnvBuffer (std140, binding 5).
// std140 layout: float(0) + 12-byte pad + vec3(16) + float(28) + float(32) + 4-byte pad + vec2(40) = 48 bytes.
struct alignas(16) GLEnvUBO {
    float envIntensity;         // offset  0 — environment map contribution scale
    float _padE0[3];            // offset  4 — padding to align vec3 to 16 bytes
    float envTint[3];           // offset 16 — RGB tint applied to environment sample
    float mipLODBias;           // offset 28 — LOD bias for env cube mip selection
    float fresnel0;             // offset 32 — Fresnel F0 for dielectric surfaces (default 0.04)
    float _padE1[1];            // offset 36 — padding to align vec2 to 8 bytes
    float _padE2[2];            // offset 40 — mirrors GLSL vec2 _padE
};                              // total:  48 bytes
static_assert(sizeof(GLEnvUBO) == 48, "GLEnvUBO must be 48 bytes to match GLSL std140 layout");

// GLShadowUBO — CPU-side mirror of ModelPixel.glsl ShadowBuffer (std140, binding 6).
// Shared with every renderer: ShadowBufferData in Lights.h (2272 bytes, std140-compatible).
// useShadowMap / useLocalShadows = 0.0 disable PCF shadow sampling in the shader.
using GLShadowUBO = ShadowBufferData;
static_assert(sizeof(GLShadowUBO) == 2240 + MAX_GLOBAL_LIGHTS * 16, "GLShadowUBO size must match the GLSL std140 layout");

// Forward declarations
class Debug;
class SystemUtils;
class GUIManager;
class FXManager;
class Camera;
class Model;

// Platform-specific context structures
#if defined(_WIN32) || defined(_WIN64)
struct OpenGLContext {
    HDC deviceContext;                                                      // Windows Device Context
    HGLRC renderingContext;                                                 // Windows OpenGL Rendering Context
    HWND windowHandle;                                                      // Window Handle
    PIXELFORMATDESCRIPTOR pixelFormatDescriptor;                            // Pixel Format Descriptor
};
#elif defined(PLATFORM_ANDROID)
struct OpenGLContext {
    EGLDisplay eglDisplay;                                                  // EGL Display
    EGLContext eglContext;                                                  // EGL Context
    EGLSurface eglSurface;                                                  // EGL Surface
    EGLSurface eglLoaderSurface;                                            // 1x1 pbuffer surface for the shared loader context (uploads need a drawable; a pbuffer works on every device, unlike a surfaceless current context which needs EGL_KHR_surfaceless_context)
    ANativeWindow* nativeWindow;                                            // Android Native Window
};
#elif defined(PLATFORM_LINUX)
struct OpenGLContext {
    Display* display;                                                       // X11 Display
    Window window;                                                          // X11 Window
    GLXContext glxContext;                                                  // GLX Context
    XVisualInfo* visualInfo;                                                // Visual Information
};
#elif defined(__APPLE__)
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
struct OpenGLContext {
    void* eaglContext;                                                  // iOS EAGL Context (void* to avoid Objective-C in header)
    void* framebuffer;                                                  // iOS Framebuffer
    void* renderbuffer;                                                 // iOS Renderbuffer
};
#else
struct OpenGLContext {
    void* nsOpenGLContext;                                              // macOS NSOpenGLContext (void* to avoid Objective-C in header)
    void* nsView;                                                       // macOS NSView
};
#endif
#endif

struct AvailOpenGLModes {                                                       // Details of Available Screen Resolution Mode from OpenGL enumeration
    bool InUse;                                                                 // Flag indicating if this mode is currently in use
    int iWidth;                                                                 // Screen width in pixels
    int iHeight;                                                                // Screen height in pixels
    int iBPP;                                                                   // Bits per pixel color depth
    int iRefreshRate;                                                           // Monitor refresh rate in Hz
    int iMonitor;                                                               // Monitor index for multi-monitor setups
};

struct AvailOpenGLScreenModes {
    int iAdapter = 0;                                                           // Graphics adapter index
    std::vector<AvailOpenGLModes> modes;                                        // Dynamic storage for available modes
};

// OpenGL Texture Storage Structure
struct OpenGLTexture {
    GLuint textureID;                                                           // OpenGL texture identifier
    GLenum target;                                                              // Texture target (GL_TEXTURE_2D, etc.)
    GLsizei width;                                                              // Texture width in pixels
    GLsizei height;                                                             // Texture height in pixels
    GLenum format;                                                              // Internal format (GL_RGBA, etc.)
    bool isLoaded;                                                              // Flag indicating if texture is loaded
};

// OpenGL Shader Program Structure
struct OpenGLShaderProgram {
    GLuint programID;                                                           // OpenGL shader program identifier
    GLuint vertexShaderID;                                                      // Vertex shader identifier
    GLuint fragmentShaderID;                                                    // Fragment shader identifier
    bool isLinked;                                                              // Flag indicating if program is linked
};

// OpenGL Buffer Object Structure
struct OpenGLBuffer {
    GLuint bufferID;                                                            // OpenGL buffer object identifier
    GLenum target;                                                              // Buffer target (GL_ARRAY_BUFFER, etc.)
    GLenum usage;                                                               // Buffer usage pattern (GL_STATIC_DRAW, etc.)
    GLsizeiptr size;                                                            // Buffer size in bytes
    bool isAllocated;                                                           // Flag indicating if buffer is allocated
};

// -------------------------------------------------------------------------------------------------------------
// Our Main OpenGL Renderer Class
// -------------------------------------------------------------------------------------------------------------
class OpenGLRenderer : public Renderer {
public:
    OpenGLRenderer();                                                           // Constructor - Initialize OpenGL renderer
    ~OpenGLRenderer();                                                          // Destructor - Cleanup OpenGL resources

    // These are used when we resize our window
    int iOrigWidth = config.myConfig.resolutionWidth;                           // Original window width
    int iOrigHeight = config.myConfig.resolutionHeight;                         // Original window height

    // Default toggle flag for displaying models in Wireframe mode.
    // In Runtime, use the F2 key to toggle status.
    bool bWireframeMode = false;                                                // Wireframe rendering mode flag

    // Instantiate our required classes & structures.
    // NOTE: myCamera is inherited from Renderer base class — do NOT redeclare here.
    //       Redeclaring it would shadow the base member and break input handling in main.cpp.
    GFXObjQueue My2DBlitQueue[MAX_2D_IMG_QUEUE_OBJS];                          // Our 2D Blit Queue for sprite rendering
    AvailOpenGLScreenModes screenModes[MAX_SCREEN_MONITORS];                    // Available screen modes for each monitor

    // OpenGL-specific data structures
    OpenGLContext m_glContext;                                                  // Platform-specific OpenGL context
    OpenGLTexture m_2dTextures[MAX_TEXTURE_BUFFERS];                           // 2D texture storage array
    OpenGLTexture m_3dTextures[MAX_TEXTURE_BUFFERS_3D];                        // 3D texture storage array
    OpenGLShaderProgram m_mainShaderProgram;                                    // Main rendering shader program
    OpenGLBuffer m_uniformBuffers[8];                                           // Uniform buffer objects for shader data

    GLuint m_framebufferID;                                                     // Main framebuffer object identifier
    GLuint m_colorTextureID;                                                    // Color attachment texture identifier
    GLuint m_depthTextureID;                                                    // Depth attachment texture identifier
    GLuint m_vertexArrayID;                                                     // Vertex Array Object identifier

    std::chrono::steady_clock::time_point lastFrameTime = std::chrono::steady_clock::now(); // Frame timing for delta calculations

#if defined(_DEBUG_OPENGLRENDERER_) && defined(_DEBUG)
    void TestDrawTriangle();                                                // Used to test pipeline functionality only!
    void SetDebugMode(int mode);                                            // Set OpenGL debug output mode
#endif

    // Override all pure virtual functions from the base class Renderer
    void Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance) override;   // Initialize OpenGL renderer with platform window
    bool StartRendererThreads();                                               // Start rendering and loader threads
    void RenderFrame() override;                                                // Main rendering loop function
    void LoaderTaskThread() override;                                           // Asset loading thread function
    void Cleanup() override;                                                    // Cleanup all OpenGL resources

    // Our function and procedure definitions for this class.
    bool LoadTexture(int textureId, const std::wstring& filename, bool is2D);   // Load texture from file into OpenGL
    bool LoadAllKnownTextures();                                                // Load all predefined textures
    bool Place2DBlitObjectToQueue(BlitObj2DIndexType iIndex, BlitPhaseLevel BlitPhaseLvl, BlitObj2DType objType, BlitObj2DDetails objDetails, CanBlitType BlitType); // Add 2D object to rendering queue

    // Draws a single X x Y sized pixel at the specified position with the given RGBA color.
    void Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color) override; // Render colored pixel using OpenGL

    bool Resize(uint32_t width, uint32_t height) override;                      // Resize OpenGL viewport and framebuffers
    void WaitForGPUToFinish();                                                  // Wait for all OpenGL commands to complete
    void UnloadTexture(int textureId, bool is2D);                               // Unload texture from OpenGL memory
    void Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY);               // Render 2D object at position
    void Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight); // Render 2D object scaled to size
    void Blit2DObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY); // Render 2D object with texture offset
    void Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY); // Render wrapped 2D object with offset
    void Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor); // Render 2D object with centered zoom crop
    void Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha);   // Render 2D object scaled to rect with custom opacity
    void Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY); // Blit one tile from a tileset atlas image
    void Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection); // Render 2D object scaled to rect with horizontally wrapped/scrolled content
    void Clear2DBlitQueue();                                                    // Clear all objects from 2D rendering queue
    void ResumeLoader(bool isResizing = false) override;                        // Resume asset loading thread

    // Video Frame Rendering.
    void DrawVideoFrame(const Vector2& position, const Vector2& size, const MyColor& tintColor, GLuint textureID); // Render video frame texture

    // GuiManager Render functions.
    void DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool bold = false) override; // Render centered text

    // 2D clip rect — scissors all rendering to the specified screen rectangle.
    void PushClipRect(float x, float y, float w, float h) override;
    void PopClipRect() override;

    // Helper Functions
    bool SetFullScreen(void) override;                                          // Set display to fullscreen mode
    bool SetFullExclusive(uint32_t width, uint32_t height) override;            // Set exclusive fullscreen with specific resolution
    bool SetFullExclusive(uint32_t width, uint32_t height, int refreshHz);
    bool SetWindowedScreen(void) override;                                      // Set display to windowed mode
    bool SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz) override;
    bool SetDisplayMode() override;

    // Base class overrides
    void DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) override; // Render filled rectangle
    void DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled = true) override;
    void DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                    const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    void DrawFilledPolygon(const Vector2* points, int count, const MyColor& color) override;
    // BATCHED 2D (see "Batched 2D stream" below): these queue their triangles instead of drawing one at a time.
    void DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color) override;
    void DrawLine(float startX, float startY, float endX, float endY, const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    void DrawCornerCut(float startX, float startY, float endX, float endY, const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    void Flush2D() override;                                                    // draw everything queued and leave 2D state (see Renderer::Flush2D)
    void DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) override; // Render text string
    void DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) override; // Render text in bounds
    void DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, const std::wstring& fontName); // Render text with specific font
    void DrawMyTextStyled(const std::wstring& text, const Vector2& position, const MyColor& color, const TextRenderStyle& style) override; // Render text with full font style attributes

    bool DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1) override;
    bool LoadSlotImage(int slot, const std::wstring& assetName) override;
    bool BeginInset(float x, float y, float scaleX, float scaleY) override;
    void EndInset() override;
    void DrawTexture(int textureId, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) override; // Render textured quad
    void RendererName(std::string sThisName) override;                          // Set renderer identification name

    float GetCharacterWidth(wchar_t character, float FontSize) override;        // Calculate character width for text layout
    float GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName); // Calculate character width with specific font
    float GetCharacterWidth(wchar_t character, float FontSize, bool bold) override; // Calculate character width (bold-aware)
    float CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth) override; // Calculate total text width
    float CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) override; // Calculate text height

    // Device accessors — OpenGL has no DX device/context/swapchain equivalents
    void* GetDevice()        override { return nullptr; }
    void* GetDeviceContext() override { return nullptr; }
    void* GetSwapChain()     override { return nullptr; }

    // Returns the linked 3D shader program ID (needed by Models.cpp SetupModelForRendering)
    GLuint GetBuiltin3DShaderID() const { return m_3dShaderProgram.programID; }

    // Cached uniform locations for the built-in 3D shader — public so OpenGLRenderFrame.cpp
    // static helpers can access them without a friend declaration.
    // Cached uniform locations for the 2D overlay shader (queried once at LoadShaders)
    struct CachedUniforms2D {
        GLint uOrtho  = -1;
        GLint uColor  = -1;
        GLint uUseTex = -1;
        GLint uTex    = -1;
    };
    CachedUniforms2D m_uniforms2D;

    // Cached ortho matrix — recomputed only when screen dimensions change
    float m_cachedOrthoW  = 0.0f;
    float m_cachedOrthoH  = 0.0f;
    float m_cachedOrtho[16]{};

    // Text-texture cache — avoids per-frame GDI rasterise + GPU upload for static UI text
    struct TextCacheKey {
        std::wstring text;
        std::wstring fontName;
        float        fontSize  = 0.0f;
        uint32_t     colorPack = 0;  // RGBA packed 8-bit each
        int          cw = 0, ch = 0; // 0,0 = natural size; >0 = DrawMyTextCentered dims
        bool         bold      = false;
        bool operator==(const TextCacheKey& o) const noexcept {
            return cw == o.cw && ch == o.ch && fontSize == o.fontSize &&
                   colorPack == o.colorPack && bold == o.bold &&
                   text == o.text && fontName == o.fontName;
        }
    };
    struct TextCacheHash {
        std::size_t operator()(const TextCacheKey& k) const noexcept {
            std::size_t h = std::hash<std::wstring>{}(k.text);
            h ^= std::hash<std::wstring>{}(k.fontName) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<float>{}(k.fontSize)        + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<uint32_t>{}(k.colorPack)    + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(k.cw)                + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(k.ch)                + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<bool>{}(k.bold)             + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    struct TextCacheEntry { GLuint id = 0; int w = 0, h = 0; uint32_t lastFrame = 0; };
    std::unordered_map<TextCacheKey, TextCacheEntry, TextCacheHash> m_textCache;
    uint32_t m_textCacheFrame = 0;

    // Returns a cached (or freshly created) text texture; caller must NOT delete it.
    GLuint AcquireTextTexture(const std::wstring& text, const std::wstring& fontName,
                              float fontSize, const MyColor& color, int& outW, int& outH,
                              int cw = 0, int ch = 0, bool bold = false);
    // Rasterise a centered text bitmap (extracted from DrawMyTextCentered)
    GLuint RenderTextCenteredToTexture(const std::wstring& text, float fontSize,
                                       const MyColor& color, int cw, int ch,
                                       int& outW, int& outH, bool bold = false);
    void   EvictStaleTextCache();   // Called once per frame from RenderFrame
    void   FlushTextCache();        // Called from Cleanup — deletes all GL textures

    struct CachedUniforms3D {
        GLint uModel         = -1;
        GLint uView          = -1;
        GLint uProjection    = -1;
        GLint uViewPos       = -1;
        GLint uAlpha         = -1;
        GLint uLightCount    = -1;
        GLint uDiffuse       = -1;
        GLint uNormalMap     = -1;
        GLint uHasDiffuse    = -1;
        GLint uHasNormalMap  = -1;
        GLint uGlossMap      = -1;
        GLint uEmissiveMap   = -1;
        GLint uHasGlossMap   = -1;
        GLint uHasEmissiveMap= -1;
        GLint uMetallic      = -1;
        GLint uRoughness     = -1;
        GLint uNormalScale   = -1;
        GLint uKd            = -1;
        GLint uKa            = -1;
        GLint uKs            = -1;
        GLint uNs            = -1;
        GLint uEmissiveFactor= -1;
        GLint uEmissiveStr   = -1;
        GLint uLightDir      = -1;
        GLint uLightColor    = -1;
        GLint uAmbient       = -1;
        // Scene reflections for the embedded fallback shader (k_3dFragGLSL)
        GLint uReflParams    = -1;          // vec3: x = probe scale (0 = off), y = max mip, z = blur
        GLint uPlanarParams  = -1;          // vec4: x = planar scale (0 = off), y = distortion, zw = 1/screen size
        GLint uPlanarStrength= -1;          // float: per-model mix (0 = not a reflector)
        GLint uPlanarIndex   = -1;          // float: array layer of this reflector's plane
        GLint uPlanarPlanes  = -1;          // vec4[4]: xyz = plane normal, w = d
        struct LightLocs {
            GLint position = -1, direction = -1, color = -1, ambient = -1;
            GLint intensity = -1, range = -1, innerCone = -1, outerCone = -1;
            GLint type = -1, active = -1;
        } lights[8];
        bool populated = false;
    };
    CachedUniforms3D m_uniforms3D;

    void WaitToFinishThenPauseThread() override;                                 // Wait for GPU, then pause renderer thread

    // Make render mutex accessible to other components that need OpenGL synchronization
    static std::mutex& GetRenderMutex() { return s_renderMutex; }               // Access rendering synchronization mutex

    // Mutexes & Atomics for thread safety
    std::mutex globalMutex;                                                     // Global operation mutex
    static std::mutex s_renderMutex;                                            // Static rendering synchronization mutex
    std::atomic<bool> wasResizing{ false };                                     // Atomic flag for resize state tracking
    std::atomic<bool> GLBusy{ false };                                          // Atomic flag for OpenGL operation state

private:
    bool bHasCleanedUp = false;                                                 // Flag to prevent double cleanup
    bool m_supportsEffects = true;                                              // Flag indicating effect support capability

    // GPU capability flags — populated during Initialize(), used for adaptive quality
    UINT64 m_dedicatedVRAMMB   = 0;
    UINT64 m_sharedSystemMemMB = 0;
    bool   m_isUMA             = false;   // true for integrated/UMA architectures
    bool   m_isLowEndGPU       = false;   // true when VRAM < 2 GB or UMA

    std::string sName;                                                          // Renderer instance name
    std::chrono::steady_clock::time_point lastTime;                             // Last frame timestamp for timing
    int frameCount = 0;                                                         // Frame counter for performance metrics
    int m_renderTargetWidth  = 0;                                               // Seeded from config.resolutionWidth in Initialize(); updated from surface size thereafter
    int m_renderTargetHeight = 0;                                               // Current render target height
    int delay = 0;                                                              // Loading animation delay counter
    int loadIndex = 0;                                                          // Loading animation frame index
    int iPosX = 0;                                                              // Temporary position X coordinate
    float fps = 0.0f;                                                           // Current frames per second
    uint32_t prevWindowedWidth = 0;                                             // Previous windowed mode width
    uint32_t prevWindowedHeight = 0;                                            // Previous windowed mode height

    // Thread Lock Names
    std::string renderFrameLockName = "opengl_renderer_frame_lock";             // Render frame synchronization lock name
    std::string GLLockName = "opengl_render_lock";                              // OpenGL operation synchronization lock name

    // Our private function and procedure definitions for this class.
    bool CreateOpenGLContext(NativeWindowHandle hwnd);                           // Create platform-specific OpenGL context
#if defined(_WIN32) || defined(_WIN64)
    int  FindMultisamplePixelFormat(HDC realDC, const PIXELFORMATDESCRIPTOR& basePfd); // WGL: multisampled pixel format for the Video MSAA settings (0 = none)
#endif
    int  m_msaaSampleCount = 1;                                                 // Samples of the window's pixel format (1 = MSAA off / unavailable)
    bool InitializeOpenGLExtensions();                                          // Initialize OpenGL extensions and function pointers
    void CreateFramebufferObjects();                                            // Create OpenGL framebuffer objects
    void SetupViewport();                                                       // Setup OpenGL viewport configuration
    void SetupRenderStates();                                                   // Setup OpenGL rendering pipeline states
    void LoadShaders();                                                          // Load and compile OpenGL shaders
    void UpdateUniformBuffers();                                                // Update OpenGL uniform buffer objects
    void CleanupTextures();                                                     // Cleanup all OpenGL texture resources
    Vector4 ConvertColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a);          // Convert color format for OpenGL
    inline void ThrowError(const std::string& message);                         // Error handling and logging function

    // Display mode transition helpers
    void OnBeforeResizeOrModeChange();
    void OnAfterResizeOrModeChange(int width, int height, DisplayMode mode);
#if defined(_WIN32) || defined(_WIN64)
    void EnforceFullscreenWindowPlacement(int left, int top, int width, int height, const wchar_t* phase);
#endif

    // Shadow mapping (shared planner in Lights.h)
    // t8 = directional depth map (unit 8), t9 = spot/point depth array (unit 9), binding 6 = ShadowBufferData.
    bool CreateShadowResourcesGL();                                             // Called from LoadShaders() (render context)
    void ReleaseShadowResourcesGL();                                            // Called from Cleanup()
    void RenderShadowPassGL(const std::vector<LightStruct>& lights);            // Depth passes + UBO upload + unit 8/9 binding

    GLuint          m_shadowFBO           = 0;                                  // Depth-only FBO, re-attached per view
    GLuint          m_shadowDirTex        = 0;                                  // GL_TEXTURE_2D       DEPTH_COMPONENT32F
    GLuint          m_shadowLocalTex      = 0;                                  // GL_TEXTURE_2D_ARRAY DEPTH_COMPONENT32F
    GLuint          m_shadowProgram       = 0;                                  // Depth-only program
    GLint           m_shadowLocWorldLVP   = -1;                                 // uniform mat4 uWorldLightVP
    GLint           m_shadowLocScale      = -1;                                 // uniform vec3 uScale
    int             m_shadowDirSize       = 0;
    int             m_shadowLocalSize     = 0;
    bool            m_shadowResourcesReady = false;
    ShadowFrameData m_shadowFrame;
    std::vector<ShadowCaster> m_shadowCasters;
    std::vector<int>          m_shadowCasterModels;                             // scene_models[] index per caster

    // Scene reflections (shared probe builder in Lights.h): unit 10 = scene probe cube map.
    // The texture is created lazily on the first upload, at the probe's size.
    void UpdateReflectionProbeGL(const std::vector<LightStruct>& lights, float deltaTime);  // Rebuild + upload + bind unit 10
    void ReleaseReflectionResourcesGL();                                                    // Called from Cleanup()
    ReflectionProbe m_reflProbe;

    // Live scene capture (see "Live scene capture" in Lights.h): the capture cube is the sky cube with the real
    // scene drawn over it, one face per frame; unit 10 switches to it after the first full cycle.
    bool CreateCaptureResourcesGL();                                            // Lazy, at the sky probe's size
    void ReleaseCaptureResourcesGL();
    GLuint          m_capTex      = 0;                                          // GL_TEXTURE_CUBE_MAP RGBA8 with mip chain
    GLuint          m_capFBO      = 0;                                          // Draw target (face attached per capture)
    GLuint          m_capReadFBO  = 0;                                          // Blit source (sky face)
    GLuint          m_capDepthRB  = 0;
    bool            m_capFailed   = false;

    // Planar reflections (shared planner in Lights.h): unit 11 = mirror render of the scene.
    // The FBO is created lazily when a reflector model exists, at the config planarQuality size.
    bool CreatePlanarResourcesGL();                                             // Render (GL context) thread
    void PlanarPlanGL();                                                        // Registers reflector planes + decides active (BEFORE RenderShadowPassGL / b6)
    void ReleasePlanarResourcesGL();                                            // Called from Cleanup()

    // ---- Render Angle (RenderAngle.h).  Nothing here exists at angle 0 (frame draws to framebuffer 0 as before). ----
    // While an angle is latched the whole frame draws into m_angleFBO (canvas = window size, axes swapped at 90 / 270)
    // and PresentRenderAngleGL() rotates it into framebuffer 0 before capture + swap.  iOrigWidth / iOrigHeight report
    // the canvas; m_anglePhysW / H keep the real drawable size.
    int             m_angle         = 0;                                        // latched in Initialize(): 0..3
    GLuint          m_angleFBO      = 0;
    GLuint          m_angleTex      = 0;                                        // RGBA8 canvas colour
    GLuint          m_angleDepthRB  = 0;                                        // DEPTH24_STENCIL8 canvas depth
    GLuint          m_angleProg     = 0;                                        // rotate copy (angle baked in)
    GLint           m_angleRectLoc  = -1;                                       // uRect uniform of the present program (base-resolution picture rectangle)
    GLuint          m_angleVAO      = 0;                                        // empty VAO (core profile needs one bound)
    int             m_angleCanvasW  = 0, m_angleCanvasH = 0;
    int             m_anglePhysW    = 0, m_anglePhysH   = 0;
    GLuint MainFramebufferGL() const { return m_angleFBO; }                   // "framebuffer 0" of the main pass (0 at angle 0)
    void   SyncRenderAngleGL();                                                // top of frame: canvas size / FBO / iOrig / camera
    void   PresentRenderAngleGL();                                             // canvas -> framebuffer 0, rotated
    void   ReleaseRenderAngleGL();                                             // Called from Cleanup()
    GLuint          m_planarFBO   = 0;
    GLuint          m_planarTex   = 0;                                          // GL_TEXTURE_2D_ARRAY RGBA8, MAX_PLANAR_PLANES layers
    GLuint          m_planarDepthRB = 0;                                        // DEPTH_COMPONENT24 renderbuffer
    int             m_planarW     = 0;
    int             m_planarH     = 0;
    bool            m_planarFailed = false;
    GLuint          m_reflTex             = 0;                                  // GL_TEXTURE_CUBE_MAP RGBA8 with mip chain
    uint64_t        m_reflUploadedVersion = 0;

    // Scene rendering helpers (called from OpenGLRenderFrame.cpp)
    inline void RenderGamePlay(float deltaTime);                                // Render 3D gameplay scene
    inline void RenderIntroMovie();                                             // Render intro movie frame
    void        RenderBackgroundImage();                                        // Render 2D background before any 3D

    // OpenGL-specific helper functions
    GLuint CompileShader(const std::string& source, GLenum shaderType);         // Compile individual OpenGL shader
    GLuint CreateShaderProgram(const std::string& vertexSource, const std::string& fragmentSource); // Create complete shader program
    bool CheckOpenGLError(const std::string& operation);                        // Check for OpenGL errors
    void SetupPlatformSpecificContext();                                        // Setup platform-specific OpenGL context
    void CleanupPlatformSpecificContext();                                      // Cleanup platform-specific OpenGL context

    // Platform helpers — implemented per-platform in windows/linux/android-opengl-render.cpp
    // (platform split, 24 Nov 2026). The shared code calls these; each platform file defines
    // its own version. No platform guards are needed inside the per-platform files.
    void InitPlatformTextBackend();                                             // GDI+ startup (Windows); no-op elsewhere
    void DetectPlatformGPUCaps();                                               // DXGI VRAM detection (Windows); no-op elsewhere
    void ShutdownPlatformTextBackend();                                         // GDI+ shutdown (Windows); no-op elsewhere
    void RestorePlatformDisplayMode();                                          // Exclusive-fullscreen display restore (Windows); no-op elsewhere
    void ReleasePlatformContext();                                              // Unbind the GL context from the calling thread
    bool LoadTextureFromFilePlatform(const std::wstring& filename, bool is2D, OpenGLTexture& slot); // Decode + upload one texture (per-platform backend)
    bool HasPlatformGLContext() const;                                          // True when this platform's GL context exists
    bool MakePlatformContextCurrent();                                          // Make the GL context current on this thread
    void RebindPlatformContext();                                               // Unbind + rebind the GL context (render thread)
    void PresentPlatformFrame();                                                // Present the frame (SwapBuffers / glXSwapBuffers / eglSwapBuffers)
    void DrawIntroMovieFrame();                                                 // Intro-movie frame upload + display (Windows); no-op elsewhere
    // Small GL helpers factored out of shared functions (platform split, 24 Nov 2026; Phase D EGL work):
    // the desktop enums they use (GL_LINE_SMOOTH, GL_MULTISAMPLE, GL_CLAMP_TO_BORDER, glDrawBuffer) do not
    // exist in OpenGL ES, so the shared code calls these instead of the GL calls directly.
    void SetPlatformLineSmoothing(bool enable);                                 // GL_LINE_SMOOTH on/off (desktop); no-op on Android (ES has no line smoothing — lines are aliased)
    void SetPlatformMultisampling(bool enable);                                 // GL_MULTISAMPLE on/off (desktop); no-op on Android (MSAA is an EGL config property, chosen at context creation)
    void SetupPlatformShadowTextureParams(GLenum target, const float border[4]); // Shadow-map wrap + border colour (desktop: CLAMP_TO_BORDER so out-of-range lookups read as lit; Android: CLAMP_TO_EDGE — border clamp is ES 3.2 only, and the context is ES 3.1)
    void SetPlatformDrawBufferNone();                                           // Depth-only FBO: glDrawBuffer(GL_NONE) (desktop); glDrawBuffers(1, {GL_NONE}) on Android (no glDrawBuffer in ES)

    // 2D rendering helpers
    void Render2DQuad(GLuint textureID, int x, int y, int w, int h,
                      int srcX, int srcY, int srcW, int srcH,
                      const MyColor& tint, bool wrap,
                      int texW = 0, int texH = 0);                              // Internal 2D textured quad renderer; texW / texH = the texture's size when the caller knows it (skips a driver query), 0 = ask GL
    void Render2DQuadUV(GLuint textureID, int x, int y, int w, int h,
                        float u0, float v0, float u1, float v1,
                        const MyColor& tint, bool wrap = false);                // Internal 2D textured quad renderer (sub-pixel float UV)

    // ---- BATCHED 2D STREAM (critical OpenGL optimisation, 3 Dec 2026) -------------------------------------------------------------------------------------
    // The vector games draw tens of thousands of polygons, lines and rectangles a frame.  Drawn one GL call each (with the program, the uniforms and five
    // state changes re-issued every time, and a line rasterised as up to 256 one-quad draws) OpenGL spent 50-130 ms a frame on 2D alone.  Now every 2D
    // primitive - solid or textured - is appended to ONE CPU vertex stream (position, UV and an RGBA colour per vertex, so changing colour costs nothing)
    // and the stream is drawn with a single glDrawArrays when something forces it out:
    //   * the texture or its wrap mode changes (the key of the current run: texture 0 = solid colour),
    //   * a clip rect is pushed / popped, the 3D pass starts, FXManager draws a full-screen quad (Flush2D), the frame is captured / presented,
    //   * a queued texture is about to be deleted, re-uploaded or re-filtered, or the stream is full (kBatch2DMaxVerts).
    // Painter's order is exact: the stream is one ordered list and every break flushes what came before.  The 2D state (program, blend on, depth and
    // culling off) is entered once and kept until Leave2DState(), instead of being set and restored around every quad.
    // Anti-aliasing with AA on and MSAA off keeps its smoothed one-pixel polygon outlines: they are queued as GL_LINES and drawn right after the fills of
    // the same polygon call (same colour, so the order inside one call does not matter).
    struct Batch2DVertex { float x, y, u, v; uint32_t rgba; };                  // 20 bytes; rgba bytes in memory: R, G, B, A (normalised GL_UNSIGNED_BYTE x 4)
    static constexpr size_t kBatch2DMaxVerts = size_t(1) << 16;                 // 65,536 vertices (1.25 MB) per upload; a full stream flushes itself
    std::vector<Batch2DVertex> m_b2dTris;                                       // GL_TRIANGLES of the current run
    std::vector<Batch2DVertex> m_b2dLines;                                      // GL_LINES (AA polygon outlines) of the current run, drawn after the triangles
    GLuint   m_b2dProgram = 0, m_b2dVAO = 0, m_b2dVBO = 0;                      // the batch shader (k_b2dVertGLSL / k_b2dFragGLSL) and its vertex layout
    GLint    m_b2dLocOrtho = -1, m_b2dLocUseTex = -1, m_b2dLocTex = -1;
    bool     m_b2dReady = false;                                                // false: shader failed to link - every call falls back to the immediate paths
    GLuint   m_b2dTex = 0;                                                      // key of the current run: texture (0 = solid)...
    bool     m_b2dWrap = false;                                                 // ...and its wrap mode (GL_REPEAT when true)
    int      m_b2dUseTexUploaded = -1;                                          // last uUseTex value sent (-1 = unknown)
    uint32_t m_orthoVersion = 1;                                                // bumped whenever m_cachedOrtho is rebuilt...
    uint32_t m_b2dOrthoUploaded = 0, m_2dOrthoUploaded = 0;                     // ...so each program uploads the matrix only after a resize
    bool     m_2dStateActive = false;                                           // 2D state entered (depth / cull off, blend on)
    GLuint   m_2dBoundProgram = 0, m_2dBoundVAO = 0;                            // what Enter2DState / the draws last bound while in 2D state

    bool CreateBatch2DResources();                                              // compile the batch shader + VAO / VBO (LoadShaders); false = fall back
    void ReleaseBatch2DResources();
    bool UpdateCachedOrtho();                                                   // (re)build m_cachedOrtho for the render target; false when it has no size
    void Enter2DState(GLuint program);                                          // depth / cull off, blend on, program bound - only what is not already set
    void Leave2DState();                                                        // back to the 3D defaults (depth / cull on, program / VAO / texture 0)
    void FlushBatch2D();                                                        // draw the queued run (stays in 2D state)
    void Reset2DFrameState();                                                   // frame start: drop anything left from an aborted frame, forget bound state
    void Batch2DKey(GLuint tex, bool wrap);                                     // start (or continue) a run with this texture / wrap mode
    void Batch2DReserve(size_t verts);                                          // flush first if `verts` more would not fit
    void Batch2DTri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba);                    // one solid triangle
    void Batch2DQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t rgba); // axis-aligned rect as two triangles
    void Batch2DFan(const Vector2* p, int n, uint32_t rgba);                    // convex polygon as a triangle fan (n - 2 triangles)
    void Batch2DOutline(const Vector2* p, int n, uint32_t rgba);                // closed outline as GL_LINES pairs (AA)
    void Batch2DThickSegment(float x0, float y0, float x1, float y1, float width, uint32_t rgba);                  // oriented quad, square caps (joins close)
    void DrawFilledPolygonImmediate(const Vector2* points, int count, const MyColor& color);                       // the old one-call path (shader fallback)
    static uint32_t PackRGBA(const MyColor& c) { return uint32_t(c.r) | (uint32_t(c.g) << 8) | (uint32_t(c.b) << 16) | (uint32_t(c.a) << 24); }

    // Text rendering (GDI-to-texture on Windows)
    GLuint RenderTextToTexture(const std::wstring& text, const std::wstring& fontName,
                               float fontSize, const MyColor& color,
                               int& outW, int& outH);                           // Rasterise text via GDI, upload as GL texture

    // Our private OpenGL resource management
    std::atomic<bool> playing{ false };                                         // Atomic flag for playback state

    // Additional shader programs
    OpenGLShaderProgram m_2dShaderProgram{};                                    // 2D quad rendering shader (texture + color)
    OpenGLShaderProgram m_3dShaderProgram{};                                    // 3D model rendering shader (Phong/Lambert)


    // 2D rendering VAO / VBO
    GLuint m_2dVAO = 0;                                                         // Vertex Array Object for 2D quads
    GLuint m_2dVBO = 0;                                                         // Vertex Buffer Object for 2D quads

    // GDI+ token (Windows text / image loading)
    ULONG_PTR m_gdiplusToken = 0;                                               // GDI+ initialisation token

#if defined(PLATFORM_WINDOWS)
    HGLRC m_loaderGLContext = nullptr;                                          // Shared WGL context for loader-thread texture uploads
#elif defined(PLATFORM_LINUX)
    GLXContext m_loaderGLContext = nullptr;                                     // Shared GLX context for loader-thread texture uploads (Linux mirror of the WGL loader context)
#elif defined(PLATFORM_ANDROID)
    EGLContext m_loaderGLContext = EGL_NO_CONTEXT;                              // Shared EGL context for loader-thread texture uploads (Android mirror of the WGL/GLX loader context; created in android-opengl-render.cpp::CreateOpenGLContext, current on the 1x1 pbuffer surface)
#endif

    // Mutexes for thread safety
    static std::mutex s_loaderMutex;                                            // Static mutex for loader thread synchronization

    // Exclusive fullscreen tracking and display mode helpers
    #if defined(_WIN32) || defined(_WIN64)
        bool    m_isExclusiveFullscreen = false;                                // True while in exclusive fullscreen (ChangeDisplaySettings)
        DEVMODE m_originalDesktopMode   = {};                                   // Desktop mode captured before entering exclusive fullscreen

        // SavedWindowState — captured before entering borderless/exclusive fullscreen,
        // restored when returning to windowed mode via SetWindowedScreen().
        struct SavedWindowState {
            DWORD style{};
            DWORD exStyle{};
            RECT  rect{};
            bool  valid = false;
        };
        SavedWindowState m_savedWindowState;
        std::wstring     m_exclusiveMonitorDevice;                              // Device name (e.g. L"\\\\.\\DISPLAY1") for ChangeDisplaySettingsEx restore
        int              m_exclusiveMonitorLeft = 0;                            // Monitor virtual-desktop left edge saved before ChangeDisplaySettingsEx
        int              m_exclusiveMonitorTop  = 0;                            // Monitor virtual-desktop top edge saved before ChangeDisplaySettingsEx
    #endif
    std::atomic<bool> m_pendingContextRebind{false};                            // Set after SetWindowPos to force WGL unbind+rebind on render thread
};

// We must do this so that our renderers know of our global reference
// and for type casting to the desired interface we intend to use.
extern std::shared_ptr<Renderer> renderer;                                     // Global renderer interface pointer
// Other main base external references.
extern Debug debug;                                                             // Global debug logging system

extern std::atomic<bool> bResizeInProgress;                                    // Prevents multiple resize operations
extern std::atomic<bool> bFullScreenTransition;                                // Prevents handling during fullscreen transitions

#endif // #if defined(__USE_OPENGL__)
