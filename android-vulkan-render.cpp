// -------------------------------------------------------------------------------------------------------------
// android-vulkan-render.cpp — Android Vulkan implementation
// -------------------------------------------------------------------------------------------------------------
// Platform-specific implementation of VulkanRenderer, split out of VULKAN_Renderer.cpp /
// VULKAN_RenderFrame.cpp (platform split, 24 Nov 2026) so that working on one platform
// means working in one file. This file is the platform: it contains NO platform guards
// and is compiled only on its platform (Linux/CMakeLists.txt, CrossPlatformGameEngine.vcxproj).
// The code below is moved verbatim from the shared files; behaviour is unchanged.
// -------------------------------------------------------------------------------------------------------------
#define NOMINMAX
#include "Includes.h"
#include "android-vulkan-render.h"
#include "AndroidApp.h" // GetNativeWindow (RecreateSurface refreshes the window)

#if defined(__USE_VULKAN__)

// External globals used by the moved code (mirrors VULKAN_Renderer.cpp / VULKAN_RenderFrame.cpp).
extern Debug debug;
extern ExceptionHandler exceptionHandler;
extern SystemUtils sysUtils;
extern ThreadManager threadManager;
extern SceneManager scene;
extern Configuration config;
extern GUIManager guiManager;
extern FXManager fxManager;
extern WindowMetrics winMetrics;
extern LightsManager lightsManager;
extern Model models[MAX_MODELS];
extern ScreenRecorder screenRecorder;
extern MoviePlayer moviePlayer;
extern Vector2 myMouseCoords;
extern std::atomic<bool> bResizeInProgress;
extern std::atomic<bool> bFullScreenTransition;

void VulkanRenderer::RenderBackgroundImage()
{
    // Background clear handled by the Vulkan render-pass clear colour
}

// All 2D drawing (shapes, text, blits, clipping, the per-frame overlay and movie frames) is shared
// with the other POSIX back-end: see linux-android-vulkan-2d.cpp.

void VulkanRenderer::CopyPlatformBgOverlayToStaging()
{
    // Linux/Android: the background overlay is never drawn (no D2D starfield),
    // so m_bgOverlayDirty stays false and this returns above; the shared
    // upload tail below is kept for symmetry with UploadOverlayToVulkan.
}

void VulkanRenderer::CopyPlatformOverlayToStaging()
{
    // Linux/Android: no D2D/WIC — the staging buffer already holds CPU RGBA
    // (movie frames are copied in by VULKAN_RenderFrame.cpp); upload it as-is.
}

void VulkanRenderer::ReleasePlatformD2DTexture(int textureId)
{
}

bool VulkanRenderer::LoadTextureFromFilePlatform(const std::wstring& filename, bool is2D, int textureId, const std::filesystem::path& fullPath)
{
    // Use stb_image if available (included at file scope above; the
    // implementation lives in VulkanModels.cpp).
    #if __has_include("stb_image.h")
        int w, h, ch;
        std::string path = fullPath.string();
        uint8_t* pixels = stbi_load(path.c_str(), &w, &h, &ch, STBI_rgb_alpha);
        if (!pixels) {
            debug.logLevelMessage(LogLevel::LOG_ERROR,
                L"[VulkanRenderer] stb_image failed to load: " + filename);
            return false;
        }
        // Phones often offer no BGRA sRGB swap chain, leaving a UNORM one that applies no gamma on write.  Sampling an sRGB
        // texture into it darkens and reddens the picture, so the texture's format follows the swap chain's.
        const bool srgbTarget = (m_swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || m_swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB);
        VulkanTexture tex = CreateTextureFromRGBA(pixels, static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                                                  srgbTarget ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM);
        stbi_image_free(pixels);
        if (!tex.isValid) return false;
        if (is2D) { DestroyVulkanTexture(m_textures2D[textureId]); m_textures2D[textureId] = tex; }
        else       { DestroyVulkanTexture(m_textures3D[textureId]); m_textures3D[textureId] = tex; }
        return true;
    #else
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[VulkanRenderer] stb_image not found. Cannot load texture on Linux/Android: " + filename);
        return false;
    #endif
}

bool VulkanRenderer::SetWindowedScreen()
{
    return true;
}

bool VulkanRenderer::SetFullExclusive(uint32_t width, uint32_t height)
{
    return Resize(width, height);
}

bool VulkanRenderer::SetFullScreen()
{
    return true; // handled by the platform windowing system
}

void VulkanRenderer::AcquireFullScreenExclusiveIfAvailable()
{
}

void VulkanRenderer::ReleaseFullScreenExclusiveIfActive()
{
}

void VulkanRenderer::ResetPlatformOverlayTargets()
{
}

void VulkanRenderer::RecreateSurface()
{
    // Refresh the window first: after APP_CMD_TERM_WINDOW / INIT_WINDOW
    // the glue hands out a new ANativeWindow and the stored pointer is
    // stale. (main.cpp currently quits on a post-start INIT_WINDOW, so
    // this normally returns the same window — but RecreateSurface must
    // not trust the cached pointer when the window was recreated.)
    ANativeWindow* window = AndroidApp::GetNativeWindow();
    if (window)
        m_nativeWindow = window;
    if (!m_nativeWindow) {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[VulkanRenderer] Cannot recreate surface: no native window.");
        throw std::runtime_error("[VulkanRenderer] Cannot recreate surface: no native window.");
    }
    if (m_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
    // CreateSurface ignores its argument and uses m_nativeWindow (see
    // below), mirroring the Linux branch which passes its stored window.
    CreateSurface(m_nativeWindow);
    debug.logLevelMessage(LogLevel::LOG_WARNING, L"[VulkanRenderer] Surface recreated after loss.");
}

void VulkanRenderer::CreatePlatformBackgroundOverlay(uint32_t width, uint32_t height, VkDeviceSize bufSize)
{
}

void VulkanRenderer::CreatePlatformBackgroundTarget(uint32_t width, uint32_t height, bool overlayOk)
{
}

bool VulkanRenderer::CreatePlatformOverlayTargets(uint32_t width, uint32_t height)
{
    // No WIC/D2D/DWrite on Android: overlay setup is vacuously OK.
    return true;
}

bool VulkanRenderer::GetPlatformVSyncEnabled() const
{
    return true;
}

void VulkanRenderer::AppendPlatformDeviceExtensions(std::vector<const char*>& enabledExtensions)
{
}

void VulkanRenderer::CreateSurface(NativeWindowHandle hwnd)
{
    VkAndroidSurfaceCreateInfoKHR ci{};
    ci.sType  = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    ci.window = m_nativeWindow;
    if (vkCreateAndroidSurfaceKHR(m_instance, &ci, nullptr, &m_surface) != VK_SUCCESS)
        throw std::runtime_error("[VulkanRenderer] Failed to create Android Vulkan surface.");

    debug.logLevelMessage(LogLevel::LOG_INFO, L"[VulkanRenderer] Surface created.");
}

void VulkanRenderer::ProbePlatformInstanceExtensions(std::vector<const char*>& extensions)
{
}

void VulkanRenderer::AppendPlatformSurfaceExtension(std::vector<const char*>& extensions)
{
    extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
}

void VulkanRenderer::ReleasePlatformD2DTextures()
{
}

void VulkanRenderer::RestorePlatformDisplayMode()
{
}

void VulkanRenderer::HidePlatformMouseCursor()
{
}

void VulkanRenderer::InitPlatformWindow(NativeWindowHandle hwnd, NativeInstanceHandle hInstance)
{
    m_nativeWindow = reinterpret_cast<ANativeWindow*>(hwnd);
}

void VulkanRenderer::InitPlatformDetails()
{
    osDetails.Platform.isAndroid = true;
}

void VulkanRenderer::CompositePlatformBackgroundOverlay(VkCommandBuffer cmd, VulkanFrameData& fd)
{
    (void)cmd; (void)fd; // Unused on Linux/Android.
}

void VulkanRenderer::BeginPlatformOverlayDraw()
{
}

bool VulkanRenderer::HasPlatformOverlayTarget() const
{
    return true;
}

// Refresh-rate overload used by the vector project's display settings: the window system here picks the refresh rate itself.
bool VulkanRenderer::SetFullExclusive(uint32_t width, uint32_t height, int /*refreshHz*/)
{
    return SetFullExclusive(width, height);
}

#endif // __USE_VULKAN__
