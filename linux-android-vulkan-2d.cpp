// -------------------------------------------------------------------------------------------------------------
// linux-android-vulkan-2d.cpp — native Vulkan 2D drawing shared by the Linux and Android back-ends
// -------------------------------------------------------------------------------------------------------------
// Windows draws its 2D through Direct2D (windows-vulkan-render.cpp); Linux and Android draw it here.
// The triangle queue and its replay live in Vulkan2DQueue.inl, which Windows also includes (GPU 2D).
// Compiled only for the Vulkan renderer on those two platforms (Linux/CMakeLists.txt).
//
// How it works
//   2D calls arrive in RenderPlatformOverlay(), which runs BEFORE the main render pass, so nothing
//   can be drawn immediately.  Every shape, blit and glyph stroke is turned into triangles (pixel
//   coordinates) and appended to one of two queues - background (under the 3D models) or overlay
//   (over them).  ReplayQueued2DBlits() copies a queue into this frame's vertex buffer and records it
//   inside the pass.  Consecutive triangles that share a texture and clip rectangle become ONE draw
//   call, so thousands of polygons cost a handful of draws, and submission order is kept exactly
//   (painter's order, which the vector games rely on).
//
//   The existing 2D shader is reused: with position (0,0) and size (1,1) in the push constants its
//   input positions are pixels.  Untextured triangles sample the 1x1 white texture.
//
// Memory: the CPU queues and GPU buffers only grow (doubling, up to kVk2DMaxVertices), so after the
// first busy frame there is no allocation.
// -------------------------------------------------------------------------------------------------------------
#define NOMINMAX
#include "Includes.h"
#include "LoadingScreen.h"
#if defined(PLATFORM_ANDROID)
    #include "android-vulkan-render.h"
#else
    #include "linux-vulkan-render.h"
#endif

#if defined(__USE_VULKAN__) && !defined(PLATFORM_WINDOWS)

#include "VectorRender.h"           // MyVectorText: the stroke font used for text

extern Debug debug;
extern ThreadManager threadManager;
extern SceneManager scene;
extern GUIManager guiManager;
extern FXManager fxManager;
extern MoviePlayer moviePlayer;

#include "VectorAA.h"            // g_vectorAAOff: a fill that must land on exact pixels turns the edge feather off
#include "Vulkan2DQueue.inl"      // the triangle queue and its replay (shared with the Windows back-end)

// Record one queue inside the main render pass, then empty it.
void VulkanRenderer::ReplayQueued2DBlits(VkCommandBuffer cmd, bool background)
{
    const int which = background ? 0 : 1;
    const Vk2DQueue& q = m_2dQueue[which];
    // Totals for the debug display: the background queue is replayed first, the overlay queue closes the frame.
    m_2dBuildVertices += static_cast<uint32_t>(q.vertices.size());
    m_2dBuildDraws += static_cast<uint32_t>(q.draws.size());
    if (!background) { m_2dLastVertices = m_2dBuildVertices; m_2dLastDraws = m_2dBuildDraws; m_2dBuildVertices = m_2dBuildDraws = 0; }
    Replay2DQueue(cmd, which, m_renderTargetWidth, m_renderTargetHeight);
    if (!background) m_2dClipDepth = 0;                 // an unbalanced Push never leaks into the next frame
}


namespace
{
    // Punctuation the shared stroke font does not carry (same unit box: x -0.3..0.3, y -0.5..0.5).
    const MyVectorText::Glyph* Vk2DSymbol(wchar_t c)
    {
        using G = MyVectorText::Glyph;
        static const G slash  = { 1, { {-0.3f, -0.5f, 0.3f, 0.5f} } };
        static const G back   = { 1, { {-0.3f, 0.5f, 0.3f, -0.5f} } };
        static const G lpar   = { 3, { {0.15f, 0.5f, -0.1f, 0.25f}, {-0.1f, 0.25f, -0.1f, -0.25f}, {-0.1f, -0.25f, 0.15f, -0.5f} } };
        static const G rpar   = { 3, { {-0.15f, 0.5f, 0.1f, 0.25f}, {0.1f, 0.25f, 0.1f, -0.25f}, {0.1f, -0.25f, -0.15f, -0.5f} } };
        static const G lsq    = { 3, { {0.15f, 0.5f, -0.15f, 0.5f}, {-0.15f, 0.5f, -0.15f, -0.5f}, {-0.15f, -0.5f, 0.15f, -0.5f} } };
        static const G rsq    = { 3, { {-0.15f, 0.5f, 0.15f, 0.5f}, {0.15f, 0.5f, 0.15f, -0.5f}, {0.15f, -0.5f, -0.15f, -0.5f} } };
        static const G bang   = { 2, { {0.0f, 0.5f, 0.0f, -0.2f}, {0.0f, -0.4f, 0.0f, -0.5f} } };
        static const G quest  = { 5, { {-0.3f, 0.3f, 0.0f, 0.5f}, {0.0f, 0.5f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, -0.2f}, {0.0f, -0.4f, 0.0f, -0.5f} } };
        static const G apos   = { 1, { {0.0f, 0.5f, 0.0f, 0.25f} } };
        static const G quote  = { 2, { {-0.12f, 0.5f, -0.12f, 0.25f}, {0.12f, 0.5f, 0.12f, 0.25f} } };
        static const G plus   = { 2, { {-0.25f, 0.0f, 0.25f, 0.0f}, {0.0f, 0.25f, 0.0f, -0.25f} } };
        static const G equals = { 2, { {-0.25f, 0.12f, 0.25f, 0.12f}, {-0.25f, -0.12f, 0.25f, -0.12f} } };
        static const G under  = { 1, { {-0.3f, -0.5f, 0.3f, -0.5f} } };
        static const G pct    = { 3, { {-0.3f, -0.5f, 0.3f, 0.5f}, {-0.25f, 0.45f, -0.15f, 0.3f}, {0.15f, -0.3f, 0.25f, -0.45f} } };
        static const G lt     = { 2, { {0.25f, 0.3f, -0.25f, 0.0f}, {-0.25f, 0.0f, 0.25f, -0.3f} } };
        static const G gt     = { 2, { {-0.25f, 0.3f, 0.25f, 0.0f}, {0.25f, 0.0f, -0.25f, -0.3f} } };
        static const G star   = { 3, { {-0.25f, 0.0f, 0.25f, 0.0f}, {-0.15f, 0.22f, 0.15f, -0.22f}, {-0.15f, -0.22f, 0.15f, 0.22f} } };
        static const G hash   = { 4, { {-0.15f, 0.4f, -0.2f, -0.4f}, {0.2f, 0.4f, 0.15f, -0.4f}, {-0.3f, 0.15f, 0.3f, 0.15f}, {-0.3f, -0.15f, 0.3f, -0.15f} } };
        static const G bar    = { 1, { {0.0f, 0.5f, 0.0f, -0.5f} } };
        static const G semi   = { 2, { {0.0f, 0.25f, 0.0f, 0.12f}, {0.03f, -0.2f, -0.08f, -0.45f} } };
        switch (c)
        {
            case L'/': return &slash;  case L'\\': return &back;  case L'(': return &lpar;   case L')': return &rpar;
            case L'[': return &lsq;    case L']': return &rsq;    case L'!': return &bang;   case L'?': return &quest;
            case L'\'': return &apos;  case L'"': return &quote;  case L'+': return &plus;   case L'=': return &equals;
            case L'_': return &under;  case L'%': return &pct;    case L'<': return &lt;     case L'>': return &gt;
            case L'*': return &star;   case L'#': return &hash;   case L'|': return &bar;    case L';': return &semi;
            default: return nullptr;
        }
    }
}

// A textured rectangle with the given source UVs and tint.
void VulkanRenderer::Add2DTexturedQuad(int texIndex, float dx, float dy, float dw, float dh,
                                       float u0, float v0, float u1, float v1, const MyColor& tint)
{
    if (dw <= 0.0f || dh <= 0.0f) return;
    VkVertex2D* v = Add2DVertices(texIndex, 6);
    if (!v) return;
    VkVertex2D p = Colour2DVertex(tint);
    auto put = [&p](VkVertex2D& o, float x, float y, float u, float t) { o = p; o.x = x; o.y = y; o.u = u; o.v = t; };
    put(v[0], dx, dy, u0, v0);            put(v[1], dx + dw, dy, u1, v0);       put(v[2], dx + dw, dy + dh, u1, v1);
    put(v[3], dx, dy, u0, v0);            put(v[4], dx + dw, dy + dh, u1, v1);  put(v[5], dx, dy + dh, u0, v1);
}

// ---------------------------------------------------------------------------------------------------------------
// Clipping
// ---------------------------------------------------------------------------------------------------------------

void VulkanRenderer::PushClipRect(float x, float y, float w, float h)
{
    if (m_2dClipDepth >= kVk2DClipDepth) return;
    const float limitX = static_cast<float>(m_swapchainExtent.width), limitY = static_cast<float>(m_swapchainExtent.height);
    float x0 = std::clamp(x, 0.0f, limitX), y0 = std::clamp(y, 0.0f, limitY);
    float x1 = std::clamp(x + w, x0, limitX), y1 = std::clamp(y + h, y0, limitY);
    if (m_2dClipDepth > 0)                              // a nested clip stays inside its parent
    {
        const VkRect2D& p = m_2dClip[m_2dClipDepth - 1];
        x0 = std::max(x0, static_cast<float>(p.offset.x));
        y0 = std::max(y0, static_cast<float>(p.offset.y));
        x1 = std::max(x0, std::min(x1, static_cast<float>(p.offset.x + static_cast<int32_t>(p.extent.width))));
        y1 = std::max(y0, std::min(y1, static_cast<float>(p.offset.y + static_cast<int32_t>(p.extent.height))));
    }
    m_2dClip[m_2dClipDepth++] = { { static_cast<int32_t>(x0), static_cast<int32_t>(y0) },
                                  { static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0) } };
}

void VulkanRenderer::PopClipRect()
{
    if (m_2dClipDepth > 0) --m_2dClipDepth;
}

// The surface's current size in window orientation: changes when the device is rotated.
bool VulkanRenderer::QueryWindowExtent(int& width, int& height)
{
    if (m_physicalDevice == VK_NULL_HANDLE || m_surface == VK_NULL_HANDLE) return false;
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &caps) != VK_SUCCESS ||
        caps.currentExtent.width == 0 || caps.currentExtent.width == UINT32_MAX || caps.currentExtent.height == 0)
        return false;
    width = static_cast<int>(caps.currentExtent.width);
    height = static_cast<int>(caps.currentExtent.height);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Primitives
// ---------------------------------------------------------------------------------------------------------------

void VulkanRenderer::DrawFilledPolygon(const Vector2* points, int count, const MyColor& color)
{
    Queue2DPolygon(points, count, color);
}

void VulkanRenderer::DrawFilledPolygonBatch(const Vector2* const* polys, const int* counts, int n, const MyColor& color)
{
    if (!polys || !counts) return;
    for (int i = 0; i < n; ++i) DrawFilledPolygon(polys[i], counts[i], color);    // merged into one draw by the queue
}

void VulkanRenderer::DrawRectangle(const Vector2& position, const Vector2& size, const MyColor& color, bool is2D)
{
    if (is2D) Queue2DRectangle(position, size, color);
}

void VulkanRenderer::DrawCircle(const Vector2& center, float radius, const MyColor& color, bool filled)
{
    Queue2DCircle(center, radius, color, filled);
}

void VulkanRenderer::DrawCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY,
                               const MyColor& color, float thickness, bool is2D)
{
    if (!is2D || color.a == 0) return;
    const VkVertex2D proto = Colour2DVertex(color);
    // A control point on the chord midpoint is a straight line (DrawLine / DrawCornerCut): one segment.
    const float offX = ctrlX - (startX + endX) * 0.5f, offY = ctrlY - (startY + endY) * 0.5f;
    const float bend = std::fabs(offX) + std::fabs(offY);
    const int steps = bend < 0.5f ? 1 : std::clamp(static_cast<int>(std::sqrt(bend) * 2.0f) + 4, 6, 40);
    float px = startX, py = startY;
    for (int i = 1; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps), u = 1.0f - t;
        const float x = u * u * startX + 2.0f * u * t * ctrlX + t * t * endX;
        const float y = u * u * startY + 2.0f * u * t * ctrlY + t * t * endY;
        Add2DSegment(proto, px, py, x, y, thickness);
        px = x; py = y;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Text: the engine's stroke font (capitals), spaced with the same widths CalculateTextWidth reports
// ---------------------------------------------------------------------------------------------------------------

// Draw characters [first, last) as one line whose top-left corner is (x, y).
void VulkanRenderer::Draw2DTextRun(const std::wstring& text, size_t first, size_t last, float x, float y,
                                   const MyColor& color, float fontSize)
{
    const VkVertex2D proto = Colour2DVertex(color);
    const float height = fontSize * 0.69f, middle = y + fontSize * 0.58f;
    const float thickness = std::max(1.0f, fontSize * 0.085f);
    for (size_t i = first; i < last; ++i)
    {
        const wchar_t c = static_cast<wchar_t>(std::towupper(text[i]));
        const float advance = GetCharacterWidth(text[i], fontSize);
        const MyVectorText::Glyph* glyph = MyVectorText::GetGlyph(c);
        if (!glyph) glyph = Vk2DSymbol(c);
        if (glyph)
        {
            const float width = std::min(height, advance * 1.30f);     // narrow cells squeeze the letter
            const float cx = x + advance * 0.5f;
            for (int s = 0; s < glyph->n; ++s)
                Add2DSegment(proto, cx + glyph->s[s][0] * width, middle - glyph->s[s][1] * height,
                             cx + glyph->s[s][2] * width, middle - glyph->s[s][3] * height, thickness);
        }
        x += advance;
    }
}

// Lines split at '\n'; with maxWidth > 0 they also wrap at spaces.
void VulkanRenderer::Draw2DText(const std::wstring& text, const Vector2& position, float maxWidth,
                                const MyColor& color, float fontSize)
{
    if (text.empty() || fontSize <= 0.0f || color.a == 0) return;
    float y = position.y;
    size_t start = 0;
    while (start < text.size())
    {
        size_t end = start, space = std::wstring::npos;
        float width = 0.0f;
        while (end < text.size() && text[end] != L'\n')
        {
            width += GetCharacterWidth(text[end], fontSize);
            if (maxWidth > 0.0f && width > maxWidth && end > start) break;
            if (text[end] == L' ') space = end;
            ++end;
        }
        const bool wrapped = end < text.size() && text[end] != L'\n';
        if (wrapped && space != std::wstring::npos && space > start) end = space;
        Draw2DTextRun(text, start, end, position.x, y, color, fontSize);
        start = end;
        if (start < text.size() && (text[start] == L'\n' || (wrapped && text[start] == L' '))) ++start;
        y += fontSize * 1.20f;                          // the line pitch CalculateTextHeight uses
    }
}

void VulkanRenderer::DrawMyText(const std::wstring& text, const Vector2& position, const MyColor& color, const float FontSize)
{
    Draw2DText(text, position, 0.0f, color, FontSize);
}

void VulkanRenderer::DrawMyText(const std::wstring& text, const Vector2& position, const Vector2& size, const MyColor& color, const float FontSize)
{
    Draw2DText(text, position, size.x, color, FontSize);
}

void VulkanRenderer::DrawMyTextCentered(const std::wstring& text, const Vector2& position, const MyColor& color,
                                        const float FontSize, float controlWidth, float controlHeight, bool /*bold*/)
{
    const float w = CalculateTextWidth(text, FontSize, controlWidth), h = CalculateTextHeight(text, FontSize, controlHeight);
    Draw2DText(text, Vector2(position.x + (controlWidth - w) * 0.5f, position.y + (controlHeight - h) * 0.5f), 0.0f, color, FontSize);
}

void VulkanRenderer::DrawMyTextWithFont(const std::wstring& text, const Vector2& position, const MyColor& color,
                                        const float FontSize, const std::wstring& /*fontName*/)
{
    Draw2DText(text, position, 0.0f, color, FontSize);  // one stroke font stands in for every face
}

void VulkanRenderer::DrawMyTextStyled(const std::wstring& text, const Vector2& position,
                                      const MyColor& color, const TextRenderStyle& style)
{
    Draw2DText(text, position, 0.0f, color, style.fontSize);
}

// ---------------------------------------------------------------------------------------------------------------
// Blits (behaviour mirrors the Windows Direct2D and OpenGL versions)
// ---------------------------------------------------------------------------------------------------------------

void VulkanRenderer::Blit2DColoredPixel(int x, int y, float pixelSize, const Vector4& color)
{
    if (pixelSize <= 0.0f) return;
    auto byte = [](float c) { return static_cast<uint8_t>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f); };   // components are 0..1
    DrawRectangle(Vector2(static_cast<float>(x), static_cast<float>(y)), Vector2(pixelSize, pixelSize),
                  MyColor(byte(color.x), byte(color.y), byte(color.z), byte(color.w)), true);
}

void VulkanRenderer::Blit2DCenteredZoom(BlitObj2DIndexType iIndex, int iDestX, int iDestY, int iDestW, int iDestH, float zoomFactor)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    const float edge = std::clamp(zoomFactor, 0.0f, 0.75f) * 0.5f;        // float centre crop: the zoom glides without stutter
    Add2DTexturedQuad(idx, static_cast<float>(iDestX), static_cast<float>(iDestY),
                      static_cast<float>(iDestW), static_cast<float>(iDestH),
                      edge, edge, 1.0f - edge, 1.0f - edge, MyColor(255, 255, 255, 255));
}

void VulkanRenderer::Blit2DScrollingObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float scrollFraction, bool reverseDirection)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid || iWidth <= 0 || iHeight <= 0) return;
    // Two-part wrapped split, kept in float so the scroll moves smoothly.
    const float wrapped = scrollFraction - std::floor(scrollFraction);
    float offset = reverseDirection ? wrapped : 1.0f - wrapped;
    offset -= std::floor(offset);
    const float x = static_cast<float>(iX), y = static_cast<float>(iY), w = static_cast<float>(iWidth), h = static_cast<float>(iHeight);
    const float first = (1.0f - offset) * w;
    const MyColor white(255, 255, 255, 255);
    Add2DTexturedQuad(idx, x, y, first, h, offset, 0.0f, 1.0f, 1.0f, white);
    Add2DTexturedQuad(idx, x + first, y, w - first, h, 0.0f, 0.0f, offset, 1.0f, white);
}

void VulkanRenderer::Blit2DAtlasTile(BlitObj2DIndexType iIndex, int iTileIndex, int iTileSizeX, int iTileSizeY, int iDestX, int iDestY)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iTileIndex < 0 || iTileSizeX <= 0 || iTileSizeY <= 0) return;
    const int perRow = static_cast<int>(m_textures2D[idx].width) / iTileSizeX;
    const int perColumn = static_cast<int>(m_textures2D[idx].height) / iTileSizeY;
    if (perRow <= 0 || perColumn <= 0 || iTileIndex / perRow >= perColumn) return;     // guard against corrupt map data
    Blit2DObjectAtOffset(iIndex, iDestX, iDestY, (iTileIndex % perRow) * iTileSizeX, (iTileIndex / perRow) * iTileSizeY, iTileSizeX, iTileSizeY);
}

void VulkanRenderer::Blit2DObjectAtOffset(BlitObj2DIndexType iIndex, int iBlitX, int iBlitY,
                                          int iXOffset, int iYOffset, int iTileSizeX, int iTileSizeY)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    if (iTileSizeX <= 0 || iTileSizeY <= 0 || iXOffset < 0 || iYOffset < 0) return;
    const float tw = static_cast<float>(m_textures2D[idx].width), th = static_cast<float>(m_textures2D[idx].height);
    // Clamp the source rectangle: the sampler repeats, so a bad offset would wrap.
    const float sx = std::min(static_cast<float>(iXOffset), tw), sy = std::min(static_cast<float>(iYOffset), th);
    const float sw = std::min(static_cast<float>(iTileSizeX), tw - sx), sh = std::min(static_cast<float>(iTileSizeY), th - sy);
    if (sw <= 0.0f || sh <= 0.0f) return;
    Add2DTexturedQuad(idx, static_cast<float>(iBlitX), static_cast<float>(iBlitY), sw, sh,
                      sx / tw, sy / th, (sx + sw) / tw, (sy + sh) / th, MyColor(255, 255, 255, 255));
}

void VulkanRenderer::Blit2DObjectToSizeWithAlpha(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight, float alpha)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    Add2DTexturedQuad(idx, static_cast<float>(iX), static_cast<float>(iY), static_cast<float>(iWidth), static_cast<float>(iHeight),
                      0.0f, 0.0f, 1.0f, 1.0f, MyColor(255, 255, 255, static_cast<uint8_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f)));
}

void VulkanRenderer::Blit2DObjectToSize(BlitObj2DIndexType iIndex, int iX, int iY, int iWidth, int iHeight)
{
    Blit2DObjectToSizeWithAlpha(iIndex, iX, iY, iWidth, iHeight, 1.0f);
}

void VulkanRenderer::Blit2DObject(BlitObj2DIndexType iIndex, int iX, int iY)
{
    const int idx = static_cast<int>(iIndex);
    if (idx < 0 || idx >= MAX_TEXTURE_BUFFERS || !m_textures2D[idx].isValid) return;
    Blit2DObjectToSizeWithAlpha(iIndex, iX, iY, static_cast<int>(m_textures2D[idx].width), static_cast<int>(m_textures2D[idx].height), 1.0f);
}

// Perspective texture quad: a 4 x 4 grid of cells whose corners follow the projective map.
bool VulkanRenderer::DrawTextureQuad(int textureId, const Vector2* quad, float u0, float v0, float u1, float v1)
{
    if (!quad || textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_textures2D[textureId].isValid) return false;
    constexpr int kN = 4;
    VkVertex2D* v = Add2DVertices(textureId, kN * kN * 6);
    if (!v) return false;
    const VkVertex2D base = Colour2DVertex(MyColor(255, 255, 255, 255));
    float m[8];
    QuadHomography(quad, m);
    auto put = [&](float s, float t)
    {
        const float w = m[6] * s + m[7] * t + 1.0f;
        *v = base; v->x = (m[0] * s + m[1] * t + m[2]) / w; v->y = (m[3] * s + m[4] * t + m[5]) / w;
        v->u = u0 + (u1 - u0) * s; v->v = v0 + (v1 - v0) * t; ++v;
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

bool VulkanRenderer::LoadSlotImage(int slot, const std::wstring& assetName)
{
    if (slot < 0 || slot >= MAX_TEXTURE_BUFFERS) return false;
    if (m_device != VK_NULL_HANDLE && m_textures2D[slot].isValid) vkDeviceWaitIdle(m_device);   // frames in flight may still use it
    return LoadTexture(slot, assetName, true);                      // Vulkan prefixes AssetsDir itself
}

void VulkanRenderer::DrawTexture(int textureId, const Vector2& position, const Vector2& size,
                                 const MyColor& tintColor, bool is2D)
{
    if (!is2D || textureId < 0 || textureId >= MAX_TEXTURE_BUFFERS || !m_textures2D[textureId].isValid) return;
    Add2DTexturedQuad(textureId, position.x, position.y, size.x, size.y, 0.0f, 0.0f, 1.0f, 1.0f, tintColor);
}

// ---------------------------------------------------------------------------------------------------------------
// Per-frame overlay
// ---------------------------------------------------------------------------------------------------------------

void VulkanRenderer::ReleasePlatformOverlayResources()
{
    // Called from Cleanup() while the device is still alive.
    Release2DQueueResources();
}

void VulkanRenderer::UploadPlatformOverlays(VkCommandBuffer cmd)
{
    // The overlay staging buffer is filled on the CPU (movie frames); both uploads return at once
    // when nothing was written.
    UploadOverlayToVulkan(cmd);
    UploadBgOverlayToVulkan(cmd);
}

void VulkanRenderer::RenderPlatformOverlay(VkCommandBuffer cmd)
{
    (void)cmd;                                          // 2D is queued here and recorded inside the render pass
    if (scene.stSceneType == SceneType::SCENE_INTRO || scene.stSceneType == SceneType::SCENE_INTRO_MOVIE)
    {
        if (moviePlayer.IsPlaying()) RenderIntroMovie();
    }
    if (gameplayPlaybackActive) RenderIntroMovie();

    // When a movie stops, its last frame is still in the overlay texture, which is drawn full screen
    // every frame: clear it once to transparent.  Paused gameplay playback keeps its frame.
    {
        static bool s_movieWasPlaying = false;
        const bool playing = moviePlayer.IsPlaying() || (gameplayPlaybackActive && moviePlayer.IsPaused());
        if (!playing) m_overlayHasMovie = false;
        if (playing) s_movieWasPlaying = true;
        else if (s_movieWasPlaying)
        {
            s_movieWasPlaying = false;
            const VkDeviceSize size = static_cast<VkDeviceSize>(m_overlayWidth) * m_overlayHeight * 4;
            void* mapped = nullptr;
            if (size && m_overlayStagingMemory != VK_NULL_HANDLE &&
                vkMapMemory(m_device, m_overlayStagingMemory, 0, size, 0, &mapped) == VK_SUCCESS && mapped)
            {
                std::memset(mapped, 0, static_cast<size_t>(size));
                vkUnmapMemory(m_device, m_overlayStagingMemory);
                m_overlayDirty = true;
            }
        }
    }

    // GameTitle: the zoomed background goes under the 3D models, the logo strobe over them.
    const bool titleLoaded = scene.stSceneType == SceneType::SCENE_GAMETITLE &&
                             threadManager.threadVars.bLoaderTaskFinished.load();
    if (titleLoaded)
    {
        if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_GAMEINTRO1)))
        {
            m_drawToBackground = true;
            fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_GAMEINTRO1), 0, 0, iOrigWidth, iOrigHeight);
            m_drawToBackground = false;
        }
        int logoW = 536, logoH = 466;
        #if defined(PLATFORM_ANDROID)
            if (iOrigWidth > iOrigHeight)                  // landscape phones: the art fills most of the screen height
            {
                const float s = (std::min)(static_cast<float>(iOrigWidth) * 0.92f / 536.0f, static_cast<float>(iOrigHeight) * 0.92f / 466.0f);
                logoW = static_cast<int>(536.0f * s); logoH = static_cast<int>(466.0f * s);
            }
        #endif
        const int startX = (iOrigWidth - logoW) / 2, startY = (iOrigHeight - logoH) / 2;
        if (fxManager.IsImageFadeStrobeActive(BlitObj2DIndexType::IMG_TSOO))
            fxManager.RenderImageFadeStrobe(BlitObj2DIndexType::IMG_TSOO, startX, startY, logoW, logoH);
        else
            Blit2DObjectToSize(BlitObj2DIndexType::IMG_TSOO, startX, startY, logoW, logoH);
    }

    // Order matches the other renderers: effects, then the application overlay (the vector games), then the GUI.
    m_drawToBackground = titleLoaded;                   // title-screen particles sit behind the 3D models
    try { fxManager.Render2D(); } catch (...) {}        // intentional silent swallow (per-frame path)
    m_drawToBackground = false;
    LoadingScreen::Draw(*this, iOrigWidth, iOrigHeight, true);   // loading.png + animation (only while loading)
    if (g_Overlay2DCallback) g_Overlay2DCallback(*this, iOrigWidth, iOrigHeight);
    m_2dClipDepth = 0;                                  // the GUI starts unclipped
    const size_t guiVert[2] = { m_2dQueue[0].vertices.size(), m_2dQueue[1].vertices.size() };
    const size_t guiDraw[2] = { m_2dQueue[0].draws.size(),    m_2dQueue[1].draws.size() };
    try { guiManager.Render(); } catch (...) {}         // intentional silent swallow (per-frame path)
    // Mobile panel zoom: enlarge only what the GUI just queued.  Vertices are in PIXELS (see Vulkan2DQueue.inl), so the zoom is about the screen centre (cx, cy), the same point GUIManager::HandleAllInput maps touches about.
    const float zoom = guiManager.UiScale();
    const float zcx = static_cast<float>(iOrigWidth) * 0.5f, zcy = static_cast<float>(iOrigHeight) * 0.5f;   // zoom centre (pixels)
    if (zoom > 1.0f)
        for (int q = 0; q < 2; ++q)
        {
            for (size_t i = guiVert[q]; i < m_2dQueue[q].vertices.size(); ++i) { m_2dQueue[q].vertices[i].x = zcx + (m_2dQueue[q].vertices[i].x - zcx) * zoom; m_2dQueue[q].vertices[i].y = zcy + (m_2dQueue[q].vertices[i].y - zcy) * zoom; }
            for (size_t i = guiDraw[q]; i < m_2dQueue[q].draws.size(); ++i)
            {
                Vk2DDraw& d = m_2dQueue[q].draws[i];
                if (!d.clipped) continue;
                const float cx = static_cast<float>(iOrigWidth) * 0.5f, cy = static_cast<float>(iOrigHeight) * 0.5f;
                const float x0 = (std::max)(0.0f, cx + (static_cast<float>(d.clip.offset.x) - cx) * zoom), y0 = (std::max)(0.0f, cy + (static_cast<float>(d.clip.offset.y) - cy) * zoom);
                const float x1 = (std::min)(cx * 2.0f, cx + (static_cast<float>(d.clip.offset.x) + static_cast<float>(d.clip.extent.width) - cx) * zoom);
                const float y1 = (std::min)(cy * 2.0f, cy + (static_cast<float>(d.clip.offset.y) + static_cast<float>(d.clip.extent.height) - cy) * zoom);
                d.clip = { { static_cast<int32_t>(x0), static_cast<int32_t>(y0) }, { static_cast<uint32_t>((std::max)(0.0f, x1 - x0)), static_cast<uint32_t>((std::max)(0.0f, y1 - y0)) } };
            }
        }
    m_2dClipDepth = 0;
    if (g_Overlay2DTopCallback) g_Overlay2DTopCallback(*this, iOrigWidth, iOrigHeight);     // controls that stay above the GUI
}

void VulkanRenderer::RenderIntroMovie()
{
    if (!moviePlayer.IsPlaying() && !(gameplayPlaybackActive && moviePlayer.IsPaused())) return;

    // Advance the decoder and audio; without this the movie never reaches its end.
    moviePlayer.UpdateFrame();

    uint32_t fw = 0, fh = 0;
    const uint8_t* frameData = moviePlayer.GetCurrentFrameRGBA(fw, fh);
    if (!frameData || fw == 0 || fh == 0) return;
    if (m_overlayWidth == 0 || m_overlayHeight == 0 || m_overlayStagingMemory == VK_NULL_HANDLE) return;

    void* mapped = nullptr;
    const VkDeviceSize size = static_cast<VkDeviceSize>(m_overlayWidth) * m_overlayHeight * 4;
    if (vkMapMemory(m_device, m_overlayStagingMemory, 0, size, 0, &mapped) != VK_SUCCESS || !mapped) return;
    if (fw == m_overlayWidth && fh == m_overlayHeight)
        std::memcpy(mapped, frameData, static_cast<size_t>(size));
    else
    {
        // The frame keeps its shape: centred at the largest size that fits, black around it.
        uint32_t dw = m_overlayWidth, dh = static_cast<uint32_t>(static_cast<uint64_t>(m_overlayWidth) * fh / fw);
        if (dh > m_overlayHeight) { dh = m_overlayHeight; dw = static_cast<uint32_t>(static_cast<uint64_t>(m_overlayHeight) * fw / fh); }
        const uint32_t left = (m_overlayWidth - dw) / 2, top = (m_overlayHeight - dh) / 2;
        static uint64_t s_geometry = 0;                 // the borders only need clearing when the picture moves
        const uint64_t geometry = (static_cast<uint64_t>(m_overlayWidth) << 48) ^ (static_cast<uint64_t>(m_overlayHeight) << 32) ^ (static_cast<uint64_t>(dw) << 16) ^ dh;
        if (geometry != s_geometry || !m_overlayHasMovie) { s_geometry = geometry; std::memset(mapped, 0, static_cast<size_t>(size)); }
        const bool exact = dw == fw && dh == fh;        // already fitted by the decoder: whole rows are copied
        for (uint32_t y = 0; y < dh; ++y)
        {
            const uint8_t* src = frameData + static_cast<size_t>(exact ? y : static_cast<uint32_t>(static_cast<uint64_t>(y) * fh / dh)) * fw * 4;
            uint8_t* dst = static_cast<uint8_t*>(mapped) + (static_cast<size_t>(y + top) * m_overlayWidth + left) * 4;
            if (exact) { std::memcpy(dst, src, static_cast<size_t>(dw) * 4); continue; }
            for (uint32_t x = 0; x < dw; ++x)
                std::memcpy(dst + static_cast<size_t>(x) * 4, src + static_cast<size_t>(static_cast<uint64_t>(x) * fw / dw) * 4, 4);
        }
    }
    vkUnmapMemory(m_device, m_overlayStagingMemory);
    m_overlayDirty = true;
    m_overlayHasMovie = true;

    // Company logo at half size, bottom-left (intro only).
    if (!gameplayPlaybackActive)
    {
        const int logo = int(BlitObj2DIndexType::IMG_COMPANYLOGO);
        if (logo >= 0 && logo < MAX_TEXTURE_BUFFERS && m_textures2D[logo].isValid)
        {
            const int w = static_cast<int>(m_textures2D[logo].width) / 2, h = static_cast<int>(m_textures2D[logo].height) / 2;
            Blit2DObjectToSize(BlitObj2DIndexType::IMG_COMPANYLOGO, 0, iOrigHeight - h, w, h);
        }
    }
}

#endif // __USE_VULKAN__ && !PLATFORM_WINDOWS
