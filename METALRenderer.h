#pragma once

//-------------------------------------------------------------------------------------------------
// METALRenderer.h - Metal renderer for macOS / iOS (Apple platform)
//
// Shared core, pure C++17 + vendored metal-cpp.  No AppKit/UIKit here —
// the platform side (window, CAMetalLayer, input, CoreText) lives in
// AppleApp.mm and macos/ios-metal-render.cpp and talks to this core through
// void* opaque handles, mirroring the Vulkan split (VULKAN_Renderer.* +
// linux/android-vulkan-render.cpp).
//
// Swapchain: CAMetalLayer (no recreation on resize — drawableSize only).
// 3 frames in flight, maximumFrameLatency = 3.  The renderer thread owns
// the loop (FramePacer); RenderFrame() is NEVER driven from CVDisplayLink
// or CADisplayLink.  60 fps target (config.myConfig.vectorTargetFps).
//
// Shaders: runtime-MSL-compile-first (design §4.4 option 1).  The build
// pre-compiles each .metal file to a same-named .metallib beside the
// executable when Xcode is present (Metal/CMakeLists.txt shader step);
// at runtime the library is loaded from the .metallib first and the
// shipped .metal source (Assets/Shaders/) is compiled with
// newLibrary: only when no .metallib is found.
//
// Bindings mirror the Vulkan 3D pipeline (VULKAN_Renderer.cpp inline GLSL):
//   vertex   buffer(0) = vertex data (vertex descriptor, bufferIndex 0)
//   vertex   buffer(1) = TransformUBO (model/view/proj/camPos/scale, 224 B)
//   vertex   buffer(2) = MaterialUBO (96 B, same float layout as the GLSL
//                        MaterialUBO — per-frame float patches at [11] [19]
//                        [20] are emissiveStrength / planarStrength /
//                        planarIndex, exactly like Vulkan)
//   fragment buffer(0) = GlobalLightBuffer (set=2 binding=0)
//   fragment buffer(1) = ShadowBufferData  (set=2 binding=1, 2368 B)
//   fragment buffer(2) = TransformUBO (camPos.w = receiveShadows)
//   fragment buffer(3) = MaterialUBO (96 B)
//   — vertex and fragment [[buffer]] indices are separate tables on Metal,
//   so the TransformUBO / MaterialUBO are bound in BOTH tables.
//   fragment texture(0..5) = diffuse / normal / ORM / AO / gloss / emissive
//   fragment texture(6) = directional shadow map (depth compare)
//   fragment texture(7) = local shadow array (depth compare)
//   fragment texture(8) = scene reflection probe cube
//   fragment texture(9) = planar mirror map
//   fragment sampler(0) = linear (maps/probe/planar), (1) = shadow compare
// 2D quad pipeline: vertex buffer(0) = quad vertices (descriptor),
// vertex buffer(1) = 7-float push (screenSize/position/size/opacity,
// same order as the Vulkan 2D push constants), fragment texture(0).
//
// Deployment floor: macOS 12 / iOS 15 (Daniel, 2 Dec 2026). No MTL4 APIs.
// Recording: no Apple backend at this HEAD (StartRecording returns false via
// the no-backend fallback), so no drawable is captured.  The 60 fps gate IS
// implemented — RecordingGate::Update once per frame in METAL_RenderFrame.cpp
// plus the gate check at its RECORDING GATE site after commit() — so a future
// backend is gated from birth (METAL_DESIGN.md §8, 2 Dec 2026).
//-------------------------------------------------------------------------------------------------

#include "Renderer.h"
#include "FramePacer.h"
#include "Lights.h"
#include "ConstantBuffer.h"

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

#ifdef __USE_METAL__

class Model;
struct ModelInfo;
class Texture;

// Shared engine singletons (defined in main.cpp) — declared here so every
// Metal TU sees the same declarations (METALRenderer.cpp used to carry its
// own file-local block; METAL_RenderFrame.cpp had none, so the same names
// were undeclared there).  Declarations only, never definitions.
class FXManager;
class LightsManager;
class MoviePlayer;
class ScreenRecorder;
extern LightsManager lightsManager;
extern MoviePlayer moviePlayer;
extern ScreenRecorder screenRecorder;
extern FXManager fxManager;

// 3 frames in flight — matches the CAMetalLayer maximumFrameLatency and
// the Vulkan VK_MAX_FRAMES_IN_FLIGHT triple-buffering.
constexpr int METAL_MAX_FRAMES_IN_FLIGHT = 3;

// Native 2D blit queue capacity — mirrors kLinuxBlitMaxQuads (16384).
constexpr int kMetalBlitMaxQuads = 16384;

// Text cache — mirrors OpenGLRenderer's AcquireTextTexture: 256 entries,
// stale entries evicted every 60 frames after 120 frames unused.
constexpr int kMetalTextCacheMaxEntries = 256;
constexpr uint32_t kMetalTextCacheEvictEveryFrames = 60;
constexpr uint32_t kMetalTextCacheStaleFrames = 120;

// Shadow map resolutions from config (shadowQuality 0=1024/512,
// 1=2048/1024, 2=4096/2048) — ShadowDirMapSizeFromConfig() /
// ShadowLocalMapSizeFromConfig() in Lights.h.
constexpr int kMetalPlanarQualityW[3] = { 640, 960, 1280 };
constexpr int kMetalPlanarQualityH[3] = { 360, 540, 720 };

// 256-byte alignment for Metal uniform buffers (shared by METALRenderer.cpp
// and METALModels.cpp — lives here so both TUs use the same definition).
constexpr size_t MetalAlignUp(size_t value, size_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// Per-model transform UBO — byte-identical to VKCameraUBO (224 B):
// model(64) + view(64) + proj(64) + camPos(16) + scale(16).
// camPos.w = receiveShadows flag (fragment shader).
struct alignas(16) MetalCameraUBO
{
    float model[16];
    float view[16];
    float proj[16];
    float camPos[4];
    float scale[4];
};
static_assert(sizeof(MetalCameraUBO) == 224, "MetalCameraUBO must be 224 bytes (VKCameraUBO layout)");

// Per-model material UBO — byte-identical to the Vulkan GLSL MaterialUBO
// (96 B, 24 floats).  The FBX/GLTF upload writes it wholesale; the frame
// loop patches float [11] emissiveStrength, [19] planarStrength and
// [20] planarIndex exactly like Vulkan (DrawModelsVK).
struct alignas(16) MetalMaterialUBO
{
    float Kd[3];       float metallic;
    float Ka[3];       float roughness;
    float emissive[3]; float emissiveStrength;
    float normalScale; float useNormal;  float useORM;        float useAO;
    float useDiffuseMap; float useGlossMap; float useEmissiveMap; float planarStrength;
    float planarIndex;   float _pm1;         float _pm2;          float _pm3;
};
static_assert(sizeof(MetalMaterialUBO) == 96, "MetalMaterialUBO must be 96 bytes (Vulkan MaterialUBO layout)");

// 3D vertex — mirrors VkVertex3D (pos/normal/uv/tangent, 44 B, no padding;
// the vertex descriptor carries explicit formats/offsets).
struct MetalVertex3D
{
    float x, y, z;
    float nx, ny, nz;
    float u, v;
    float tx, ty, tz;
};
static_assert(sizeof(MetalVertex3D) == 44, "MetalVertex3D must be 44 bytes (VkVertex3D layout)");

// 2D quad vertex — unit quad (0..1), UVs baked per vertex, colour + opacity.
struct MetalQuadVertex
{
    float px, py;           // unit-quad position (0..1)
    float u, v;             // texture UV
    float r, g, b, a;       // vertex colour (premultiplied by opacity at enqueue)
};

// 2D push constants — same 7-float order as the Vulkan 2D push constants.
struct Metal2DPush
{
    float screenW, screenH;
    float posX, posY;
    float sizeW, sizeH;
    float opacity;
};

// One queued native 2D blit — mirrors LinuxBlitQuad.  The texture is the
// resolved MTL::Texture* (void*); the queue is replayed twice per frame
// (background before 3D, foreground after the overlay composite).
struct MetalBlitQuad
{
    void* texture = nullptr;    // MTL::Texture* (m_textures2D slot or text-cache texture)
    float dx = 0.0f, dy = 0.0f, dw = 0.0f, dh = 0.0f;   // destination rect, pixels
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;   // source UV rect
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;       // tint (0..1)
    bool  background = false;   // true = replay before 3D, false = replay after overlay
    bool  warped = false;       // true = corners below (TL, TR, BL, BR) in pixels; the rect is then 0,0,1,1
    float px[4] = {}, py[4] = {};
};

// One GPU texture slot — mirrors VulkanTexture (texture + sampler are
// MTL::Texture* / MTL::SamplerState* behind void*).
struct MetalTexture
{
    void* texture = nullptr;    // MTL::Texture*
    uint32_t width  = 0;
    uint32_t height = 0;
    bool isValid = false;
};

// Per-frame transient state.  Uniform buffers are persistent and
// triple-buffered (one slot per frame in flight); the command buffer,
// render-pass descriptor and drawable are per-frame transient.
struct MetalFrameData
{
    void* commandBuffer       = nullptr;    // MTL::CommandBuffer* (transient)
    void* renderPassDescriptor = nullptr;   // MTL::RenderPassDescriptor* (transient)
    void* drawable            = nullptr;    // CA::MetalDrawable* (transient)
    void* uniformBuffer       = nullptr;    // MTL::Buffer* — 256 B x (1 + MAX_PLANAR_PLANES + 6) slots
    void* uniformBufferMapped = nullptr;    // contents() pointer (shared storage)
    void* lightBuffer         = nullptr;    // MTL::Buffer* — GlobalLightBuffer, one per frame
    void* lightBufferMapped   = nullptr;
    void* shadowBuffer        = nullptr;    // MTL::Buffer* — ShadowBufferData, one per frame
    void* shadowBufferMapped  = nullptr;
    void* shadowBufferMirror  = nullptr;    // MTL::Buffer* — ShadowBufferData with planarParams[0] = 0 (mirror/capture passes)
    void* shadowBufferMirrorMapped = nullptr;
    void* blitVertexBuffer    = nullptr;    // MTL::Buffer* — dynamic quad vertices for this frame
    void* blitVertexBufferMapped = nullptr;
    uint32_t blitVertexCapacity = 0;        // vertices allocated
};

// 8-frame weighted-average delta smoothing — mirrors VKDeltaTimeSmoothing.
class MetalDeltaTimeSmoothing
{
    static constexpr int   HISTORY_SIZE      = 8;
    static constexpr float MAX_DELTA_VARIANCE = 0.004f;
    float deltaHistory[HISTORY_SIZE];
    int   historyIndex     = 0;
    float smoothedDelta    = 0.0f;
    float frameTargetTime  = 1.0f / 60.0f;
    float accumulatedError = 0.0f;
    bool  isInitialized    = false;

public:
    MetalDeltaTimeSmoothing()
    {
        for (int i = 0; i < HISTORY_SIZE; ++i) deltaHistory[i] = frameTargetTime;
    }
    float ProcessDelta(float rawDelta, float targetFps);
};

// One cached rasterised text texture — mirrors the OpenGL text cache.
struct MetalTextCacheEntry
{
    std::wstring text;
    std::wstring fontName;
    float fontSize = 0.0f;
    bool  bold = false;
    MetalTexture texture;
    uint32_t lastUsedFrame = 0;
};

// Per-model Metal GPU resources — the side table (METALModels.cpp).
// Models.h carries no Metal members (unlike the Vulkan VkBuffer arms):
// the renderer owns these buffers keyed by Model*, uploaded lazily on
// first draw and re-uploaded when the CPU vertex/index data changes.
// The entry is validated every draw against the live CPU vectors
// (pointer + size), and pruned when the model is no longer loaded.
struct MetalModelBuffers
{
    void* vertexBuffer = nullptr;   // MTL::Buffer* (MetalVertex3D array)
    void* indexBuffer  = nullptr;   // MTL::Buffer* (uint32_t array)
    void* uniformBuffer = nullptr;  // UNUSED — the per-frame fd.uniformBuffer serves all models via dynamic offsets
    void* uniformBufferMapped = nullptr;
    void* materialBuffer = nullptr; // MTL::Buffer* — MetalMaterialUBO (96 B), written every frame by DrawModelsMetal
    void* materialBufferMapped = nullptr;
    MetalTexture textures[6] = {};  // diffuse / normal / ORM / AO / gloss / emissive
    bool texturesUploaded = false;  // one texture-resolution attempt per geometry upload
    const void* verticesPtr = nullptr;  // validation: m_modelInfo.vertices.data()
    size_t verticesSize = 0;
    const void* indicesPtr = nullptr;   // validation: m_modelInfo.indices.data()
    size_t indicesSize = 0;
    bool uploaded = false;
};

class MetalRenderer : public Renderer
{
public:
    MetalRenderer();
    virtual ~MetalRenderer() override;

    // RendererName / initialisation ------------------------------------------------
    virtual void RendererName(std::string sThisName) override;
    virtual void Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance) override;
    virtual void Cleanup() override;

    // Device access — void* castable to MTL::Device* / MTL::CommandQueue* /
    // CA::MetalLayer* respectively (mirrors the Vulkan void* contract).
    virtual void* GetDevice() override;             // MTL::Device*
    virtual void* GetDeviceContext() override;      // MTL::CommandQueue*
    virtual void* GetSwapChain() override;          // CA::MetalLayer*

    // Tasking threads
    virtual void RenderFrame() override;
    virtual void LoaderTaskThread() override;
    virtual bool StartRendererThreads() override;
    virtual void ResumeLoader(bool isResizing = false) override;

    // Window / screen management
    virtual bool Resize(uint32_t width, uint32_t height) override;
    virtual bool SetFullScreen(void) override;
    virtual bool SetFullExclusive(uint32_t width, uint32_t height) override;
    virtual bool SetWindowedScreen(void) override;
    virtual bool SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz) override;
    virtual bool SetDisplayMode() override;

    // Wait & synchronisation
    virtual void WaitToFinishThenPauseThread() override;
    virtual void WaitForGPUToFinish() override;

    // 2D clip rect (base no-ops overridden — clip applies to the CPU
    // overlay rasteriser and to enqueued blit quads).
    virtual void PushClipRect(float x, float y, float w, float h) override;
    virtual void PopClipRect() override;

    // Primitive drawing (CPU overlay rasteriser — see macos/ios-metal-render.cpp
    // for the text path; the rect/circle/curve bodies live in METALRenderer.cpp)
    virtual void DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) override;
    virtual void DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled = true) override;
    virtual void DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                           const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    virtual void DrawFilledPolygon(const Vector2* points, int count, const MyColor& color) override;
    virtual void DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color) override;

    // Text + textures
    virtual void DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) override;
    virtual void DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) override;
    bool DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1) override;
    bool LoadSlotImage(int slot, const std::wstring& assetName) override;
    virtual void DrawTexture(int textureId, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) override;
    virtual void DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool bold = false) override;
    virtual void DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, const std::wstring& fontName) override;
    virtual void DrawMyTextStyled(const std::wstring& text, const Vector2& position, const MyColor& color, const TextRenderStyle& style) override;
    virtual float GetCharacterWidth(wchar_t character, float FontSize) override;
    virtual float GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName) override;
    virtual float GetCharacterWidth(wchar_t character, float FontSize, bool bold) override;
    virtual float CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth) override;
    virtual float CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) override;

    // Blitting — enqueues into the native 2D queue (replayed in RenderFrame).
    virtual void Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY) override;
    virtual void Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor) override;
    virtual void Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha) override;
    virtual void Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY) override;
    virtual void Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection) override;
    virtual void Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color) override;

    // --- Metal-specific public API (mirrors the Vulkan extras) -------------------
    bool LoadTexture(int textureId, const std::wstring& filename, bool is2D);
    bool LoadAllKnownTextures();                    // loader thread: texFilename[] -> m_textures2D[]
    void UnloadTexture(int textureId);
    bool LoadTextureFromFilePlatform(const std::wstring& filename, bool is2D, int textureId, const std::filesystem::path& fullPath);
    MetalTexture CreateTextureFromRGBA(const uint8_t* pixels, uint32_t width, uint32_t height,
                                       bool srgb = false, bool mipmapped = false);
    void DestroyMetalTexture(MetalTexture& tex);
    void ReleasePlatformTexture(int textureId);
    void* GetMetalDevice() const { return m_device; }
    void* GetMetalLayer() const { return m_metalLayer; }
    void* GetCommandQueue() const { return m_commandQueue; }
    uint32_t GetRenderTargetWidth() const { return m_renderTargetWidth; }
    uint32_t GetRenderTargetHeight() const { return m_renderTargetHeight; }
    bool IsInitialized() const { return bIsInitialized.load(); }

    // Text cache — rasterisation is per-platform (CoreText), the cache is core.
    MetalTexture AcquireTextTexture(const std::wstring& text, const std::wstring& fontName,
                                    float fontSize, bool bold, uint32_t& outWidth, uint32_t& outHeight);
    void FlushTextCache();
    void EvictStaleTextCache(uint32_t currentFrame);

    // Overlay (CPU RGBA buffer composited as a fullscreen quad after 3D).
    // RenderPlatformOverlay / UploadPlatformOverlays are CPU-side (they fill
    // the overlay buffer and upload it with replaceRegion) and take no
    // encoder; only the background composite encodes GPU work.
    void BeginPlatformOverlayDraw();
    void RenderPlatformOverlay();
    void UploadPlatformOverlays();
    void CompositePlatformBackgroundOverlay(void* encoder);
    void RenderBackgroundImage();
    bool HasPlatformOverlayTarget() const { return m_overlayTexture.isValid; }
    void CopyPlatformOverlayToStaging();
    void CopyPlatformBgOverlayToStaging();

    // Intro movie — UpdateFrame() pump + CPU-frame upload into the overlay.
    void RenderIntroMovie();

    // Frame helpers (METAL_RenderFrame.cpp)
    void RenderGamePlay(float deltaTime);
    void DrawModelsMetal(void* encoder, const glm::mat4& view, const glm::mat4& proj,
                         const glm::vec3& camPos, int mirrorPlane);
    void ReplayQueued2DBlits(void* encoder, bool background);
    void EnqueueMetalBlit(int texIndex, float dx, float dy, float dw, float dh,
                          float u0, float v0, float u1, float v1,
                          float r, float g, float b, float a);
    void EnqueueMetalBlitTexture(void* texture, float dx, float dy, float dw, float dh,
                                 float u0, float v0, float u1, float v1,
                                 float r, float g, float b, float a);

    // Shadow / planar / reflection passes (METAL_RenderFrame.cpp).
    // These take the frame's MTL::CommandBuffer* (they create their own
    // encoders) and run BEFORE the main render pass begins.
    void PlanarPlanMetal();
    void RenderShadowPassMetal(void* commandBuffer, float deltaTime);
    void RenderPlanarPassMetal(void* commandBuffer, float deltaTime);
    void RenderReflectionCaptureMetal(void* commandBuffer, float deltaTime);

    // Per-model GPU resources (METALModels.cpp — the side table)
    bool EnsureMetalModelBuffers(Model& model);
    void ReleaseMetalModelBuffers(Model& model);
    void PruneMetalModelBuffers();
    bool UploadMetalModelTextures(Model& model);
    MetalTexture UploadTexturePixels(const uint8_t* pixels, uint32_t width, uint32_t height);

    // Sampler for a model's UV wrap modes (0=REPEAT 1=CLAMP 2=MIRROR).
    void* GetSamplerForWrap(int wrapU, int wrapV);

    // Fallback 1x1 textures (white / flat normal / ORM / white AO).
    void* GetDefaultDiffuseTexture() const { return m_defaultDiffuse.texture; }
    void* GetDefaultNormalTexture() const { return m_defaultNormal.texture; }
    void* GetDefaultOrmTexture() const { return m_defaultOrm.texture; }
    void* GetDefaultAoTexture() const { return m_defaultAo.texture; }

    // 2D texture slots — read by the frame loop (background blit, overlay).
    MetalTexture m_textures2D[MAX_TEXTURE_BUFFERS] = {};
    MetalTexture m_textures3D[MAX_TEXTURE_BUFFERS_3D] = {};

    // Overlay textures (CPU buffer -> GPU).
    MetalTexture m_overlayTexture;                  // composited fullscreen after 3D
    MetalTexture m_bgOverlayTexture;                // starfield background, composited before 3D

    // The layer the renderer presents through (set by Initialize from the
    // CAMetalLayer AppleApp created for the window / view).
    void* m_metalLayer = nullptr;

protected:
    // Loader-thread serialisation — mirrors VulkanRenderer::s_loaderMutex /
    // wasResizing (the shared LoaderTaskThread body in IOLoaderThread.cpp
    // takes s_loaderMutex and clears wasResizing; the mutex itself is
    // defined in IOLoaderThread.cpp under __USE_METAL__).
    static std::mutex s_loaderMutex;
    std::atomic<bool> wasResizing{ false };

    // --- Device / queue / library / pipelines (void* = MTL::* behind) -----------
    void* m_device = nullptr;                       // MTL::Device*
    void* m_commandQueue = nullptr;                 // MTL::CommandQueue*
    void* m_library = nullptr;                      // MTL::Library* (Model2DQuad — 2D functions)
    void* m_libraryVertex = nullptr;                // MTL::Library* (ModelVertex — vertex_model + vertex_shadow)
    void* m_libraryPixel = nullptr;                 // MTL::Library* (ModelPixel — fragment_model)
    void* m_3dPipeline = nullptr;                   // MTL::RenderPipelineState*
    void* m_3dPipelineMSAA = nullptr;               // MSAA variant (nullptr when MSAA off)
    void* m_2dPipeline = nullptr;                   // MTL::RenderPipelineState*
    void* m_shadowPipeline = nullptr;               // depth-only pipeline
    void* m_depthStencilState = nullptr;            // MTL::DepthStencilState* (LESS, write on)
    void* m_depthStencilStateNoWrite = nullptr;     // depth test, no write (2D / overlay)
    void* m_depthStencilStateShadow = nullptr;      // depth test, write on (shadow pass)
    void* m_samplerLinear = nullptr;                // MTL::SamplerState* (linear, repeat)
    void* m_samplerLinearClamp = nullptr;           // linear, clamp to edge
    void* m_samplerNearest = nullptr;               // nearest, clamp (text / pixel art)
    void* m_samplerShadow = nullptr;                // compare LESS_OR_EQUAL, border = lit (1,1,1,1)
    void* m_samplerMirror = nullptr;                // linear, mirror repeat
    void* m_quadVertexBuffer = nullptr;             // MTL::Buffer* — static unit quad (0..1)
    void* m_nativeView = nullptr;                   // NSView* (macOS) / UIView* (iOS), never owned
    float m_contentScale = 1.0f;                    // backingScaleFactor (macOS) / UIScreen.scale (iOS)

    // --- Per-frame state ---------------------------------------------------------
    MetalFrameData m_frames[METAL_MAX_FRAMES_IN_FLIGHT] = {};
    uint32_t m_currentFrame = 0;
    uint32_t m_frameCounter = 0;
    void* m_currentEncoder = nullptr;               // MTL::RenderCommandEncoder* for this frame (transient)
    std::chrono::steady_clock::time_point lastFrameTime = std::chrono::steady_clock::now();
    MetalDeltaTimeSmoothing m_deltaTimeSmoothing;
    FramePacer m_pacer;
    std::mutex m_queueMutex;                        // serialises submit + present + loader uploads
    std::atomic<bool> bIsInitialized{ false };
    bool m_bHasCleanedUp = false;

    uint32_t m_renderTargetWidth = 0;
    uint32_t m_renderTargetHeight = 0;
    // Owns the renderer name string: base Renderer::sName is LPCWSTR, so
    // RendererName() points it at this member's storage (never at a
    // temporary's .c_str() — that would dangle).
    std::wstring m_rendererName;
    uint32_t m_msaaSamples = 1;                    // 1 or 4 (device support + config)
    void* m_depthTexture = nullptr;                 // MTL::Texture* (Depth32Float, shared)
    void* m_msaaColorTexture = nullptr;             // MTL::Texture* (MSAA resolve source, null when 1x)

    // ---- Render Angle (RenderAngle.h).  macOS only in practice (iOS latches 0).  With an angle latched,
    // m_renderTargetWidth / Height and iOrigWidth / iOrigHeight describe the CANVAS (portrait at 90 / 270); the main
    // pass renders into m_angleCanvas and EncodeRenderAngle() rotates it into the drawable before present.
    int      m_angle        = 0;                    // latched in Initialize(): 0..3
    uint32_t m_anglePhysW   = 0;                    // real drawable size
    uint32_t m_anglePhysH   = 0;
    void*    m_angleCanvas  = nullptr;              // MTL::Texture* BGRA8, RenderTarget | ShaderRead
    void*    m_anglePipeline = nullptr;             // MTL::RenderPipelineState* rotate copy
    void ApplyRenderAngleSize(uint32_t physW, uint32_t physH);   // physical -> m_renderTargetWidth / iOrig (canvas)
    bool CreateRenderAngleResources();                            // canvas (+ pipeline once); end of CreateDepthResources
    void EncodeRenderAngle(void* commandBuffer, void* drawableTexture);   // canvas -> drawable, rotated
    void ReleaseRenderAngleResources();                           // Cleanup()
    void ApplyRenderAngleChange();                                // LIVE change (Video tab preview): rebuild canvas / depth / overlays for the new angle

    // --- Overlay CPU buffers ------------------------------------------------------
    std::vector<uint8_t> m_overlayCpu;              // RGBA8, m_renderTargetWidth x Height
    std::vector<uint8_t> m_bgOverlayCpu;            // RGBA8 background overlay
    uint32_t m_overlayWidth = 0;
    uint32_t m_overlayHeight = 0;
    bool m_overlayDirty = false;
    bool m_bgOverlayDirty = false;

    // --- 2D blit queue + clip stack ----------------------------------------------
    std::vector<MetalBlitQuad> m_blitQueue;         // overlay queue (drawn after 3D)
    std::vector<MetalBlitQuad> m_blitQueueBg;       // background queue (drawn before 3D)
    bool m_drawToBackground = false;                // route next blits to the background queue
    // Per-frame blit vertex buffers live in MetalFrameData (blitVertexBuffer,
    // one per frame in flight); EnsureMetalBlitBuffers grows them on demand.
    void EnsureMetalBlitBuffers();
    uint64_t m_blitDropped = 0;                 // blits dropped when the queue is full (logged, throttled)
    std::string m_renderFrameLockName = "metal_renderer_frame_lock";
    struct ClipRect { float x, y, w, h; bool active = false; };
    std::vector<ClipRect> m_clipStack;

    // --- Text cache ----------------------------------------------------------------
    std::vector<MetalTextCacheEntry> m_textCache;
    uint32_t m_textCacheFrame = 0;

    // --- Model side table (METALModels.cpp) ----------------------------------------
    std::unordered_map<const Model*, MetalModelBuffers> m_metalModelBuffers;

    // --- Fallback textures -----------------------------------------------------------
    MetalTexture m_defaultDiffuse;                  // 1x1 white
    MetalTexture m_defaultNormal;                   // 1x1 flat normal (0.5, 0.5, 1.0)
    MetalTexture m_defaultOrm;                      // 1x1 ORM (occlusion 1, roughness 1, metallic 0)
    MetalTexture m_defaultAo;                       // 1x1 white AO

    // --- Shadow resources --------------------------------------------------------------
    void* m_shadowDirTexture = nullptr;             // MTL::Texture* depth 2D (directional)
    void* m_shadowLocalTexture = nullptr;           // MTL::Texture* depth 2D array (32 slices)
    int   m_shadowDirSize = 2048;
    int   m_shadowLocalSize = 1024;
    bool  m_shadowResourcesReady = false;
    ShadowFrameData m_shadowFrame;                  // planned views for this frame

    // --- Scene reflection probe (shared builder in Lights.h) ------------------------------
    ReflectionProbe m_reflProbe;                    // CPU sky cube (rebuilt by ReflectionProbeUpdate)
    void* m_reflTexture = nullptr;                  // MTL::Texture* cube, RGBA8, mip chain
    void* m_reflSampler = nullptr;                  // MTL::SamplerState* linear, mip linear, clamp
    int   m_reflSize = 0;
    int   m_reflMips = 0;
    uint64_t m_reflUploadedVersion = 0;
    void UpdateReflectionProbeMetal(void* commandBuffer, float deltaTime);
    bool CreateReflectionProbeTextureMetal();       // cube at config size; 1x1 fallback cube on failure

    // --- Planar reflection resources ------------------------------------------------------
    void* m_planarTexture = nullptr;                // MTL::Texture* 2D array, MAX_PLANAR_PLANES layers
    void* m_planarDepthTexture = nullptr;           // MTL::Texture* depth 2D
    int   m_planarW = 0;
    int   m_planarH = 0;

    // --- Live reflection capture -------------------------------------------------------------
    void* m_capTexture = nullptr;                   // MTL::Texture* cube (6 faces, mips)
    void* m_capDepthTexture = nullptr;              // MTL::Texture* depth 2D
    int   m_capSize = 256;
    bool  m_capFailed = true;
    void* m_capStagingBuffer = nullptr;             // MTL::Buffer* one sky face (Shared), copied in by blit
    void* m_capStagingMapped = nullptr;
    std::vector<uint8_t> m_capSkyConv[6];           // sky face mip 0 converted to the swapchain format
    uint64_t m_capSkyConvVersion = 0;
    bool  m_capBGR = false;                         // swapchain is BGRA — sky RGBA is swizzled on convert
    bool  m_capSRGB = false;

    // --- Internal helpers (METALRenderer.cpp) ---------------------------------------------------
    bool CreateMetalLibrary();                      // .metallib first, .metal source fallback
    bool CreatePipelines();
    bool CreateDepthResources();
    bool CreateSyncObjects();                       // (no fences on Metal — in-flight slots are the sync)
    bool CreateFallbackTextures();
    bool CreateShadowResourcesMetal();
    void ReleaseShadowResourcesMetal();
    bool CreatePlanarResourcesMetal();
    void ReleasePlanarResourcesMetal();
    bool CreateCaptureResourcesMetal();
    void ReleaseCaptureResourcesMetal();
    bool CreateOverlayResources(uint32_t width, uint32_t height);
    void ReleaseOverlayResources();
    bool CreateFrameUniformBuffers();
    void DestroyFrameUniformBuffers();
    void* Main3DPipeline() const { return (m_msaaSamples > 1 && m_3dPipelineMSAA) ? m_3dPipelineMSAA : m_3dPipeline; }
    void* Main2DPipeline() const { return m_2dPipeline; }
    void ResizeMetalLayer(uint32_t width, uint32_t height);

    // CPU overlay rasteriser helpers (METALRenderer.cpp)
    void OverlayFillRect(int x, int y, int w, int h, const MyColor& color);
    void OverlayDrawCircle(int cx, int cy, int radius, const MyColor& color, bool filled);
    void OverlayBlendPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    bool OverlayClipPoint(int x, int y) const;

#if defined(PLATFORM_MACOS)
    // macOS-only helpers, defined in macos-metal-render.cpp.
    void* CreateMetalLayerForNSView(void* nsView);
    void  UpdateMetalLayerDrawableSize(void* layer, uint32_t width, uint32_t height, float scale);
    bool  RasterizeTextPlatform(const std::wstring& text, const std::wstring& fontName,
                                float fontSize, bool bold,
                                std::vector<uint8_t>& outRgba, uint32_t& outWidth, uint32_t& outHeight);
    float MeasureTextWidthPlatform(const std::wstring& text, const std::wstring& fontName, float fontSize, bool bold);
#elif defined(PLATFORM_IOS)
    // iOS-only helpers, defined in ios-metal-render.cpp.
    void* CreateMetalLayerForUIView(void* uiView);
    void  UpdateMetalLayerDrawableSize(void* layer, uint32_t width, uint32_t height, float scale);
    bool  RasterizeTextPlatform(const std::wstring& text, const std::wstring& fontName,
                                float fontSize, bool bold,
                                std::vector<uint8_t>& outRgba, uint32_t& outWidth, uint32_t& outHeight);
    float MeasureTextWidthPlatform(const std::wstring& text, const std::wstring& fontName, float fontSize, bool bold);
#endif

    // Per-platform window/display hooks (macos/ios-metal-render.cpp).
    bool InitPlatformWindow(NativeWindowHandle hwnd, NativeInstanceHandle hInstance);
    void HidePlatformMouseCursor();
    bool CreatePlatformOverlayTargets(uint32_t width, uint32_t height);
    void ResetPlatformOverlayTargets();
    void ReleasePlatformOverlayResources();
    void RestorePlatformDisplayMode();
};

#endif // __USE_METAL__
