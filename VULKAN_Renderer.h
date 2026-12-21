// ---------------------------------------------------------------------------------------------------------------
// VULKAN_Renderer.h  —  Vulkan Rendering Backend
// ---------------------------------------------------------------------------------------------------------------
// Concrete implementation of the abstract Renderer interface using Vulkan 1.2+.
// Mirrors the structure of DX11Renderer.h; see that file for architectural notes.
//
// Platform coverage:
//   PLATFORM_WINDOWS  — Win32 surface, D2D/DWrite overlay for 2D text & UI
//   PLATFORM_LINUX    — XCB surface (Wayland stub prepared), FreeType text (stub)
//   PLATFORM_ANDROID  — ANativeWindow surface, FreeType text (stub)
//
// All platform-specific code is wrapped in:
//   #if defined(PLATFORM_WINDOWS)  /  #elif defined(PLATFORM_LINUX)  / #elif defined(PLATFORM_ANDROID)
// ---------------------------------------------------------------------------------------------------------------
#pragma once

#include "Includes.h"
#include "Renderer.h"

#if defined(__USE_VULKAN__)

// ---------------------------------------------------------------------------------------------------------------
// Platform-specific surface extension selection
// ---------------------------------------------------------------------------------------------------------------
#if defined(PLATFORM_WINDOWS)
    #ifndef VK_USE_PLATFORM_WIN32_KHR
        #define VK_USE_PLATFORM_WIN32_KHR
    #endif
    // D2D/DWrite for 2D text and image rendering on Windows
    #include <d2d1_1.h>
    #include <d2d1_1helper.h>
    #include <dwrite.h>
    #include <wincodec.h>       // WIC for offscreen D2D bitmap
    #pragma comment(lib, "d2d1.lib")
    #pragma comment(lib, "dwrite.lib")
    #pragma comment(lib, "windowscodecs.lib")
#elif defined(PLATFORM_LINUX)
    #ifndef VK_USE_PLATFORM_XCB_KHR
        #define VK_USE_PLATFORM_XCB_KHR
    #endif
    #include <xcb/xcb.h>
    // GLM replaces DirectXMath on Linux
    #include <glm/glm.hpp>
    #include <glm/gtc/matrix_transform.hpp>
    #include <glm/gtc/type_ptr.hpp>
#elif defined(PLATFORM_ANDROID)
    #ifndef VK_USE_PLATFORM_ANDROID_KHR
        #define VK_USE_PLATFORM_ANDROID_KHR
    #endif
    #include <android/native_window.h>
    #include <glm/glm.hpp>
    #include <glm/gtc/matrix_transform.hpp>
    #include <glm/gtc/type_ptr.hpp>
#endif

#include <vulkan/vulkan.h>

#if defined(PLATFORM_WINDOWS)
    #include <vulkan/vulkan_win32.h>
#elif defined(PLATFORM_LINUX)
    #include <vulkan/vulkan_xcb.h>
#elif defined(PLATFORM_ANDROID)
    #include <vulkan/vulkan_android.h>
#endif

#include "VulkanCamera.h"
#include "Vectors.h"
#include "Color.h"
#include "Models.h"
#include "ThreadManager.h"
#include "ConstantBuffer.h"
#include "Lights.h"                                     // ShadowFrameData / ShadowBufferData / GlobalLightBuffer

// ---------------------------------------------------------------------------------------------------------------
// Vulkan renderer constants
// ---------------------------------------------------------------------------------------------------------------
const std::string VK_RENDERER_NAME   = "VulkanRenderer";
const uint32_t    VK_MAX_FRAMES_IN_FLIGHT = 2;

// Forward declarations
class Debug;
class SystemUtils;
class GUIManager;
class FXManager;
class Camera;
class Model;

// ---------------------------------------------------------------------------------------------------------------
// Helper structs — queue families and swap chain queries
// ---------------------------------------------------------------------------------------------------------------
struct QueueFamilyIndices
{
    uint32_t graphicsFamily = UINT32_MAX;
    uint32_t presentFamily  = UINT32_MAX;

    bool IsComplete() const
    {
        return graphicsFamily != UINT32_MAX && presentFamily != UINT32_MAX;
    }
};

struct SwapChainSupportDetails
{
    VkSurfaceCapabilitiesKHR        capabilities = {};
    std::vector<VkSurfaceFormatKHR> formats;
    std::vector<VkPresentModeKHR>   presentModes;
};

// ---------------------------------------------------------------------------------------------------------------
// GPU texture handle used by both 2D and 3D subsystems
// ---------------------------------------------------------------------------------------------------------------
struct VulkanTexture
{
    VkImage        image       = VK_NULL_HANDLE;
    VkDeviceMemory memory      = VK_NULL_HANDLE;
    VkImageView    view        = VK_NULL_HANDLE;
    VkSampler      sampler     = VK_NULL_HANDLE;
    uint32_t       width       = 0;
    uint32_t       height      = 0;
    bool           isValid     = false;
};

// ---------------------------------------------------------------------------------------------------------------
// Vertex layouts
// ---------------------------------------------------------------------------------------------------------------
struct VkVertex2D
{
    float x, y;            // NDC position
    float u, v;            // texture UV
    float r, g, b, a;      // color tint
};

struct VkVertex3D
{
    float x, y, z;         // world position
    float nx, ny, nz;      // normal
    float u, v;            // texture UV
    float tx, ty, tz;      // tangent (needed for normal mapping)
};

// ---------------------------------------------------------------------------------------------------------------
// Per-frame Vulkan resources
// ---------------------------------------------------------------------------------------------------------------
struct VulkanFrameData
{
    VkCommandBuffer               commandBuffer  = VK_NULL_HANDLE;
    VkSemaphore                   imageAvailable = VK_NULL_HANDLE;
    // renderFinished is per-swapchain-image (m_renderFinishedSemaphores), NOT per frame-in-flight.
    // Indexing by frame caused VUID-vkQueueSubmit-pSignalSemaphores-00067 when the swapchain
    // had more images than frames-in-flight and a semaphore was reused before the presentation
    // that waited on it had finished.
    VkFence                       inFlightFence  = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet>  pendingFreeSets; // freed after fence signals next frame
};

// ---------------------------------------------------------------------------------------------------------------
// DeltaTimeSmoothing  (identical to DX11Renderer version — platform-agnostic)
// ---------------------------------------------------------------------------------------------------------------
class VKDeltaTimeSmoothing
{
    static constexpr int   HISTORY_SIZE     = 8;
    static constexpr float MAX_DELTA_VARIANCE = 0.004f;
    float deltaHistory[HISTORY_SIZE];
    int   historyIndex    = 0;
    float smoothedDelta   = 0.0f;
    float frameTargetTime = 1.0f / 60.0f;
    float accumulatedError = 0.0f;
    bool  isInitialized   = false;

public:
    VKDeltaTimeSmoothing()
    {
        for (int i = 0; i < HISTORY_SIZE; ++i) deltaHistory[i] = frameTargetTime;
    }

    float ProcessDelta(float rawDelta, float refreshRate)
    {
        frameTargetTime = 1.0f / refreshRate;
        float clamped   = std::clamp(rawDelta, frameTargetTime * 0.5f, frameTargetTime * 2.0f);
        deltaHistory[historyIndex] = clamped;
        historyIndex = (historyIndex + 1) % HISTORY_SIZE;
        if (!isInitialized)
        {
            if (historyIndex >= HISTORY_SIZE - 1) isInitialized = true;
            smoothedDelta = clamped;
            return smoothedDelta;
        }
        float weightedSum = 0.0f, totalWeight = 0.0f;
        for (int i = 0; i < HISTORY_SIZE; ++i)
        {
            float w = static_cast<float>(i + 1) / HISTORY_SIZE;
            int   idx = (historyIndex - 1 - i + HISTORY_SIZE) % HISTORY_SIZE;
            weightedSum += deltaHistory[idx] * w;
            totalWeight += w;
        }
        float avg = weightedSum / totalWeight;
        accumulatedError += (frameTargetTime - avg) * 0.1f;
        smoothedDelta = avg + std::clamp(accumulatedError, -MAX_DELTA_VARIANCE, MAX_DELTA_VARIANCE);
        return smoothedDelta;
    }

    float GetSmoothedDelta() const { return smoothedDelta; }

    void Reset()
    {
        historyIndex = 0; accumulatedError = 0.0f; isInitialized = false;
        for (int i = 0; i < HISTORY_SIZE; ++i) deltaHistory[i] = frameTargetTime;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// VulkanRenderer  —  main class
// ---------------------------------------------------------------------------------------------------------------
class VulkanRenderer : public Renderer
{
public:
    VulkanRenderer();
    ~VulkanRenderer();

    // ------------------------------------------
    // 2D blit queue (mirrors DX11Renderer)
    // ------------------------------------------
    GFXObjQueue My2DBlitQueue[MAX_2D_IMG_QUEUE_OBJS];
    AvailScreenModes screenModes[MAX_SCREEN_MONITORS];

    // ------------------------------------------
    // Public Renderer interface overrides
    // ------------------------------------------
    void RendererName(std::string sThisName) override;
    void Initialize(NativeWindowHandle hwnd, NativeInstanceHandle hInstance) override;
    void Cleanup() override;

    void* GetDevice()        override;
    void* GetDeviceContext() override;
    void* GetSwapChain()     override;

    void RenderFrame()      override;
    void LoaderTaskThread() override;

    bool StartRendererThreads()              override;
    void ResumeLoader(bool isResizing = false) override;

    bool Resize(uint32_t width, uint32_t height) override;
    bool SetFullScreen()                          override;
    bool SetFullExclusive(uint32_t width, uint32_t height) override;
    bool SetFullExclusive(uint32_t width, uint32_t height, int refreshHz);
    bool SetWindowedScreen()                      override;
    bool SetDisplayMode(DisplayMode mode, int width, int height, int refreshHz) override;
    bool SetDisplayMode() override;

    void WaitToFinishThenPauseThread() override;
    void WaitForGPUToFinish()          override;

    void PushClipRect(float x, float y, float w, float h) override;
    bool BeginInset(float x, float y, float scaleX, float scaleY) override;
    void EndInset() override;
#if !defined(PLATFORM_WINDOWS)
    bool SetOverlayViewport(int top, int height) override { m_2dViewTop = top; m_2dViewHeight = height; return true; }
    bool QueryWindowExtent(int& width, int& height) override;
    bool Get2DStats(uint32_t& vertices, uint32_t& draws) const override { vertices = m_2dLastVertices; draws = m_2dLastDraws; return true; }
#else
    bool BeginGpu2D() override;
    void EndGpu2D() override { m_gpu2d = false; }
#endif
    void PopClipRect() override;

    void DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D) override;
    void DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled = true) override;
    void DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                    const MyColor& color, float thickness = 2.0f, bool is2D = true) override;
    void DrawFilledPolygon(const Vector2* points, int count, const MyColor& color) override;
    void DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color) override;
    void DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize) override;
    void DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize) override;
    void DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, float controlWidth, float controlHeight, bool bold = false) override;
    void DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize, const std::wstring& fontName) override;
    void DrawMyTextStyled(const std::wstring& text, const Vector2& position, const MyColor& color, const TextRenderStyle& style) override;
    bool DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1) override;
    bool LoadSlotImage(int slot, const std::wstring& assetName) override;
    void DrawTexture(int textureId, const Vector2& position, const Vector2& size, const MyColor& tintColor, bool is2D) override;

    float GetCharacterWidth(wchar_t character, float FontSize) override;
    float GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName) override;
    float GetCharacterWidth(wchar_t character, float FontSize, bool bold) override;
    float CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth) override;
    float CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight) override;

    // 2D blits — declared on every platform: the base declares them pure
    // virtual for all renderers, and the bodies are Direct2D on Windows and
    // no-ops on Linux/Android until the native Vulkan 2D blits land
    // (Phase C). Only Blit2DColoredPixel differs by platform: on
    // Linux/Android XMFLOAT4 aliases to Vector4 (Includes.h), so the base
    // declares the Vector4 overload there.
    void Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY) override;
    void Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor) override;
    void Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha) override;
    void Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY) override;
    void Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection) override;
#if defined(PLATFORM_WINDOWS)
    void Blit2DColoredPixel(int x, int y, float pixelSize, XMFLOAT4 color) override;
#else
    void Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color) override;
#endif

    // ------------------------------------------
    // Extended Vulkan-specific public API
    // ------------------------------------------
    bool  LoadTexture(int textureId, const std::wstring& filename, bool is2D);
    bool  LoadAllKnownTextures();
    void  UnloadTexture(int textureId);

    void  Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY);
    void  Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight);
    void  Blit2DObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY);
    void  Clear2DBlitQueue();
    bool  Place2DBlitObjectToQueue(BlitObj2DIndexType iIndex, BlitPhaseLevel BlitPhaseLvl, BlitObj2DType objType, BlitObj2DDetails objDetails, CanBlitType BlitType);

    void  RenderBackgroundImage();

    // Replay the per-frame queue of native Vulkan 2D blits inside the main
    // render pass (Phase C). Declared unguarded like
    // CompositePlatformBackgroundOverlay: the Linux body draws the queued
    // quads through the 2D pipeline, the Windows/Android bodies are empty
    // no-ops (Windows draws via D2D, Android awaits its own Phase C
    // follow-up). Called from VULKAN_RenderFrame.cpp once for the background
    // queue (before 3D) and once for the overlay queue (after 3D).
    void  ReplayQueued2DBlits(VkCommandBuffer cmd, bool background);

    // Direct access to current frame command buffer for FXManager
    VkCommandBuffer  GetCurrentCommandBuffer()  const;
    VkRenderPass     GetRenderPass()            const { return m_renderPass; }
    // Render pass / sample count of the MAIN (swapchain) pass.  With MSAA active this is the multisampled
    // pass that resolves into the swapchain image; pipelines drawn inside the main pass must be built for it.
    VkRenderPass          GetMainRenderPass()           const { return m_renderPassMS != VK_NULL_HANDLE ? m_renderPassMS : m_renderPass; }
    VkSampleCountFlagBits GetMainSampleCount()          const { return m_msaaSamples; }
    VkDevice         GetVkDevice()              const { return m_device; }
    VkPhysicalDevice GetVkPhysicalDevice()      const { return m_physicalDevice; }
    VkExtent2D       GetSwapchainExtent()       const { return m_swapchainExtent; }
    uint32_t         GetCurrentFrameIndex()     const { return m_currentFrame; }
    VkQueue               GetGraphicsQueue()            const { return m_graphicsQueue; }
    std::mutex&           GetQueueMutex()               const { return m_queueMutex; }
    VkCommandPool         GetLoaderCommandPool()        const { return m_loaderCommandPool; }
    VkPipeline            GetGraphicsPipeline3D()       const { return m_3dPipeline; }
    VkPipelineLayout      GetGraphicsPipelineLayout3D() const { return m_3dPipelineLayout; }
    VkDescriptorPool      GetDescriptorPool()           const { return m_descriptorPool; }
    VkDescriptorSetLayout GetUniformDescSetLayout()     const { return m_uniformDescSetLayout; }
    VkDescriptorSetLayout GetTextureDescSetLayout()     const { return m_textureDescSetLayout; }
    VkDescriptorSetLayout Get3dUboSetLayout()           const { return m_3dUboSetLayout; }
    VkDescriptorSetLayout Get3dTexSetLayout()           const { return m_3dTexSetLayout; }
    VkSampler             GetDefaultSampler()           const { return m_defaultTexture.sampler; }

    // UV settings: wrap-aware sampler lookup for model textures.
    // wrapU/wrapV use the engine convention parsed by the importers
    // (0=REPEAT, 1=CLAMP_TO_EDGE, 2=MIRRORED_REPEAT).  (0,0) returns the
    // default sampler; other combinations are created lazily and cached,
    // then destroyed in Cleanup().
    VkSampler             GetSamplerForWrap(int wrapU, int wrapV);
    VkImageView           GetDefaultDiffuseView()       const { return m_defaultTexture.view; }
    VkImageView           GetDefaultNormalView()        const { return m_defaultNormalTex.view; }
    VkImageView           GetDefaultOrmView()           const { return m_defaultOrmTex.view; }
    VkImageView           GetDefaultAoView()            const { return m_defaultAoTex.view; }
    VkDescriptorSet       GetDefaultTexSetDescSet()     const { return m_defaultTexSetDescSet; }

    // Thread-safety helpers (mirrors DX11Renderer)
    static std::mutex& GetRenderMutex() { return s_renderMutex; }

    std::mutex            globalMutex;
    static std::mutex     s_renderMutex;
    std::atomic<bool>     wasResizing{ false };

    std::chrono::steady_clock::time_point lastFrameTime = std::chrono::steady_clock::now();

private:
    // GPU capability flags — populated in PickPhysicalDevice, used for adaptive quality
    UINT64 m_dedicatedVRAMMB   = 0;
    UINT64 m_sharedSystemMemMB = 0;
    bool   m_isUMA             = false;   // true for integrated/UMA architectures
    bool   m_isLowEndGPU       = false;   // true when VRAM < 2 GB or UMA

    // ------------------------------------------
    // Core Vulkan objects
    // ------------------------------------------
    VkInstance               m_instance        = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger  = VK_NULL_HANDLE;
    VkSurfaceKHR             m_surface         = VK_NULL_HANDLE;
    VkPhysicalDevice         m_physicalDevice  = VK_NULL_HANDLE;
    VkDevice                 m_device          = VK_NULL_HANDLE;

    VkQueue  m_graphicsQueue        = VK_NULL_HANDLE;
    VkQueue  m_presentQueue         = VK_NULL_HANDLE;
    uint32_t m_graphicsQueueFamily  = UINT32_MAX;
    uint32_t m_presentQueueFamily   = UINT32_MAX;

    // ------------------------------------------
    // Swap chain
    // ------------------------------------------
    VkSwapchainKHR             m_swapchain          = VK_NULL_HANDLE;
    std::vector<VkImage>       m_swapchainImages;
    std::vector<VkImageView>   m_swapchainImageViews;
    VkFormat                   m_swapchainFormat    = VK_FORMAT_UNDEFINED;
    VkExtent2D                 m_swapchainExtent    = { 0, 0 };

    // ------------------------------------------
    // Render pass & framebuffers
    // ------------------------------------------
    VkRenderPass               m_renderPass     = VK_NULL_HANDLE;   // 1-sample pass; pipelines of the offscreen passes (planar / capture) stay compatible with it
    std::vector<VkFramebuffer> m_framebuffers;                      // main-pass framebuffers (built for m_renderPassMS when MSAA is active)

    // ------------------------------------------
    // Render Angle (RenderAngle.h).  With an angle latched m_swapchainExtent / iOrigWidth / iOrigHeight describe the
    // CANVAS (portrait at 90 / 270) and the main pass renders into m_angleViews[imageIndex] instead of the swapchain
    // image; RecordRenderAngle() then rotates the canvas into the swapchain image in a tiny extra render pass.
    // At angle 0 none of the per-image vectors are filled and the frame is unchanged.
    // ------------------------------------------
    int                          m_angle              = 0;            // latched in Initialize(): 0..3
    VkExtent2D                   m_anglePresentExtent = { 0, 0 };     // REAL swapchain size (== m_swapchainExtent at angle 0)
    std::vector<VkImage>         m_angleImages;                       // one canvas per swapchain image
    std::vector<VkDeviceMemory>  m_angleMemory;
    std::vector<VkImageView>     m_angleViews;
    std::vector<VkFramebuffer>   m_angleFramebuffers;                 // rotate pass -> swapchain image views
    std::vector<VkDescriptorSet> m_angleSets;                         // canvas i as a combined image sampler
    VkDescriptorPool             m_angleDescPool      = VK_NULL_HANDLE;
    VkRenderPass                 m_angleRenderPass    = VK_NULL_HANDLE; // swapchain format, UNDEFINED -> PRESENT_SRC
    VkDescriptorSetLayout        m_angleSetLayout     = VK_NULL_HANDLE;
    VkPipelineLayout             m_anglePipeLayout    = VK_NULL_HANDLE;
    VkPipeline                   m_anglePipeline      = VK_NULL_HANDLE;
    VkSampler                    m_angleSampler       = VK_NULL_HANDLE;
    VkFormat                     m_angleFormat        = VK_FORMAT_UNDEFINED;
    bool     EnsureRenderAnglePipeline(VkFormat format);              // render pass + layouts + pipeline (rebuilt only if the format changes)
    void     CreateRenderAngleImages();                               // canvases (end of CreateImageViews)
    void     CreateRenderAngleFramebuffers();                         // rotate framebuffers + descriptor sets (end of CreateFramebuffers)
    void     DestroyRenderAngleSwapResources();                       // per-swapchain parts (CleanupSwapChain)
    void     DestroyRenderAnglePipeline();                            // everything else (Cleanup)
    void     RecordRenderAngle(VkCommandBuffer cmd, uint32_t imageIndex); // after the main pass, before vkEndCommandBuffer
    void     ApplyRenderAngleChange();                                // LIVE change (Video tab preview): rebuild swapchain-sized targets for the new angle
    // Physical size for swapchain re-creation (the canvas size must never be fed back into ChooseSwapExtent).
    uint32_t PresentWidthVK()  const { return m_angle ? m_anglePresentExtent.width  : static_cast<uint32_t>(m_renderTargetWidth); }
    uint32_t PresentHeightVK() const { return m_angle ? m_anglePresentExtent.height : static_cast<uint32_t>(m_renderTargetHeight); }

    // ------------------------------------------
    // Multisampled anti-aliasing (Video settings: Anti-Aliasing + MSAA + MSAA Samples)
    // The sample count is fixed at Initialize() (restart-required setting) from the config, clamped to what the
    // device supports.  With MSAA active the main pass renders into m_msaaColor* + a multisampled depth image
    // and resolves into the swapchain image; the offscreen passes (shadow / planar / capture) remain 1-sample.
    // ------------------------------------------
    VkSampleCountFlagBits m_msaaSamples        = VK_SAMPLE_COUNT_1_BIT;
    bool                  m_sampleShadingOk    = false;             // device supports sampleRateShading (enabled at device creation)
    bool                  m_wireframeOk        = false;             // device supports fillModeNonSolid (many mobile GPUs do not)
    bool                  m_anisotropyOk       = false;             // device supports samplerAnisotropy
    VkRenderPass          m_renderPassMS       = VK_NULL_HANDLE;
    VkImage               m_msaaColorImage     = VK_NULL_HANDLE;
    VkDeviceMemory        m_msaaColorMemory    = VK_NULL_HANDLE;
    VkImageView           m_msaaColorView      = VK_NULL_HANDLE;
    VkPipeline            m_2dPipelineMS       = VK_NULL_HANDLE;
    VkPipeline            m_3dPipelineMS       = VK_NULL_HANDLE;
    VkPipeline Main2DPipeline() const { return m_msaaSamples != VK_SAMPLE_COUNT_1_BIT && m_2dPipelineMS != VK_NULL_HANDLE ? m_2dPipelineMS : m_2dPipeline; }
    VkPipeline Main3DPipeline() const { return m_msaaSamples != VK_SAMPLE_COUNT_1_BIT && m_3dPipelineMS != VK_NULL_HANDLE ? m_3dPipelineMS : m_3dPipeline; }
    void ChooseMsaaSamples();
    void CreateMsaaColorResources();

    // ------------------------------------------
    // Depth buffer
    // ------------------------------------------
    VkImage        m_depthImage        = VK_NULL_HANDLE;
    VkDeviceMemory m_depthImageMemory  = VK_NULL_HANDLE;
    VkImageView    m_depthImageView    = VK_NULL_HANDLE;

    // ------------------------------------------
    // Command pool & per-frame data
    // ------------------------------------------
    VkCommandPool                        m_commandPool       = VK_NULL_HANDLE;
    VkCommandPool                        m_loaderCommandPool = VK_NULL_HANDLE;  // isolated pool for loader thread uploads
    mutable std::mutex                   m_queueMutex;                          // serialises all queue operations (submit + present)
    std::array<VulkanFrameData, VK_MAX_FRAMES_IN_FLIGHT> m_frames;
    std::vector<VkSemaphore>             m_renderFinishedSemaphores; // one per swapchain image
    uint32_t                             m_currentFrame   = 0;
    uint32_t                             m_currentImageIndex = 0;
    bool                                 m_frameStarted   = false;

    // ------------------------------------------
    // Descriptor infrastructure
    // ------------------------------------------
    VkDescriptorPool      m_descriptorPool           = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_textureDescSetLayout      = VK_NULL_HANDLE;  // 2D: set=0 binding=0 (1 sampler)
    VkDescriptorSetLayout m_uniformDescSetLayout      = VK_NULL_HANDLE;  // legacy single-UBO layout

    // Full PBR 3D layouts
    VkDescriptorSetLayout m_3dUboSetLayout            = VK_NULL_HANDLE;  // set=0: binding0=transform UBO, binding1=material UBO
    VkDescriptorSetLayout m_3dTexSetLayout            = VK_NULL_HANDLE;  // set=1: bindings 0-3 (diffuse/normal/ORM/AO)
    VkDescriptorSetLayout m_3dFrameSetLayout          = VK_NULL_HANDLE;  // set=2: GlobalLightBuffer, ShadowBuffer, dir + local shadow maps

    // ------------------------------------------
    // Per-frame lighting + shadow mapping (set = 2), one copy per frame in flight
    // ------------------------------------------
    VkDescriptorSet  m_3dFrameSets[VK_MAX_FRAMES_IN_FLIGHT]       = {};
    VkDescriptorSet  m_3dFrameSetsLive[VK_MAX_FRAMES_IN_FLIGHT]   = {};  // Same as m_3dFrameSets but binding 4 = the live capture cube (bound once a capture cycle completed)
    VkBuffer         m_shadowUBOMirror[VK_MAX_FRAMES_IN_FLIGHT]       = {};  // Copy of the ShadowBuffer with planar reflections off (mirror + capture passes)
    VkDeviceMemory   m_shadowUBOMirrorMemory[VK_MAX_FRAMES_IN_FLIGHT] = {};
    void*            m_shadowUBOMirrorMapped[VK_MAX_FRAMES_IN_FLIGHT] = {};
    VkDescriptorSet  m_3dFrameSetsMirror[VK_MAX_FRAMES_IN_FLIGHT] = {};  // Same as above but binding 5 = a dummy texture (used while the planar image is an attachment)
    VkBuffer         m_lightUBO[VK_MAX_FRAMES_IN_FLIGHT]          = {};  // GlobalLightBuffer (binding 0)
    VkDeviceMemory   m_lightUBOMemory[VK_MAX_FRAMES_IN_FLIGHT]    = {};
    void*            m_lightUBOMapped[VK_MAX_FRAMES_IN_FLIGHT]    = {};
    VkBuffer         m_shadowUBO[VK_MAX_FRAMES_IN_FLIGHT]         = {};  // ShadowBufferData (binding 1)
    VkDeviceMemory   m_shadowUBOMemory[VK_MAX_FRAMES_IN_FLIGHT]   = {};
    void*            m_shadowUBOMapped[VK_MAX_FRAMES_IN_FLIGHT]   = {};

    VkFormat         m_shadowDepthFormat      = VK_FORMAT_UNDEFINED;
    VkImage          m_shadowDirImage         = VK_NULL_HANDLE;           // binding 2 (sampler2DShadow)
    VkDeviceMemory   m_shadowDirMemory        = VK_NULL_HANDLE;
    VkImageView      m_shadowDirView          = VK_NULL_HANDLE;
    VkImage          m_shadowLocalImage       = VK_NULL_HANDLE;           // binding 3 (sampler2DArrayShadow)
    VkDeviceMemory   m_shadowLocalMemory      = VK_NULL_HANDLE;
    VkImageView      m_shadowLocalArrayView   = VK_NULL_HANDLE;
    VkImageView      m_shadowLocalLayerViews[MAX_LOCAL_SHADOW_SLICES] = {};
    VkSampler        m_shadowSampler          = VK_NULL_HANDLE;           // compare LESS_OR_EQUAL, border = lit
    VkRenderPass     m_shadowRenderPass       = VK_NULL_HANDLE;           // depth-only, ends in SHADER_READ_ONLY_OPTIMAL
    VkFramebuffer    m_shadowDirFramebuffer   = VK_NULL_HANDLE;
    VkFramebuffer    m_shadowLocalFramebuffers[MAX_LOCAL_SHADOW_SLICES] = {};
    VkPipelineLayout m_shadowPipelineLayout   = VK_NULL_HANDLE;           // 80-byte vertex push constant
    VkPipeline       m_shadowPipeline         = VK_NULL_HANDLE;
    int              m_shadowDirSize          = 0;
    int              m_shadowLocalSize        = 0;
    bool             m_shadowResourcesReady   = false;
    ShadowFrameData           m_shadowFrame;
    std::vector<ShadowCaster> m_shadowCasters;
    std::vector<int>          m_shadowCasterModels;                       // scene_models[] index per caster

    bool CreateShadowResourcesVK();                                        // Called from Initialize() (after pool/pipelines)
    void ReleaseShadowResourcesVK();                                       // Called from Cleanup()
    void RenderShadowPassVK(VkCommandBuffer cmd, float deltaTime);         // Recorded BEFORE the main render pass begins

    // ------------------------------------------
    // Scene reflections (shared probe builder in Lights.h): set=2 binding 4 = samplerCube sceneProbe.
    // The image is created at init (the descriptor must be valid before the first draw) at the
    // config reflectionQuality size, in SHADER_READ_ONLY_OPTIMAL.  Updates copy from a per-frame
    // host-visible staging buffer, recorded before the main render pass.
    // ------------------------------------------
    ReflectionProbe  m_reflProbe;
    VkImage          m_reflImage              = VK_NULL_HANDLE;           // 6 layers x mipCount, RGBA8_UNORM, CUBE_COMPATIBLE
    VkDeviceMemory   m_reflMemory             = VK_NULL_HANDLE;
    VkImageView      m_reflView               = VK_NULL_HANDLE;           // VK_IMAGE_VIEW_TYPE_CUBE
    VkSampler        m_reflSampler            = VK_NULL_HANDLE;           // linear, mip linear, clamp to edge
    VkBuffer         m_reflStaging[VK_MAX_FRAMES_IN_FLIGHT]       = {};
    VkDeviceMemory   m_reflStagingMemory[VK_MAX_FRAMES_IN_FLIGHT] = {};
    void*            m_reflStagingMapped[VK_MAX_FRAMES_IN_FLIGHT] = {};
    int              m_reflSize               = 0;
    int              m_reflMips               = 0;
    uint64_t         m_reflUploadedVersion    = 0;

    // ------------------------------------------
    // Planar reflections (shared planner in Lights.h): set=2 binding 5 = sampler2D planarMap.
    // Colour (swapchain format) + depth images and a render pass COMPATIBLE with m_renderPass, so the
    // main 3D pipeline draws the mirror pass unchanged.  Created at init (the descriptor must be valid
    // from the first draw) at the config planarQuality size; the colour image rests in SHADER_READ_ONLY.
    // ------------------------------------------
    VkImage          m_planarImage            = VK_NULL_HANDLE;
    VkDeviceMemory   m_planarMemory           = VK_NULL_HANDLE;
    VkImageView      m_planarView             = VK_NULL_HANDLE;           // 2D_ARRAY view over all MAX_PLANAR_PLANES layers (sampled)
    VkImageView      m_planarLayerViews[MAX_PLANAR_PLANES]   = {};        // One 2D view per layer (framebuffer attachment)
    VkFramebuffer    m_planarFramebuffers[MAX_PLANAR_PLANES] = {};
    VkImage          m_planarDummyImage       = VK_NULL_HANDLE;           // 1x1 array image bound in the mirror-pass set (binding 5)
    VkDeviceMemory   m_planarDummyMemory      = VK_NULL_HANDLE;
    VkImageView      m_planarDummyView        = VK_NULL_HANDLE;
    VkImage          m_planarDepthImage       = VK_NULL_HANDLE;
    VkDeviceMemory   m_planarDepthMemory      = VK_NULL_HANDLE;
    VkImageView      m_planarDepthView        = VK_NULL_HANDLE;
    VkSampler        m_planarSampler          = VK_NULL_HANDLE;           // linear, clamp to edge
    VkRenderPass     m_planarRenderPass       = VK_NULL_HANDLE;
    int              m_planarW                = 0;
    int              m_planarH                = 0;

    // ------------------------------------------
    // Live scene capture (see "Live scene capture" in Lights.h).  The capture cube uses the SWAPCHAIN format so
    // the main 3D pipeline can draw into it (render-pass compatibility); the CPU sky faces are converted to that
    // format (channel order + sRGB encode) and copied in as the face background before the models are drawn.
    // Needs BLIT support for the format; otherwise live capture stays off and the sky cube is used.
    // ------------------------------------------
    VkImage          m_capImage               = VK_NULL_HANDLE;           // Cube-compatible, 6 layers x m_reflMips
    VkDeviceMemory   m_capMemory              = VK_NULL_HANDLE;
    VkImageView      m_capCubeView            = VK_NULL_HANDLE;           // CUBE view, all mips
    VkImageView      m_capFaceViews[6]        = {};                       // 2D, mip 0 of each face (framebuffer attachment)
    VkFramebuffer    m_capFramebuffers[6]     = {};
    VkImage          m_capDepthImage          = VK_NULL_HANDLE;
    VkDeviceMemory   m_capDepthMemory         = VK_NULL_HANDLE;
    VkImageView      m_capDepthView           = VK_NULL_HANDLE;
    VkRenderPass     m_capRenderPass          = VK_NULL_HANDLE;           // loadOp LOAD (starts from the sky copy), compatible with m_renderPass
    VkBuffer         m_capStaging[VK_MAX_FRAMES_IN_FLIGHT]       = {};     // One face of converted sky pixels per frame in flight
    VkDeviceMemory   m_capStagingMemory[VK_MAX_FRAMES_IN_FLIGHT] = {};
    void*            m_capStagingMapped[VK_MAX_FRAMES_IN_FLIGHT] = {};
    std::vector<uint8_t> m_capSkyConv[6];                                 // Sky mip 0 converted to the swapchain format
    uint64_t         m_capSkyConvVersion      = 0;                        // Sky probe version m_capSkyConv was built from
    bool             m_capBGR                 = false;
    bool             m_capSRGB                = false;
    bool             m_capFailed              = true;                     // true until CreateCaptureResourcesVK succeeds
    void CreateCaptureResourcesVK();                                       // Non-throwing; sets m_capFailed
    void ReleaseCaptureResourcesVK();
    void RenderReflectionCaptureVK(VkCommandBuffer cmd, float deltaTime);  // One face per frame; recorded BEFORE the main render pass

    void CreatePlanarResourcesVK();                                        // Throws std::runtime_error; called from CreateShadowResourcesVK
    void ReleasePlanarResourcesVK();                                       // Called from ReleaseShadowResourcesVK
    void PlanarPlanVK();                                                   // Registers reflector planes + decides active (BEFORE RenderShadowPassVK / ShadowBuffer)
    void RenderPlanarPassVK(VkCommandBuffer cmd, float deltaTime);         // Mirror render of every plane; recorded BEFORE the main render pass
    void DrawModelsVK(VkCommandBuffer cmd, const glm::mat4& view, const glm::mat4& proj,
                      const glm::vec3& camPos, int mirrorPlane);           // Model draw loop shared by the main (-1) and mirror (plane index) passes

    void CreateReflectionResourcesVK();                                    // Throws std::runtime_error; called from CreateShadowResourcesVK
    void ReleaseReflectionResourcesVK();                                   // Called from ReleaseShadowResourcesVK
    void UpdateReflectionProbeVK(VkCommandBuffer cmd, float deltaTime);    // Rebuild + record upload, publish g_reflectionFrame

    // Fallback 1x1 textures used when a model has no material texture
    VulkanTexture         m_defaultNormalTex;          // flat normal (0.5,0.5,1.0)
    VulkanTexture         m_defaultOrmTex;             // no metallic (0,0.5,0 → R=AO=1 G=rough B=metallic)
    VulkanTexture         m_defaultAoTex;              // full AO (1,1,1,1 white)
    VkDescriptorSet       m_defaultTexSetDescSet       = VK_NULL_HANDLE;  // 6-slot fallback set (bindings 0-5 all written)

    // ------------------------------------------
    // Pipelines
    // ------------------------------------------
    VkPipelineLayout m_3dPipelineLayout  = VK_NULL_HANDLE;
    VkPipeline       m_3dPipeline        = VK_NULL_HANDLE;
    VkPipelineLayout m_2dPipelineLayout  = VK_NULL_HANDLE;
    VkPipeline       m_2dPipeline        = VK_NULL_HANDLE;

    // ------------------------------------------
    // Geometry buffers (quad for 2D blitting)
    // ------------------------------------------
    VkBuffer       m_quadVertexBuffer       = VK_NULL_HANDLE;
    VkDeviceMemory m_quadVertexMemory       = VK_NULL_HANDLE;

    // ------------------------------------------
    // Texture arrays
    // ------------------------------------------
    VulkanTexture m_textures2D[MAX_TEXTURE_BUFFERS];
    VulkanTexture m_textures3D[MAX_TEXTURE_BUFFERS_3D];

    // 1×1 white fallback texture used for 3D models without a loaded diffuse texture.
    // Bound at set=0 so the fragment shader always has a valid sampler.
    VulkanTexture     m_defaultTexture;
    VkDescriptorSet   m_defaultTextureDescSet = VK_NULL_HANDLE;

    // UV settings: lazily-created samplers per (wrapU, wrapV) combination.
    // Index convention matches ModelInfo::uvWrapU/V (0=REPEAT 1=CLAMP 2=MIRROR).
    // [0][0] is unused — GetSamplerForWrap returns the default sampler for it.
    VkSampler         m_wrapSamplers[3][3] = {};

    // ------------------------------------------
    // 2D overlay — D2D on Windows, WIC bitmap as CPU render target
    // ------------------------------------------
    // 2D overlay Vulkan texture  (receives the D2D WIC output each frame on
    // Windows; a CPU RGBA buffer on Linux/Android — see UploadOverlayToVulkan)
    VulkanTexture m_overlayTexture;
    VkBuffer      m_overlayStagingBuffer  = VK_NULL_HANDLE;
    VkDeviceMemory m_overlayStagingMemory = VK_NULL_HANDLE;
    uint32_t      m_overlayWidth  = 0;
    uint32_t      m_overlayHeight = 0;
    bool          m_overlayDirty  = false;

    // Background (pre-3D) overlay — starfield only, composited BEFORE 3D models.
    // Its Vulkan texture/staging are plain Vulkan state, so they live on every
    // platform; only the WIC bitmap / D2D target that fill them are Windows-only.
    VulkanTexture             m_bgOverlayTexture;
    VkBuffer                  m_bgStagingBuffer  = VK_NULL_HANDLE;
    VkDeviceMemory            m_bgStagingMemory  = VK_NULL_HANDLE;
    bool                      m_bgOverlayDirty   = false;
    bool                      m_drawToBackground = false;

    // Upload the CPU-side overlay into the overlay texture: the D2D WIC bitmap
    // on Windows, the RGBA staging buffer on Linux/Android.
    void UploadOverlayToVulkan(VkCommandBuffer cmd);
    void RebuildForSize(uint32_t width, uint32_t height);           // swap chain + size-dependent resources; no frame may be in flight on the CPU
    bool m_overlayHasMovie = false;                                 // Linux / Android: the full-screen overlay holds a movie frame (else its composite is skipped)
    void UploadBgOverlayToVulkan(VkCommandBuffer cmd);

#if defined(PLATFORM_WINDOWS)
    // D2D bitmaps for Blit2D operations — one per 2D texture slot, created alongside
    // the VulkanTexture in LoadTexture so D2D drawing calls can actually render them.
    ComPtr<ID2D1Bitmap>         m_d2dTextures[MAX_TEXTURE_BUFFERS];

    // Reusable D2D bitmap for movie-frame rendering; updated in-place each frame
    // via CopyFromMemory to avoid repeated creation overhead.
    ComPtr<ID2D1Bitmap>         m_videoBitmap;
    uint32_t                    m_videoBitmapWidth  = 0;
    uint32_t                    m_videoBitmapHeight = 0;

    ComPtr<IWICImagingFactory>  m_wicFactory;
    ComPtr<IWICBitmap>          m_wicBitmap;
    ComPtr<ID2D1Factory1>       m_d2dFactory;
    ComPtr<ID2D1RenderTarget>   m_d2dRenderTarget;
    ComPtr<IDWriteFactory>      m_dwriteFactory;

    // Background (pre-3D) overlay — starfield only, composited BEFORE 3D models
    ComPtr<IWICBitmap>        m_bgWicBitmap;
    ComPtr<ID2D1RenderTarget> m_bgD2dRenderTarget;

    // Text format cache
    struct TextFormatKey {
        std::wstring fontName;
        float        fontSize;
        bool operator==(const TextFormatKey& o) const noexcept {
            return fontSize == o.fontSize && fontName == o.fontName;
        }
    };
    struct TextFormatKeyHash {
        size_t operator()(const TextFormatKey& k) const noexcept {
            size_t h = std::hash<std::wstring>()(k.fontName);
            h ^= std::hash<float>()(k.fontSize) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    std::unordered_map<TextFormatKey, ComPtr<IDWriteTextFormat>, TextFormatKeyHash> m_textFormatCache;
    IDWriteTextFormat* GetOrCreateTextFormat(const wchar_t* fontName, float fontSize);
    void               InvalidateTextFormatCache();

    // Internal D2D drawing helpers (Windows only)
    void DrawRectangleD2D(const Vector2& pos, const Vector2& size, const MyColor& color);
    void DrawTextD2D(const std::wstring& text, const Vector2& pos, const Vector2& size, const MyColor& color,
                     float fontSize, const std::wstring& fontName, bool centered,
                     float ctrlW = 0.0f, float ctrlH = 0.0f);
    void BlitTextureD2D(BlitObj2DIndexType idx, int x, int y, int w, int h,
                        int srcOffX, int srcOffY, int tileW, int tileH, bool wrap);

    HWND     m_hwnd   = nullptr;
    HINSTANCE m_hInst = nullptr;
#elif defined(PLATFORM_LINUX)
    xcb_connection_t* m_xcbConnection = nullptr;
    xcb_window_t      m_xcbWindow     = 0;

#elif defined(PLATFORM_ANDROID)
    ANativeWindow*    m_nativeWindow  = nullptr;
#endif

    // ---- Native 2D triangle queue (Vulkan2DQueue.inl) ----
    // Used for ALL 2D on Linux / Android.  Windows uses it between BeginGpu2D() and EndGpu2D(): the
    // polygons of a heavy vector game then go straight to the GPU instead of being rasterised on the
    // CPU by Direct2D and uploaded as a full-screen picture.
    // Shapes, blits and text become triangles in pixel coordinates, queued before the render pass
    // and recorded inside it by ReplayQueued2DBlits().  Queue 0 is under the 3D models, 1 over them.
    static constexpr size_t kVk2DStartVertices = 65536;             // first allocation (about 2 MB)
    static constexpr size_t kVk2DMaxVertices   = 2u * 1024u * 1024u; // hard limit per queue per frame
    static constexpr int    kVk2DClipDepth     = 8;
    struct Vk2DDraw
    {
        int      texIndex;          // m_textures2D index, or -1 = the 1x1 white texture
        uint32_t first, count;      // vertex range
        bool     clipped;
        VkRect2D clip;
        int      viewTop, viewHeight;   // overlay viewport the draw was queued under (height 0 = whole window)
    };
    struct Vk2DQueue  { std::vector<VkVertex2D> vertices; std::vector<Vk2DDraw> draws; };
    struct Vk2DBuffer { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void* mapped = nullptr; size_t capacity = 0; };
    Vk2DQueue  m_2dQueue[2];
    float      m_insetX = 0.0f, m_insetY = 0.0f, m_insetSX = 1.0f, m_insetSY = 1.0f;   // title-screen TV (BeginInset)
    size_t     m_insetFirst[2] = {};                                // queue sizes when the inset began
    Vk2DBuffer m_2dBuffer[VK_MAX_FRAMES_IN_FLIGHT][2];
    VkPipeline m_2dListPipeline   = VK_NULL_HANDLE;                 // the 2D pipeline with triangle-list topology
    VkPipeline m_2dListPipelineMS = VK_NULL_HANDLE;                 // ... for the multisampled pass
    VkRect2D   m_2dClip[kVk2DClipDepth] = {};
    int        m_2dClipDepth = 0;
    int        m_2dViewTop = 0, m_2dViewHeight = 0;                 // current overlay viewport (SetOverlayViewport)
    uint32_t   m_2dBuildVertices = 0, m_2dBuildDraws = 0;           // being counted this frame
    uint32_t   m_2dLastVertices = 0, m_2dLastDraws = 0;             // the last complete frame (debug display)
    uint32_t   m_2dDropped = 0;                                     // primitives refused at the limit (throttled warning)
    VkVertex2D* Add2DVertices(int texIndex, uint32_t count);
    VkVertex2D  Colour2DVertex(const MyColor& color) const;
    void Add2DQuad(const VkVertex2D& proto, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3);
    void Add2DSegment(const VkVertex2D& proto, float x0, float y0, float x1, float y1, float thickness);
    void Add2DTexturedQuad(int texIndex, float dx, float dy, float dw, float dh, float u0, float v0, float u1, float v1, const MyColor& tint);
    bool Ensure2DBuffer(Vk2DBuffer& b, size_t vertexCount);
    void Destroy2DBuffer(Vk2DBuffer& b);
    VkPipeline m_2dPremulPipeline   = VK_NULL_HANDLE;               // Windows: composites the (premultiplied) D2D layer over GPU 2D
    VkPipeline m_2dPremulPipelineMS = VK_NULL_HANDLE;               // ... for the multisampled pass
    bool       m_2dFeather = false;                                 // soften polygon edges by 1 px (anti-aliasing wanted, no MSAA)
    void Queue2DPolygon(const Vector2* points, int count, const MyColor& color);
    void Queue2DRectangle(const Vector2& position, const Vector2& size, const MyColor& color);
    void Queue2DCircle(const Vector2& center, float radius, const MyColor& color, bool filled);
    bool Replay2DQueue(VkCommandBuffer cmd, int which, uint32_t screenWidth, uint32_t screenHeight);   // true = something was recorded
    void Release2DQueueResources();
#if defined(PLATFORM_WINDOWS)
    bool       m_gpu2d = false;                                     // between BeginGpu2D() and EndGpu2D()
    // The pipeline that puts the D2D layer on top of GPU-drawn shapes (Direct2D stores premultiplied alpha).
    VkPipeline Premul2DPipeline() const
    {
        const VkPipeline p = (m_msaaSamples != VK_SAMPLE_COUNT_1_BIT && m_2dPremulPipelineMS != VK_NULL_HANDLE) ? m_2dPremulPipelineMS : m_2dPremulPipeline;
        return p != VK_NULL_HANDLE ? p : Main2DPipeline();
    }
#else
    void Draw2DTextRun(const std::wstring& text, size_t first, size_t last, float x, float y, const MyColor& color, float fontSize);
    void Draw2DText(const std::wstring& text, const Vector2& position, float maxWidth, const MyColor& color, float fontSize);
#endif

    // ------------------------------------------
    // State
    // ------------------------------------------
    std::string     m_rendererName;
    int             m_renderTargetWidth  = 0;   // Seeded from config.resolutionWidth in Initialize(); updated from swapchain extent thereafter
    int             m_renderTargetHeight = 0;
    float           m_fps = 0.0f;
    int             m_frameCount = 0;
    int             m_loadIndex  = 0;
    int             m_delay      = 0;
    int             m_iPosX      = 0;
    uint32_t        m_prevWindowedWidth  = 0;
    uint32_t        m_prevWindowedHeight = 0;
    bool            m_bHasCleanedUp      = false;

    VKDeltaTimeSmoothing m_deltaTimeSmoothing;

    // Thread lock names (mirrors DX11Renderer naming)
    std::string m_renderFrameLockName = "vk_renderer_frame_lock";
    std::string m_d2dLockName         = "vk_d2d_render_lock";
    static std::mutex s_loaderMutex;

    // Blit duplicate guard
    std::unordered_set<int> m_blitActiveIDs;

    // ------------------------------------------
    // Private init/teardown helpers
    // ------------------------------------------
    void CreateInstance();
    void SetupDebugMessenger();
    void CreateSurface(NativeWindowHandle hwnd);               // platform-dispatched
    void PickPhysicalDevice();
    void CreateLogicalDevice();
    void CreateSwapChain(uint32_t width, uint32_t height);
    void CreateImageViews();
    void CreateRenderPass();
    void CreateDescriptorSetLayouts();
    void CreateGraphicsPipelines();
    void CreateCommandPool();
    void CreateDepthResources();
    void CreateFramebuffers();
    void CreateQuadVertexBuffer();
    void CreateDescriptorPool();
    void CreateSyncObjects();
    void CreateOverlayResources(uint32_t width, uint32_t height);

    void CleanupSwapChain();
    void RecreateSwapChain(uint32_t width, uint32_t height);
    void RecreateSurface();

    // Platform helpers — implemented per-platform in windows/linux/android-vulkan-render.cpp
    // (platform split, 24 Nov 2026). The shared code calls these; each platform file defines
    // its own version. No platform guards are needed inside the per-platform files.
    void InitPlatformDetails();                                             // osDetails flags + D2D texture zeroing (Windows)
    void InitPlatformWindow(NativeWindowHandle hwnd, NativeInstanceHandle hInstance); // Window/surface handle setup
    void AppendPlatformSurfaceExtension(std::vector<const char*>& extensions); // Platform VkSurface extension name
    void ProbePlatformInstanceExtensions(std::vector<const char*>& extensions); // VK_KHR_get_surface_capabilities2 probe (Windows)
    void AppendPlatformDeviceExtensions(std::vector<const char*>& enabledExtensions); // VK_EXT_full_screen_exclusive probe (Windows)
    bool GetPlatformVSyncEnabled() const;                                  // VSync config (Windows) / true elsewhere
    void HidePlatformMouseCursor();                                        // sysUtils.DisableMouseCursor (Windows); no-op elsewhere
    void RestorePlatformDisplayMode();                                     // Exclusive-fullscreen display restore (Windows); no-op elsewhere
    void ReleasePlatformOverlayResources();                                // Overlay staging + D2D/WIC resets (Windows); no-op elsewhere
    void ReleasePlatformD2DTextures();                                     // D2D texture + video bitmap reset (Windows); no-op elsewhere
    void ReleasePlatformD2DTexture(int textureId);                         // One D2D texture reset (Windows); no-op elsewhere
    void ResetPlatformOverlayTargets();                                    // D2D overlay target reset on resize (Windows); no-op elsewhere
    bool CreatePlatformOverlayTargets(uint32_t width, uint32_t height);    // WIC/D2D/DWrite setup; returns overlayOk
    void CreatePlatformBackgroundTarget(uint32_t width, uint32_t height, bool overlayOk); // Background WIC bitmap + render target
    void CreatePlatformBackgroundOverlay(uint32_t width, uint32_t height, VkDeviceSize bufSize); // Background overlay texture/staging
    void CopyPlatformOverlayToStaging();                                   // WIC bitmap -> staging buffer (Windows); no-op elsewhere
    void CopyPlatformBgOverlayToStaging();                                 // Background WIC bitmap -> staging buffer (Windows); no-op elsewhere
    bool LoadTextureFromFilePlatform(const std::wstring& filename, bool is2D, int textureId, const std::filesystem::path& fullPath); // Decode + upload one texture
    bool HasPlatformOverlayTarget() const;                                 // True when the platform overlay target exists
    void BeginPlatformOverlayDraw();                                       // Begin D2D drawing for the frame (Windows); no-op elsewhere
    void RenderPlatformOverlay(VkCommandBuffer cmd);                      // Scene 2D overlay + GUI (per-platform)
    void UploadPlatformOverlays(VkCommandBuffer cmd);                     // Upload overlay textures to GPU (Windows); no-op elsewhere
    void CompositePlatformBackgroundOverlay(VkCommandBuffer cmd, VulkanFrameData& fd); // Background overlay composite (Windows); no-op elsewhere

    // ------------------------------------------
    // Display mode transition helpers
    // ------------------------------------------
    void OnBeforeResizeOrModeChange();
    void OnAfterResizeOrModeChange(int width, int height, DisplayMode mode);
    void ReleaseFullScreenExclusiveIfActive();
    void AcquireFullScreenExclusiveIfAvailable();
#if defined(PLATFORM_WINDOWS)
    void EnforceFullscreenWindowPlacement(int left, int top, int width, int height, const wchar_t* phase);
#endif

    // ------------------------------------------
    // Vulkan utility helpers
    // ------------------------------------------
    QueueFamilyIndices     FindQueueFamilies(VkPhysicalDevice device) const;
    SwapChainSupportDetails QuerySwapChainSupport(VkPhysicalDevice device) const;
    bool                   IsDeviceSuitable(VkPhysicalDevice device) const;
    int                    RateDeviceSuitability(VkPhysicalDevice device) const;
    VkSurfaceFormatKHR     ChooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& available) const;
    VkPresentModeKHR       ChooseSwapPresentMode(const std::vector<VkPresentModeKHR>& available) const;
    VkExtent2D             ChooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities, uint32_t w, uint32_t h) const;
    VkFormat               FindDepthFormat() const;
    VkFormat               FindSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features) const;
    bool                   HasStencilComponent(VkFormat format) const;

    uint32_t FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const;

    VkCommandBuffer BeginSingleTimeCommands() const;
    void            EndSingleTimeCommands(VkCommandBuffer cmd) const;

    void CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                      VkBuffer& buffer, VkDeviceMemory& memory) const;
    void CopyBuffer(VkBuffer src, VkBuffer dst, VkDeviceSize size) const;

    VulkanTexture CreateTextureFromRGBA(const uint8_t* pixels, uint32_t width, uint32_t height,
                                        VkFormat format = VK_FORMAT_R8G8B8A8_SRGB);
    void          DestroyVulkanTexture(VulkanTexture& tex);

    void CreateImage(uint32_t width, uint32_t height, VkFormat format, VkImageTiling tiling,
                     VkImageUsageFlags usage, VkMemoryPropertyFlags props,
                     VkImage& image, VkDeviceMemory& memory,
                     VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) const;
    VkImageView CreateImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags) const;
    void TransitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout) const;
    void CopyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height) const;

    VkShaderModule  CreateShaderModuleFromSPIRV(const std::vector<uint32_t>& spirv) const;
    VkShaderModule  CreateShaderModuleFromGLSL(const std::string& glsl, VkShaderStageFlagBits stage) const;

    // Scene rendering
    inline void RenderGamePlay(float deltaTime);
    inline void RenderIntroMovie();

    // Validation layers
    bool          CheckValidationLayerSupport() const;
    static VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type,
        const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
        void* pUserData);

    // Exclusive fullscreen tracking and display mode helpers
    #if defined(PLATFORM_WINDOWS)
        bool         m_isExclusiveFullscreen      = false;                       // True while in exclusive fullscreen (ChangeDisplaySettings)
        DEVMODE      m_originalDesktopMode        = {};                          // Desktop mode captured before entering exclusive fullscreen
        std::wstring m_exclusiveMonitorDeviceName = {};                          // Adapter name used by ChangeDisplaySettingsExW (per-monitor, not always primary)

        // SavedWindowState — captured on first entry to borderless/exclusive fullscreen,
        // restored when returning to windowed mode via SetWindowedScreen().
        struct SavedWindowState {
            DWORD style{};
            DWORD exStyle{};
            RECT  rect{};
            bool  valid = false;
        };
        SavedWindowState m_savedWindowState;

        // VK_EXT_full_screen_exclusive support (Windows-only, optional)
        bool m_hasGetSurface2Ext     = false;  // VK_KHR_get_surface_capabilities2 was enabled at instance level
        bool m_supportsVkExclusiveFS = false;  // VK_EXT_full_screen_exclusive enabled at device level
        bool m_isVkExclusiveActive   = false;  // vkAcquireFullScreenExclusiveModeEXT currently held
    #endif

    // Set by the cross-platform SetDisplayMode() so CreateSwapChain knows to
    // chain VkSurfaceFullScreenExclusiveInfoEXT; the acquire/release and the
    // Win32 surface info above stay Windows-only.
    bool m_requestExclusiveMode = false;  // signals CreateSwapChain to chain VkSurfaceFullScreenExclusiveInfoEXT
};

// Global extern refs (mirrors DX11Renderer pattern)
extern std::shared_ptr<Renderer> renderer;
extern Debug debug;
extern std::atomic<bool> bResizeInProgress;
extern std::atomic<bool> bFullScreenTransition;

#endif // __USE_VULKAN__
