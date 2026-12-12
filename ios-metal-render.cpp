// -------------------------------------------------------------------------------------------------------------
// ios-metal-render.cpp — iOS Metal implementation
// -------------------------------------------------------------------------------------------------------------
// Platform-specific implementation of MetalRenderer, split out of METALRenderer.cpp /
// METAL_RenderFrame.cpp (platform split, Metal port 2 Dec 2026) so that working on one
// platform means working in one file. This file is the platform: it contains NO platform
// guards and is compiled only on its platform (Metal/CMakeLists.txt, iOS block).
// The code below is new for the Metal port (there was no iOS renderer before); the
// shapes mirror linux-vulkan-render.cpp wherever the two overlap (blit queue model,
// RenderPlatformOverlay order, display-mode sequence).
//
// What is iOS-specific here (the rest is shared Metal logic, identical in
// macos-metal-render.cpp by the platform-split pattern):
//   * CreateMetalLayerForUIView — returns the layer AppleApp.mm already created.
//   * HidePlatformMouseCursor — no-op (touch devices have no OS cursor).
//   * The window is always fullscreen; SetFullScreen / SetWindowedScreen are
//     no-ops and SetFullExclusive resizes.
//   * Safe area: the engine renders fullscreen and does NOT shift the GUI frame
//     in v1 (see AppleApp.h) — nothing here offsets for it.
// Text rasterisation is CoreText (shared with macOS — the same C API on both).
// -------------------------------------------------------------------------------------------------------------
#define NOMINMAX
#include "Includes.h"
#include "LoadingScreen.h"
#include "ios-metal-render.h"
#include "AppleApp.h"

#if defined(__USE_METAL__)

#include <Metal/Metal.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <Foundation/Foundation.hpp>

#include <CoreText/CoreText.h>
#include <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// External globals used below (mirrors linux-vulkan-render.cpp).
extern Debug debug;
extern SystemUtils sysUtils;
extern ThreadManager threadManager;
extern SceneManager scene;
extern Configuration config;
extern GUIManager guiManager;
extern FXManager fxManager;
extern MoviePlayer moviePlayer;

namespace
{
// wchar_t is UTF-32 on Apple — convert to UTF-8 for CFString / stb_image
// paths. (Same manual conversion as the TTSManager Apple backend;
// std::wstring_convert is deprecated in C++17.)
std::string WideToUtf8(const std::wstring& wide)
{
    std::string out;
    out.reserve(wide.size());
    for (wchar_t wc : wide)
    {
        const uint32_t cp = static_cast<uint32_t>(wc);
        if (cp < 0x80)
            out.push_back(static_cast<char>(cp));
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// Build a CoreText line for a string (shared by RasterizeTextPlatform and
// MeasureTextWidthPlatform). Returns nullptr on failure; the caller
// releases the line AND the font. fontName "" means the default ("Arial").
CTLineRef CreateCTLine(const std::wstring& text, const std::wstring& fontName,
                       float fontSize, bool bold, CTFontRef& outFont)
{
    outFont = nullptr;
    if (text.empty() || fontSize <= 0.0f)
        return nullptr;
    const std::string utf8 = WideToUtf8(text);
    const std::string fontUtf8 = fontName.empty() ? "Arial" : WideToUtf8(fontName);
    CFStringRef cfText = CFStringCreateWithCString(kCFAllocatorDefault, utf8.c_str(), kCFStringEncodingUTF8);
    CFStringRef cfFontName = CFStringCreateWithCString(kCFAllocatorDefault, fontUtf8.c_str(), kCFStringEncodingUTF8);
    if (!cfText || !cfFontName)
    {
        if (cfText) CFRelease(cfText);
        if (cfFontName) CFRelease(cfFontName);
        return nullptr;
    }
    CTFontRef font = CTFontCreateWithName(cfFontName, static_cast<CGFloat>(fontSize), nullptr);
    CFRelease(cfFontName);
    if (!font)
    {
        CFRelease(cfText);
        return nullptr;
    }
    if (bold)
    {
        // Bold variant of the same face; falls back to the regular face
        // when the family has no bold (CreateCopy returns nullptr then —
        // the null check below keeps the regular font).
        CTFontRef boldFont = CTFontCreateCopyWithSymbolicTraits(font, 0.0, nullptr,
            kCTFontBoldTrait, kCTFontBoldTrait);
        if (boldFont)
        {
            CFRelease(font);
            font = boldFont;
        }
    }
    CFMutableAttributedStringRef attr = CFAttributedStringCreateMutable(kCFAllocatorDefault, 0);
    CFAttributedStringReplaceString(attr, CFRangeMake(0, 0), cfText);
    CFRelease(cfText);
    CFAttributedStringSetAttribute(attr, CFRangeMake(0, CFAttributedStringGetLength(attr)),
        kCTFontAttributeName, font);
    CTLineRef line = CTLineCreateWithAttributedString(attr);
    CFRelease(attr);
    if (!line)
    {
        CFRelease(font);
        return nullptr;
    }
    outFont = font;
    return line;
}

// Blit one 2D texture at a dest rect (the Blit2DObjectToSize the base class
// does not declare for Metal — the Linux file calls the VulkanRenderer
// member; here the same logic goes through EnqueueMetalBlit directly).
// File-local because it is only needed by RenderPlatformOverlay below.
void MetalBlitObjectToSize(MetalRenderer* renderer, BlitObj2DIndexType index,
                           int x, int y, int w, int h)
{
    const int idx = static_cast<int>(index);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !renderer->m_textures2D[idx].isValid) return;
    if (w <= 0 || h <= 0) return;
    renderer->EnqueueMetalBlit(idx,
        static_cast<float>(x), static_cast<float>(y),
        static_cast<float>(w), static_cast<float>(h),
        0.0f, 0.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f);
}
} // namespace

// -------------------------------------------------------------------------------------------------------------
// Layer + window
// -------------------------------------------------------------------------------------------------------------

void* MetalRenderer::CreateMetalLayerForUIView(void* uiView)
{
    // The layer already exists: AppleApp.mm creates the UIView with
    // +layerClass returning CAMetalLayer, before the engine thread starts.
    // There is no C++ way to ask a UIView for its layer (that needs ObjC),
    // and no need to — the shared accessor returns it. uiView is accepted
    // for symmetry with the macOS twin and ignored (a view that is not
    // AppleApp's view means the caller is confused, but the layer is still
    // the right one).
    (void)uiView;
    return AppleApp::GetMetalLayer();
}

void MetalRenderer::UpdateMetalLayerDrawableSize(void* layer, uint32_t width, uint32_t height, float scale)
{
    CA::MetalLayer* metalLayer = static_cast<CA::MetalLayer*>(layer);
    if (!metalLayer || width == 0 || height == 0)
        return;
    // drawableSize is in pixels: the render target size IS the pixel size
    // (the engine renders at the configured resolution and the compositor
    // upscales to the window). contentsScale tracks the backing factor so
    // any CoreAnimation content on the layer stays sharp.
    metalLayer->setDrawableSize(NS::Size{ static_cast<double>(width), static_cast<double>(height) });
    metalLayer->setContentsScale(static_cast<double>(scale > 0.0f ? scale : 1.0f));
}

bool MetalRenderer::InitPlatformWindow(NativeWindowHandle hwnd, NativeInstanceHandle hInstance)
{
    (void)hInstance;  // No instance handle on Apple (nullptr from main.cpp).
    // hwnd carries the CAMetalLayer* (main.cpp's AppleApp_RunEngine sets
    // it from AppleApp::GetMetalLayer()). The view and scale come from
    // the same shared accessors — never owned here.
    if (!hwnd)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[MetalRenderer] InitPlatformWindow: null CAMetalLayer handle");
        return false;
    }
    m_metalLayer = hwnd;
    m_nativeView = AppleApp::GetNativeView();
    m_contentScale = AppleApp::GetContentScale();
    if (m_contentScale <= 0.0f)
        m_contentScale = 1.0f;
    return true;
}

void MetalRenderer::HidePlatformMouseCursor()
{
    // No-op on iOS: touch devices have no OS cursor to hide.
}

// -------------------------------------------------------------------------------------------------------------
// Display modes
// -------------------------------------------------------------------------------------------------------------

bool MetalRenderer::SetWindowedScreen()
{
    // The UIWindow is fullscreen by construction; "windowed" has no
    // meaning on iOS, so there is nothing to change.
    return true;
}

bool MetalRenderer::SetFullExclusive(uint32_t width, uint32_t height)
{
    // Exclusive fullscreen does not exist on Metal — the CAMetalLayer is
    // always presented through the window, and full-screen exclusive
    // modes are a known CPGE crash area on every platform. The closest
    // well-defined behaviour is the resize (the window can be made
    // fullscreen by the user / window manager instead).
    return Resize(width, height);
}

bool MetalRenderer::SetFullScreen()
{
    // The UIWindow is fullscreen by construction; the renderer has
    // nothing to rebuild — the layer just gets a new drawableSize on
    // rotation / resize.
    return true;
}

bool MetalRenderer::SetDisplayMode()
{
    const DisplayMode mode = static_cast<DisplayMode>(std::clamp(config.myConfig.displayMode, 0, 2));
    return SetDisplayMode(
        mode,
        config.myConfig.resolutionWidth,
        config.myConfig.resolutionHeight,
        config.myConfig.refreshRate);
}

bool MetalRenderer::SetDisplayMode(DisplayMode mode, int width, int height, int /*refreshHz*/)
{
    // Sequence mirrors Vulkan (VULKAN_Renderer.cpp): wait for the GPU,
    // then change mode. Metal has no exclusive-fullscreen acquisition and
    // no m_requestExclusiveMode (a Vulkan-only member) — the exclusive
    // arm is just the resize, and the layer needs no rebuild either way.
    WaitForGPUToFinish();

    bool result = false;
    switch (mode)
    {
        case DisplayMode::Windowed:
            result = SetWindowedScreen();
            break;

        case DisplayMode::BorderlessFullscreen:
            result = SetFullScreen();
            break;

        case DisplayMode::ExclusiveFullscreen:
            if (width > 0 && height > 0) {
                result = SetFullExclusive(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
            } else {
                debug.logLevelMessage(LogLevel::LOG_ERROR,
                    L"[MetalRenderer] SetDisplayMode: invalid exclusive fullscreen dimensions");
                return false;
            }
            break;

        default:
            debug.logLevelMessage(LogLevel::LOG_WARNING,
                L"[MetalRenderer] SetDisplayMode: unknown mode — ignoring");
            return false;
    }

    // Reposition the GameMenu to the far right of the new resolution.
    if (result)
        guiManager.OnWindowResize(iOrigWidth, iOrigHeight);
    return result;
}

// -------------------------------------------------------------------------------------------------------------
// Clip rect + 2D primitives (CPU overlay rasteriser in the core)
// -------------------------------------------------------------------------------------------------------------

void MetalRenderer::PushClipRect(float x, float y, float w, float h)
{
    ClipRect c;
    c.x = x; c.y = y; c.w = w; c.h = h; c.active = true;
    m_clipStack.push_back(c);
}

void MetalRenderer::PopClipRect()
{
    if (!m_clipStack.empty())
        m_clipStack.pop_back();
}

void MetalRenderer::DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D)
{
    if (!is2D) return;
    OverlayFillRect(static_cast<int>(position.x), static_cast<int>(position.y),
                    static_cast<int>(size.x), static_cast<int>(size.y), color);
}

void MetalRenderer::DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled)
{
    if (radius <= 0.0f) return;
    OverlayDrawCircle(static_cast<int>(std::lround(center.x)), static_cast<int>(std::lround(center.y)),
                      static_cast<int>(std::ceil(radius)), color, filled);
}

void MetalRenderer::DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                              const MyColor& color, float thickness, bool is2D)
{
    if (!is2D) return;
    // The CPU rasteriser has no line primitive, so the quadratic Bézier is
    // sampled and a filled disc of radius thickness/2 is drawn at each
    // sample — uniform thickness along the whole curve. The step count
    // follows the curve length so long curves stay smooth and short ones
    // stay cheap (8..256 samples).
    const float dx = endX - startX, dy = endY - startY;
    const float approxLen = std::sqrt(dx * dx + dy * dy) +
        std::fabs(ctrlX - (startX + endX) * 0.5f) + std::fabs(ctrlY - (startY + endY) * 0.5f);
    const int steps = std::clamp(static_cast<int>(approxLen / 2.0f), 8, 256);
    const float radius = std::max(thickness * 0.5f, 0.5f);
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float mt = 1.0f - t;
        const float x = mt * mt * startX + 2.0f * mt * t * ctrlX + t * t * endX;
        const float y = mt * mt * startY + 2.0f * mt * t * ctrlY + t * t * endY;
        const int ix = static_cast<int>(std::lround(x));
        const int iy = static_cast<int>(std::lround(y));
        if (radius <= 1.0f)
            OverlayBlendPixel(ix, iy, color.r, color.g, color.b, color.a);
        else
            OverlayDrawCircle(ix, iy, static_cast<int>(std::ceil(radius)), color, true);
    }
}

void MetalRenderer::DrawFilledPolygon(const Vector2* points, int count, const MyColor& color)
{
    // No 2D overlay surface with a polygon primitive on Metal: defer to
    // the portable scanline fallback (mirrors Linux).
    Renderer::DrawFilledPolygon(points, count, color);
}

void MetalRenderer::DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color)
{
    for (int i = 0; i < n; ++i) DrawFilledPolygon(polys[i], counts[i], color);
}

// -------------------------------------------------------------------------------------------------------------
// Text (core cache + CoreText rasterisation below; GPU blit quads)
// -------------------------------------------------------------------------------------------------------------

void MetalRenderer::DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize)
{
    uint32_t w = 0, h = 0;
    MetalTexture tex = AcquireTextTexture(text, L"", FontSize, false, w, h);
    if (!tex.isValid || w == 0 || h == 0) return;
    EnqueueMetalBlitTexture(tex.texture,
        position.x, position.y, static_cast<float>(w), static_cast<float>(h),
        0.0f, 0.0f, 1.0f, 1.0f,
        color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
}

void MetalRenderer::DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize)
{
    // Sized overload: the rasterised text is fitted into the given rect
    // (the 2D quad stretches it — the same behaviour as the D2D reference,
    // which draws into the rect).
    uint32_t w = 0, h = 0;
    MetalTexture tex = AcquireTextTexture(text, L"", FontSize, false, w, h);
    if (!tex.isValid || w == 0 || h == 0) return;
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    EnqueueMetalBlitTexture(tex.texture,
        position.x, position.y, size.x, size.y,
        0.0f, 0.0f, 1.0f, 1.0f,
        color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
}

void MetalRenderer::DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color,
                                       const float FontSize, float controlWidth, float controlHeight, bool bold)
{
    const float textW = CalculateTextWidth(text, FontSize, controlWidth);
    const float textH = CalculateTextHeight(text, FontSize, controlHeight);
    const float x = position.x + (controlWidth - textW) * 0.5f;
    const float y = position.y + (controlHeight - textH) * 0.5f;
    uint32_t w = 0, h = 0;
    MetalTexture tex = AcquireTextTexture(text, L"", FontSize, bold, w, h);
    if (!tex.isValid || w == 0 || h == 0) return;
    EnqueueMetalBlitTexture(tex.texture,
        x, y, static_cast<float>(w), static_cast<float>(h),
        0.0f, 0.0f, 1.0f, 1.0f,
        color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
}

void MetalRenderer::DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color,
                                       const float FontSize, const std::wstring& fontName)
{
    uint32_t w = 0, h = 0;
    MetalTexture tex = AcquireTextTexture(text, fontName, FontSize, false, w, h);
    if (!tex.isValid || w == 0 || h == 0) return;
    EnqueueMetalBlitTexture(tex.texture,
        position.x, position.y, static_cast<float>(w), static_cast<float>(h),
        0.0f, 0.0f, 1.0f, 1.0f,
        color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
}

void MetalRenderer::DrawMyTextStyled(const std::wstring& text, const Vector2& position, const MyColor& color, const TextRenderStyle& style)
{
    // Italic / underline / strikethrough are not rendered by the CoreText
    // rasteriser v1 (it draws the face at the requested size and weight
    // only) — they are accepted and ignored, not silently misrendered as
    // something else. Centered means centred across the full render-target
    // width (see TextRenderStyle in Renderer.h).
    uint32_t w = 0, h = 0;
    MetalTexture tex = AcquireTextTexture(text, style.fontName, style.fontSize, style.bold, w, h);
    if (!tex.isValid || w == 0 || h == 0) return;
    float x = position.x;
    if (style.centered)
        x = (static_cast<float>(iOrigWidth) - static_cast<float>(w)) * 0.5f;
    EnqueueMetalBlitTexture(tex.texture,
        x, position.y, static_cast<float>(w), static_cast<float>(h),
        0.0f, 0.0f, 1.0f, 1.0f,
        color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
}

void MetalRenderer::DrawTexture(int textureId, const Vector2& position, const Vector2& size,
                                const MyColor& tintColor, bool is2D)
{
    // Mirrors Windows: only 2D textures draw here (3D textures have their
    // own path). Tint RGB travels in the vertex colour, tint alpha in the
    // vertex alpha — the same quad path as the blits, no special case.
    if (!is2D) return;
    if (textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_textures2D[textureId].isValid) return;
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    EnqueueMetalBlit(textureId,
        position.x, position.y, size.x, size.y,
        0.0f, 0.0f, 1.0f, 1.0f,
        tintColor.r / 255.0f, tintColor.g / 255.0f, tintColor.b / 255.0f, tintColor.a / 255.0f);
}

float MetalRenderer::GetCharacterWidth(wchar_t character, float FontSize)
{
    return MeasureTextWidthPlatform(std::wstring(1, character), L"", FontSize, false);
}

float MetalRenderer::GetCharacterWidth(wchar_t character, float FontSize, const std::wstring& fontName)
{
    return MeasureTextWidthPlatform(std::wstring(1, character), fontName, FontSize, false);
}

float MetalRenderer::GetCharacterWidth(wchar_t character, float FontSize, bool bold)
{
    return MeasureTextWidthPlatform(std::wstring(1, character), L"", FontSize, bold);
}

float MetalRenderer::CalculateTextWidth(const std::wstring& text, float FontSize, float containerWidth)
{
    (void)containerWidth;  // No wrapping in the Metal text path — the full width is returned.
    return MeasureTextWidthPlatform(text, L"", FontSize, false);
}

float MetalRenderer::CalculateTextHeight(const std::wstring& text, float FontSize, float containerHeight)
{
    (void)text; (void)containerHeight;
    // One line at the requested size: CoreText line height is ~1.2x the
    // point size (ascent + descent + leading). The text texture's own
    // height (from AcquireTextTexture) is the exact value where it matters.
    return FontSize * 1.2f;
}

// -------------------------------------------------------------------------------------------------------------
// 2D blits (Phase C pattern: enqueue to a per-frame queue, replayed inside the pass)
// -------------------------------------------------------------------------------------------------------------

void MetalRenderer::Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color)
{
    if (pixelSize <= 0.0f) return;
    // Draw against the 1x1 white fallback texture: the 2D fragment shader
    // multiplies texture x vertex colour, so white x colour = colour.
    // (EnqueueMetalBlit rejects texIndex -1, so the texture pointer goes
    // through EnqueueMetalBlitTexture directly — unlike Linux, where -1
    // means the default texture.)
    void* white = GetDefaultDiffuseTexture();
    if (!white) return;
    EnqueueMetalBlitTexture(white,
        static_cast<float>(x), static_cast<float>(y), pixelSize, pixelSize,
        0.0f, 0.0f, 1.0f, 1.0f,
        std::clamp(color.x, 0.0f, 1.0f), std::clamp(color.y, 0.0f, 1.0f),
        std::clamp(color.z, 0.0f, 1.0f), std::clamp(color.w, 0.0f, 1.0f));
}

void MetalRenderer::Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iDestW <= 0 || iDestH <= 0) return;
    // Clamp zoom factor to valid range (0.0-0.75), mirroring Windows.
    float z = std::clamp(zoomFactor, 0.0f, 0.75f);
    // Float centre crop — never rounded (OpenGL reference), so the zoom
    // glides without 1-pixel stutter.
    float texW = static_cast<float>(m_textures2D[idx].width);
    float texH = static_cast<float>(m_textures2D[idx].height);
    float srcW = texW * (1.0f - z);
    float srcH = texH * (1.0f - z);
    float srcX = (texW - srcW) * 0.5f;
    float srcY = (texH - srcH) * 0.5f;
    EnqueueMetalBlit(idx,
        static_cast<float>(iDestX), static_cast<float>(iDestY),
        static_cast<float>(iDestW), static_cast<float>(iDestH),
        srcX / texW, srcY / texH, (srcX + srcW) / texW, (srcY + srcH) / texH,
        1.0f, 1.0f, 1.0f, 1.0f);
}

void MetalRenderer::Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iWidth <= 0 || iHeight <= 0) return;
    float texW = static_cast<float>(m_textures2D[idx].width);
    float texH = static_cast<float>(m_textures2D[idx].height);
    if (texW <= 0.0f || texH <= 0.0f) return;
    // Wrapped scroll offset as a fraction, kept in float (no integer
    // truncation) so the scroll moves smoothly. Two-part split, mirroring
    // Windows: part 1 is source columns [xOff, 1) at the left of the dest
    // rect, part 2 wraps source columns [0, xOff) to the right of part 1.
    float wrappedFrac = scrollFraction - std::floor(scrollFraction);
    float xOffFrac = reverseDirection ? wrappedFrac : (1.0f - wrappedFrac);
    xOffFrac -= std::floor(xOffFrac);
    float destW1 = (1.0f - xOffFrac) * static_cast<float>(iWidth);
    EnqueueMetalBlit(idx,
        static_cast<float>(iX), static_cast<float>(iY), destW1, static_cast<float>(iHeight),
        xOffFrac, 0.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 1.0f);
    if (destW1 < static_cast<float>(iWidth))
    {
        EnqueueMetalBlit(idx,
            static_cast<float>(iX) + destW1, static_cast<float>(iY),
            static_cast<float>(iWidth) - destW1, static_cast<float>(iHeight),
            0.0f, 0.0f, xOffFrac, 1.0f,
            1.0f, 1.0f, 1.0f, 1.0f);
    }
}

void MetalRenderer::Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iTileIndex < 0 || iTileSizeX <= 0 || iTileSizeY <= 0) return;
    int texW = static_cast<int>(m_textures2D[idx].width);
    int texH = static_cast<int>(m_textures2D[idx].height);
    if (texW <= 0 || texH <= 0) return;
    int tilesPerRow = texW / iTileSizeX;
    int tilesPerCol = texH / iTileSizeY;
    if (tilesPerRow <= 0 || tilesPerCol <= 0) return;
    int tileCol = iTileIndex % tilesPerRow;
    int tileRow = iTileIndex / tilesPerRow;
    if (tileRow >= tilesPerCol) return;                                        // Out-of-range index — guard against corrupt map data
    // Tile sub-rect (the Blit2DObjectAtOffset the base class does not
    // declare for Metal, inlined here): clamped to the texture so a bad
    // offset cannot sample outside it.
    const float fTexW = static_cast<float>(texW);
    const float fTexH = static_cast<float>(texH);
    float srcX = std::min(static_cast<float>(tileCol * iTileSizeX), fTexW);
    float srcY = std::min(static_cast<float>(tileRow * iTileSizeY), fTexH);
    float srcW = std::min(static_cast<float>(iTileSizeX), fTexW - srcX);
    float srcH = std::min(static_cast<float>(iTileSizeY), fTexH - srcY);
    if (srcW <= 0.0f || srcH <= 0.0f) return;
    EnqueueMetalBlit(idx,
        static_cast<float>(iDestX), static_cast<float>(iDestY), srcW, srcH,
        srcX / fTexW, srcY / fTexH, (srcX + srcW) / fTexW, (srcY + srcH) / fTexH,
        1.0f, 1.0f, 1.0f, 1.0f);
}

void MetalRenderer::Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iWidth <= 0 || iHeight <= 0) return;
    EnqueueMetalBlit(idx,
        static_cast<float>(iX), static_cast<float>(iY),
        static_cast<float>(iWidth), static_cast<float>(iHeight),
        0.0f, 0.0f, 1.0f, 1.0f,
        1.0f, 1.0f, 1.0f, std::clamp(alpha, 0.0f, 1.0f));
}

void MetalRenderer::Blit2DWrappedObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY, int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY)
{
    int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iTileSizeX <= 0 || iTileSizeY <= 0 || iXOffset < 0 || iYOffset < 0) return;
    float texW = static_cast<float>(m_textures2D[idx].width);
    float texH = static_cast<float>(m_textures2D[idx].height);
    // Clamp the source rect to the texture so a bad offset cannot sample
    // outside it (the sampler is REPEAT, so unclamped UVs would wrap).
    float srcX = std::min(static_cast<float>(iXOffset), texW);
    float srcY = std::min(static_cast<float>(iYOffset), texH);
    float srcW = std::min(static_cast<float>(iTileSizeX), texW - srcX);
    float srcH = std::min(static_cast<float>(iTileSizeY), texH - srcY);
    if (srcW <= 0.0f || srcH <= 0.0f) return;
    EnqueueMetalBlit(idx,
        static_cast<float>(iBlitX), static_cast<float>(iBlitY), srcW, srcH,
        srcX / texW, srcY / texH, (srcX + srcW) / texW, (srcY + srcH) / texH,
        1.0f, 1.0f, 1.0f, 1.0f);
}

// -------------------------------------------------------------------------------------------------------------
// Texture loading (stb_image; implementation in METALModels.cpp)
// -------------------------------------------------------------------------------------------------------------

bool MetalRenderer::LoadTextureFromFilePlatform(const std::wstring& filename, bool is2D, int textureId, const std::filesystem::path& fullPath)
{
    if (textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS)
        return false;
#if __has_include("stb_image.h")
    int w, h, ch;
    std::string path = fullPath.string();
    uint8_t* pixels = stbi_load(path.c_str(), &w, &h, &ch, STBI_rgb_alpha);
    if (!pixels) {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[MetalRenderer] stb_image failed to load: " + filename);
        return false;
    }
    MetalTexture tex = CreateTextureFromRGBA(pixels, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    stbi_image_free(pixels);
    if (!tex.isValid) return false;
    if (is2D) { DestroyMetalTexture(m_textures2D[textureId]); m_textures2D[textureId] = tex; }
    else       { DestroyMetalTexture(m_textures3D[textureId]); m_textures3D[textureId] = tex; }
    return true;
#else
    debug.logLevelMessage(LogLevel::LOG_WARNING,
        L"[MetalRenderer] stb_image not found. Cannot load texture on iOS: " + filename);
    return false;
#endif
}

// -------------------------------------------------------------------------------------------------------------
// Overlay hooks (CPU buffers -> GPU textures)
// -------------------------------------------------------------------------------------------------------------

void MetalRenderer::BeginPlatformOverlayDraw()
{
    // Clear the CPU overlay buffers to transparent black so CPU primitives
    // (rects / circles / curves) and the movie frame do not accumulate
    // across frames. The dirty flags are NOT simply cleared: when the
    // previous frame wrote into a buffer, the cleared buffer must still be
    // uploaded once, or the texture would keep showing the previous
    // frame's content (a stale rect / movie frame). So the flags are
    // preserved across the clear — anything that writes afterwards sets
    // them again anyway, and UploadPlatformOverlays clears them after the
    // upload. A frame that draws nothing therefore uploads nothing.
    const bool wasDirty = m_overlayDirty;
    const bool bgWasDirty = m_bgOverlayDirty;
    if (!m_overlayCpu.empty())
        std::memset(m_overlayCpu.data(), 0, m_overlayCpu.size());
    if (!m_bgOverlayCpu.empty())
        std::memset(m_bgOverlayCpu.data(), 0, m_bgOverlayCpu.size());
    m_overlayDirty = wasDirty;
    m_bgOverlayDirty = bgWasDirty;
}

void MetalRenderer::RenderBackgroundImage()
{
    // Background clear handled by the Metal render-pass clear colour, and
    // the IMG_GAMEINTRO1 background blit runs in the main pass (RenderFrame).
}

void MetalRenderer::RenderPlatformOverlay()
{
    // Intro movie — mirrors the Windows / Linux RenderPlatformOverlay
    // cases: the movie frame is copied into the CPU overlay buffer here
    // (pre-pass) and uploaded by UploadPlatformOverlays() right after this
    // call. RenderIntroMovie() itself guards on IsPlaying / paused playback.
    if (scene.stSceneType == SceneType::SCENE_INTRO ||
        scene.stSceneType == SceneType::SCENE_INTRO_MOVIE)
    {
        if (moviePlayer.IsPlaying())
            RenderIntroMovie();
    }
    if (gameplayPlaybackActive)
        RenderIntroMovie();

    // Stale movie frame clear (Phase C, 25 Nov 2026): when a movie stops,
    // the overlay texture still holds its last decoded frame, and the
    // frame draws that texture fullscreen every frame. On Windows the D2D
    // overlay is re-cleared to transparent each frame, but on Metal the
    // CPU buffer is only rewritten by primitives / the movie — the stale
    // frame (opaque, alpha 255) would otherwise cover the GameTitle
    // background and the 3D scene for the rest of the run. Clear the CPU
    // buffer to transparent black once, on the first frame after the movie
    // stops; UploadPlatformOverlays (called right after this) uploads it.
    // (BeginPlatformOverlayDraw above already cleared the buffer this
    // frame; this is the transition-frame safety net that also forces the
    // upload via m_overlayDirty, in case the clear above was skipped.)
    // Paused gameplay playback keeps its frame.
    {
        static bool s_movieWasPlaying = false;
        bool moviePlaying = moviePlayer.IsPlaying() ||
            (gameplayPlaybackActive && moviePlayer.IsPaused());
        if (moviePlaying)
        {
            s_movieWasPlaying = true;
        }
        else if (s_movieWasPlaying)
        {
            s_movieWasPlaying = false;
            if (m_overlayWidth > 0 && m_overlayHeight > 0 && !m_overlayCpu.empty())
            {
                std::memset(m_overlayCpu.data(), 0, m_overlayCpu.size());
                m_overlayDirty = true;
            }
        }
    }

    // GameTitle background zoom + TSOO fade strobe — mirrors the Windows
    // RenderPlatformOverlay background block. The zoomed IMG_GAMEINTRO1 is
    // routed to the background blit queue (m_drawToBackground) so it replays
    // before the 3D models; without this the frame skips the plain
    // background blit while zoom is active (bBgZoomActive) and nothing would
    // draw the background at all. The TSOO strobe stays on the overlay
    // queue (in front of 3D), as on Windows.
    if (scene.stSceneType == SceneType::SCENE_GAMETITLE &&
        threadManager.threadVars.bLoaderTaskFinished.load())
    {
        if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_GAMEINTRO1)))
        {
            m_drawToBackground = true;
            fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_GAMEINTRO1), 0, 0, iOrigWidth, iOrigHeight);
            m_drawToBackground = false;
        }
        int startX = (iOrigWidth - 536) / 2; // Centered horizontally
        int startY = (iOrigHeight - 466) / 2; // Centered vertically
        if (fxManager.IsImageFadeStrobeActive(BlitObj2DIndexType::IMG_TSOO))
            fxManager.RenderImageFadeStrobe(BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
        else
            MetalBlitObjectToSize(this, BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
    }

    // Scene 2D and GUI rendered via the native Metal blit queue (Phase C
    // pattern). On the loaded GameTitle screen the Render2D blits
    // (starfield dots, fireworks particles) are routed to the background
    // queue so they sit behind the 3D models, as the Windows background
    // overlay does; in every other scene they stay on the overlay queue
    // (in front of 3D).
    bool bg2D = (scene.stSceneType == SceneType::SCENE_GAMETITLE &&
                 threadManager.threadVars.bLoaderTaskFinished.load());
    m_drawToBackground = bg2D;
    try { fxManager.Render2D(); } catch (...) {} // intentional silent swallow (per-frame path)
    m_drawToBackground = false;
    LoadingScreen::Draw(*this, iOrigWidth, iOrigHeight, true);   // loading.png + animation (only while loading)
    try { guiManager.Render();  } catch (...) {} // intentional silent swallow (per-frame path)
}

void MetalRenderer::UploadPlatformOverlays()
{
    // The CPU buffers are filled by RenderPlatformOverlay (movie frames,
    // CPU primitives); upload the dirty ones with replaceRegion. Both
    // uploads early-return when their texture is invalid or not dirty, so
    // this is a no-op on frames nothing wrote.
    if (!m_device)
        return;
    if (m_overlayDirty && m_overlayTexture.isValid && !m_overlayCpu.empty() &&
        m_overlayWidth > 0 && m_overlayHeight > 0)
    {
        MTL::Texture* tex = static_cast<MTL::Texture*>(m_overlayTexture.texture);
        tex->replaceRegion(MTL::Region::Make2D(0, 0, m_overlayWidth, m_overlayHeight), 0,
            m_overlayCpu.data(), static_cast<NS::UInteger>(m_overlayWidth) * 4);
        m_overlayDirty = false;
    }
    if (m_bgOverlayDirty && m_bgOverlayTexture.isValid && !m_bgOverlayCpu.empty() &&
        m_overlayWidth > 0 && m_overlayHeight > 0)
    {
        MTL::Texture* tex = static_cast<MTL::Texture*>(m_bgOverlayTexture.texture);
        tex->replaceRegion(MTL::Region::Make2D(0, 0, m_overlayWidth, m_overlayHeight), 0,
            m_bgOverlayCpu.data(), static_cast<NS::UInteger>(m_overlayWidth) * 4);
        m_bgOverlayDirty = false;
    }
}

void MetalRenderer::CompositePlatformBackgroundOverlay(void* encoder)
{
    // Draw the background overlay texture (starfield, behind the 3D
    // models) as a fullscreen quad inside the main render pass, using the
    // same 2D pipeline + unit quad as the blit replay. The bg overlay
    // texture is RGBA8; the 2D fragment shader multiplies texture x vertex
    // colour (white here), so the texture draws as-is.
    if (!encoder || !m_bgOverlayTexture.isValid || !m_2dPipeline || !m_quadVertexBuffer)
        return;
    MTL::RenderCommandEncoder* enc = static_cast<MTL::RenderCommandEncoder*>(encoder);
    enc->setRenderPipelineState(static_cast<MTL::RenderPipelineState*>(m_2dPipeline));
    enc->setDepthStencilState(static_cast<MTL::DepthStencilState*>(m_depthStencilStateNoWrite));
    enc->setVertexBuffer(static_cast<MTL::Buffer*>(m_quadVertexBuffer), 0, 0);
    if (m_samplerLinear)
        enc->setFragmentSamplerState(static_cast<MTL::SamplerState*>(m_samplerLinear), 0);
    enc->setFragmentTexture(static_cast<MTL::Texture*>(m_bgOverlayTexture.texture), 0);
    const float pc[7] = {
        static_cast<float>(m_renderTargetWidth),
        static_cast<float>(m_renderTargetHeight),
        0.0f, 0.0f,
        static_cast<float>(m_renderTargetWidth),
        static_cast<float>(m_renderTargetHeight),
        1.0f
    };
    enc->setVertexBytes(pc, sizeof(pc), 1);
    enc->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4));
}

void MetalRenderer::CopyPlatformOverlayToStaging()
{
    // No-op on Metal: the CPU overlay buffer IS the staging (UploadPlatformOverlays
    // uploads it directly with replaceRegion — there is no separate staging copy).
}

void MetalRenderer::CopyPlatformBgOverlayToStaging()
{
    // No-op on Metal (see CopyPlatformOverlayToStaging).
}

bool MetalRenderer::CreatePlatformOverlayTargets(uint32_t width, uint32_t height)
{
    // Overlay resources are core-owned (CreateOverlayResources, called from
    // Initialize / Resize); there is no per-platform target to create.
    (void)width; (void)height;
    return true;
}

void MetalRenderer::ResetPlatformOverlayTargets()
{
}

void MetalRenderer::ReleasePlatformOverlayResources()
{
    // No per-platform overlay state on Metal: the blit vertex buffers live
    // in MetalFrameData (core) and the overlay textures are core-owned.
}

void MetalRenderer::RestorePlatformDisplayMode()
{
}

// -------------------------------------------------------------------------------------------------------------
// Text rasterisation (CoreText C API — shared with iOS)
// -------------------------------------------------------------------------------------------------------------

bool MetalRenderer::RasterizeTextPlatform(const std::wstring& text, const std::wstring& fontName,
                                          float fontSize, bool bold,
                                          std::vector<uint8_t>& outRgba, uint32_t& outWidth, uint32_t& outHeight)
{
    outRgba.clear();
    outWidth = 0;
    outHeight = 0;
    CTFontRef font = nullptr;
    CTLineRef line = CreateCTLine(text, fontName, fontSize, bold, font);
    if (!line)
        return false;

    double ascent = 0.0, descent = 0.0, leading = 0.0;
    const double width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
    const double height = ascent + descent + leading;
    const uint32_t w = static_cast<uint32_t>(std::ceil(width));
    const uint32_t h = static_cast<uint32_t>(std::ceil(height));
    if (w == 0 || h == 0)
    {
        CFRelease(line);
        CFRelease(font);
        return false;
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 0);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    // RGBA8, straight byte order (32Big + PremultipliedLast => memory
    // bytes R,G,B,A). The context premultiplies; the unpremultiply pass
    // below converts back to straight alpha for the 2D shader.
    CGContextRef ctx = CGBitmapContextCreate(rgba.data(), w, h, 8, w * 4, cs,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    if (!ctx)
    {
        CFRelease(line);
        CFRelease(font);
        return false;
    }
    // CoreGraphics origin is bottom-left; flip so the text reads top-down
    // into the row-major RGBA buffer (row 0 = top) and draw at the baseline.
    CGContextTranslateCTM(ctx, 0, static_cast<CGFloat>(h));
    CGContextScaleCTM(ctx, 1.0, -1.0);
    CGContextSetTextPosition(ctx, 0, static_cast<CGFloat>(ascent));
    CTLineDraw(line, ctx);
    CFRelease(line);
    CGContextRelease(ctx);

    // Unpremultiply: the bitmap context premultiplies RGB by alpha, but
    // the 2D shader expects straight alpha (it multiplies texture x vertex
    // colour under src-over blending). Opaque glyphs are untouched (a=255);
    // only antialiased edges (0<a<255) are rescaled.
    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
    {
        const uint8_t a = rgba[i + 3];
        if (a == 0)
        {
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 0;
        }
        else if (a < 255)
        {
            rgba[i]     = static_cast<uint8_t>(std::min(255, (static_cast<int>(rgba[i]) * 255) / a));
            rgba[i + 1] = static_cast<uint8_t>(std::min(255, (static_cast<int>(rgba[i + 1]) * 255) / a));
            rgba[i + 2] = static_cast<uint8_t>(std::min(255, (static_cast<int>(rgba[i + 2]) * 255) / a));
        }
    }
    CFRelease(font);

    outRgba = std::move(rgba);
    outWidth = w;
    outHeight = h;
    return true;
}

float MetalRenderer::MeasureTextWidthPlatform(const std::wstring& text, const std::wstring& fontName, float fontSize, bool bold)
{
    if (text.empty() || fontSize <= 0.0f)
        return 0.0f;
    CTFontRef font = nullptr;
    CTLineRef line = CreateCTLine(text, fontName, fontSize, bold, font);
    if (!line)
        return 0.0f;
    const double width = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
    CFRelease(line);
    CFRelease(font);
    return static_cast<float>(width);
}

#endif // __USE_METAL__
