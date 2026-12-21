// -------------------------------------------------------------------------------------------------------------
// Vulkan2DQueue.inl — the GPU 2D triangle queue shared by every Vulkan back-end
// -------------------------------------------------------------------------------------------------------------
// Included by exactly one translation unit per platform (windows-vulkan-render.cpp or
// linux-android-vulkan-2d.cpp), after their includes and `extern Debug debug;`.
//
// Shapes are turned into triangles in pixel coordinates and appended to a queue (0 = under the 3D
// models, 1 = over them).  Replay2DQueue() copies a queue into this frame's vertex buffer and records
// it inside the render pass.  Consecutive triangles that share a texture and clip rectangle become ONE
// draw call, and submission order is kept exactly (painter's order, which the vector games rely on).
// The ordinary 2D shader is reused: position (0,0) and size (1,1) make its inputs pixels; untextured
// triangles sample the 1x1 white texture.  The CPU queues and GPU buffers only grow, so after the first
// busy frame there is no allocation.
// -------------------------------------------------------------------------------------------------------------

namespace
{
    constexpr float kVk2DTwoPi = 6.28318530718f;

    // An sRGB swap chain re-encodes whatever the shader writes, so colours given in sRGB (as every
    // 2D caller does) must be written as linear values.  A table keeps that to one lookup.
    float Vk2DLinear(uint8_t c)
    {
        struct Table
        {
            float v[256];
            Table()
            {
                for (int i = 0; i < 256; ++i)
                {
                    const float s = static_cast<float>(i) / 255.0f;
                    v[i] = (s <= 0.04045f) ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
                }
            }
        };
        static const Table table;
        return table.v[c];
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Queue
// ---------------------------------------------------------------------------------------------------------------

// Reserve `count` vertices in the active queue for texture `texIndex` (-1 = white) under the current
// clip rectangle.  Returns nullptr when nothing can or should be drawn.
VkVertex2D* VulkanRenderer::Add2DVertices(int texIndex, uint32_t count)
{
    if (m_device == VK_NULL_HANDLE || count == 0) return nullptr;
    Vk2DQueue& q = m_2dQueue[m_drawToBackground ? 0 : 1];
    const size_t first = q.vertices.size();
    if (first + count > kVk2DMaxVertices)
    {
        if ((m_2dDropped++ % 600000u) == 0)
            debug.logLevelMessage(LogLevel::LOG_WARNING, L"[VulkanRenderer] 2D vertex limit reached: dropping 2D primitives this frame.");
        return nullptr;
    }
    if (q.vertices.capacity() == 0) { q.vertices.reserve(kVk2DStartVertices); q.draws.reserve(256); }

    const int clip = m_2dClipDepth;                     // 0 = no clip
    const VkRect2D rect = clip ? m_2dClip[clip - 1] : VkRect2D{ { 0, 0 }, { 0, 0 } };
    bool merge = !q.draws.empty();
    if (merge)
    {
        const Vk2DDraw& last = q.draws.back();
        merge = last.texIndex == texIndex && last.clipped == (clip != 0) &&
                last.viewTop == m_2dViewTop && last.viewHeight == m_2dViewHeight &&
                (!clip || (last.clip.offset.x == rect.offset.x && last.clip.offset.y == rect.offset.y &&
                           last.clip.extent.width == rect.extent.width && last.clip.extent.height == rect.extent.height));
    }
    if (merge) q.draws.back().count += count;
    else q.draws.push_back({ texIndex, static_cast<uint32_t>(first), count, clip != 0, rect, m_2dViewTop, m_2dViewHeight });

    q.vertices.resize(first + count);
    return q.vertices.data() + first;
}

// Title-screen TV: every vertex queued between Begin and End is scaled into the inset rectangle.  Windows also
// draws text / curves through Direct2D, so its overlay target gets the same transform.
bool VulkanRenderer::BeginInset(float x, float y, float scaleX, float scaleY)
{
    m_insetX = x; m_insetY = y; m_insetSX = scaleX; m_insetSY = scaleY;
    for (int i = 0; i < 2; ++i) m_insetFirst[i] = m_2dQueue[i].vertices.size();
    #if defined(PLATFORM_WINDOWS)
        if (m_d2dRenderTarget)
            m_d2dRenderTarget->SetTransform(D2D1::Matrix3x2F(scaleX, 0.0f, 0.0f, scaleY, x, y));
    #endif
    return true;
}

void VulkanRenderer::EndInset()
{
    #if defined(PLATFORM_WINDOWS)
        if (m_d2dRenderTarget) m_d2dRenderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    #endif
    for (int i = 0; i < 2; ++i)
    {
        Vk2DQueue& q = m_2dQueue[i];
        for (size_t v = m_insetFirst[i]; v < q.vertices.size(); ++v)
        {
            q.vertices[v].x = m_insetX + q.vertices[v].x * m_insetSX;
            q.vertices[v].y = m_insetY + q.vertices[v].y * m_insetSY;
        }
        for (Vk2DDraw& d : q.draws)                                 // scissor rectangles move with their shapes
        {
            if (!d.clipped || d.first < m_insetFirst[i]) continue;
            d.clip.offset.x = static_cast<int32_t>(m_insetX + static_cast<float>(d.clip.offset.x) * m_insetSX);
            d.clip.offset.y = static_cast<int32_t>(m_insetY + static_cast<float>(d.clip.offset.y) * m_insetSY);
            d.clip.extent.width = static_cast<uint32_t>(static_cast<float>(d.clip.extent.width) * m_insetSX);
            d.clip.extent.height = static_cast<uint32_t>(static_cast<float>(d.clip.extent.height) * m_insetSY);
        }
    }
}

// A vertex colour as the swap chain expects it.
VkVertex2D VulkanRenderer::Colour2DVertex(const MyColor& color) const
{
    const bool srgb = (m_swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || m_swapchainFormat == VK_FORMAT_R8G8B8A8_SRGB);
    VkVertex2D v{};
    v.u = 0.5f; v.v = 0.5f;
    v.r = srgb ? Vk2DLinear(color.r) : color.r / 255.0f;
    v.g = srgb ? Vk2DLinear(color.g) : color.g / 255.0f;
    v.b = srgb ? Vk2DLinear(color.b) : color.b / 255.0f;
    v.a = color.a / 255.0f;
    return v;
}

// One coloured quad (corners in order around the shape): the building block of rectangles, lines and text.
void VulkanRenderer::Add2DQuad(const VkVertex2D& proto, float x0, float y0, float x1, float y1,
                               float x2, float y2, float x3, float y3)
{
    VkVertex2D* v = Add2DVertices(-1, 6);
    if (!v) return;
    for (int i = 0; i < 6; ++i) v[i] = proto;
    v[0].x = x0; v[0].y = y0;  v[1].x = x1; v[1].y = y1;  v[2].x = x2; v[2].y = y2;
    v[3].x = x0; v[3].y = y0;  v[4].x = x2; v[4].y = y2;  v[5].x = x3; v[5].y = y3;
}

// A straight segment of the given thickness.
void VulkanRenderer::Add2DSegment(const VkVertex2D& proto, float x0, float y0, float x1, float y1, float thickness)
{
    float dx = x1 - x0, dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    const float half = std::max(thickness, 1.0f) * 0.5f;
    if (len < 0.001f)                                   // a point: draw a dot of that size
    {
        Add2DQuad(proto, x0 - half, y0 - half, x0 + half, y0 - half, x0 + half, y0 + half, x0 - half, y0 + half);
        return;
    }
    const float nx = -dy / len * half, ny = dx / len * half;
    Add2DQuad(proto, x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny);
}

// ---------------------------------------------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------------------------------------------

// A filled convex polygon as a triangle fan.  With m_2dFeather set, each edge also gets a 1 px strip that
// fades from the polygon's colour to transparent on the outside: cheap anti-aliasing when there is no MSAA.
void VulkanRenderer::Queue2DPolygon(const Vector2* points, int count, const MyColor& color)
{
    if (!points || count < 3 || color.a == 0) return;
    const uint32_t fan = static_cast<uint32_t>(count - 2) * 3u;
    const uint32_t soft = (m_2dFeather && g_vectorAAOff == 0) ? static_cast<uint32_t>(count) * 6u : 0u;
    VkVertex2D* v = Add2DVertices(-1, fan + soft);
    if (!v) return;
    const VkVertex2D proto = Colour2DVertex(color);
    for (int i = 1; i + 1 < count; ++i, v += 3)
    {
        v[0] = v[1] = v[2] = proto;
        v[0].x = points[0].x;     v[0].y = points[0].y;
        v[1].x = points[i].x;     v[1].y = points[i].y;
        v[2].x = points[i + 1].x; v[2].y = points[i + 1].y;
    }
    if (!soft) return;
    float area = 0.0f;                                  // the sign of the area tells which side of an edge is outside
    for (int i = 0; i < count; ++i)
    {
        const Vector2& a = points[i]; const Vector2& b = points[(i + 1) % count];
        area += a.x * b.y - b.x * a.y;
    }
    const float side = (area >= 0.0f) ? 1.0f : -1.0f;
    VkVertex2D clear = proto; clear.a = 0.0f;
    for (int i = 0; i < count; ++i, v += 6)
    {
        const Vector2& a = points[i]; const Vector2& b = points[(i + 1) % count];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        const float k = (len > 0.001f) ? side / len : 0.0f;    // a zero-length edge collapses to nothing
        const float nx = dy * k, ny = -dx * k;
        v[0] = v[1] = v[3] = proto;
        v[2] = v[4] = v[5] = clear;
        v[0].x = a.x;      v[0].y = a.y;
        v[1].x = b.x;      v[1].y = b.y;
        v[2].x = b.x + nx; v[2].y = b.y + ny;
        v[3].x = a.x;      v[3].y = a.y;
        v[4].x = b.x + nx; v[4].y = b.y + ny;
        v[5].x = a.x + nx; v[5].y = a.y + ny;
    }
}

void VulkanRenderer::Queue2DRectangle(const Vector2& position, const Vector2& size, const MyColor& color)
{
    if (size.x <= 0.0f || size.y <= 0.0f || color.a == 0) return;
    const float x1 = position.x + size.x, y1 = position.y + size.y;
    Add2DQuad(Colour2DVertex(color), position.x, position.y, x1, position.y, x1, y1, position.x, y1);
}

// A filled disc, or a 1 px ring when `filled` is false.
void VulkanRenderer::Queue2DCircle(const Vector2& center, float radius, const MyColor& color, bool filled)
{
    if (radius <= 0.0f || color.a == 0) return;
    const int segments = std::clamp(static_cast<int>(radius * 0.75f) + 8, 12, 64);   // more sides for bigger circles
    Vector2 pts[64];
    const float step = kVk2DTwoPi / static_cast<float>(segments);
    const float c = std::cos(step), s = std::sin(step);   // rotate one offset instead of calling trig per vertex
    float ox = radius, oy = 0.0f;
    for (int i = 0; i < segments; ++i)
    {
        pts[i] = Vector2(center.x + ox, center.y + oy);
        const float nx = ox * c - oy * s;
        oy = ox * s + oy * c; ox = nx;
    }
    if (filled) { Queue2DPolygon(pts, segments, color); return; }
    const VkVertex2D proto = Colour2DVertex(color);
    for (int i = 0; i < segments; ++i)
    {
        const Vector2& a = pts[i]; const Vector2& b = pts[(i + 1) % segments];
        Add2DSegment(proto, a.x, a.y, b.x, b.y, 1.0f);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Replay
// ---------------------------------------------------------------------------------------------------------------

// Host-visible, persistently mapped vertex buffer for one queue of one frame in flight.  Only the
// buffer of the CURRENT frame is ever replaced, and its fence has already been waited on.
bool VulkanRenderer::Ensure2DBuffer(Vk2DBuffer& b, size_t vertexCount)
{
    if (b.mapped && b.capacity >= vertexCount) return true;
    size_t capacity = b.capacity ? b.capacity : kVk2DStartVertices;
    while (capacity < vertexCount) capacity *= 2;
    Destroy2DBuffer(b);
    const VkDeviceSize size = static_cast<VkDeviceSize>(capacity) * sizeof(VkVertex2D);
    CreateBuffer(size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, b.buffer, b.memory);
    if (b.buffer == VK_NULL_HANDLE || b.memory == VK_NULL_HANDLE ||
        vkMapMemory(m_device, b.memory, 0, size, 0, &b.mapped) != VK_SUCCESS || !b.mapped)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"[VulkanRenderer] 2D vertex buffer creation failed: 2D drawing skipped this frame.");
        b.mapped = nullptr;
        Destroy2DBuffer(b);
        return false;
    }
    b.capacity = capacity;
    return true;
}

void VulkanRenderer::Destroy2DBuffer(Vk2DBuffer& b)
{
    if (m_device == VK_NULL_HANDLE) return;
    if (b.mapped) vkUnmapMemory(m_device, b.memory);
    if (b.buffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, b.buffer, nullptr);
    if (b.memory != VK_NULL_HANDLE) vkFreeMemory(m_device, b.memory, nullptr);
    b = Vk2DBuffer{};
}

// Record one queue inside the main render pass, then empty it.  `screenWidth/Height` is the coordinate space
// the vertices are in.  Returns true when any triangles were recorded.
bool VulkanRenderer::Replay2DQueue(VkCommandBuffer cmd, int which, uint32_t screenWidth, uint32_t screenHeight)
{
    Vk2DQueue& q = m_2dQueue[which];
    bool recorded = false;
    const VkPipeline pipeline = (m_msaaSamples != VK_SAMPLE_COUNT_1_BIT && m_2dListPipelineMS != VK_NULL_HANDLE)
                                    ? m_2dListPipelineMS : m_2dListPipeline;
    if (!q.draws.empty() && m_device != VK_NULL_HANDLE && pipeline != VK_NULL_HANDLE &&
        m_descriptorPool != VK_NULL_HANDLE && Ensure2DBuffer(m_2dBuffer[m_currentFrame][which], q.vertices.size()))
    {
        Vk2DBuffer& b = m_2dBuffer[m_currentFrame][which];
        std::memcpy(b.mapped, q.vertices.data(), q.vertices.size() * sizeof(VkVertex2D));

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &b.buffer, &offset);
        float pc[7] = { static_cast<float>(screenWidth), static_cast<float>(screenHeight),
                        0.0f, 0.0f, 1.0f, 1.0f, 1.0f };                 // position 0, size 1: vertices are pixels
        vkCmdPushConstants(cmd, m_2dPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), pc);

        // One descriptor set per texture per replay (freed when this frame slot comes round again).
        struct Bound { int texIndex; VkDescriptorSet set; };
        Bound bound[64];
        uint32_t boundCount = 0;
        VulkanFrameData& fd = m_frames[m_currentFrame];
        VkDescriptorSet current = VK_NULL_HANDLE;
        const VkRect2D full{ { 0, 0 }, m_swapchainExtent };

        for (const Vk2DDraw& d : q.draws)
        {
            VkDescriptorSet set = VK_NULL_HANDLE;
            for (uint32_t i = 0; i < boundCount; ++i)
                if (bound[i].texIndex == d.texIndex) { set = bound[i].set; break; }
            if (set == VK_NULL_HANDLE)
            {
                const VulkanTexture& tex = (d.texIndex >= 0) ? m_textures2D[d.texIndex] : m_defaultTexture;
                if (!tex.isValid) continue;
                VkDescriptorSetAllocateInfo ai{};
                ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                ai.descriptorPool     = m_descriptorPool;
                ai.descriptorSetCount = 1;
                ai.pSetLayouts        = &m_textureDescSetLayout;
                if (vkAllocateDescriptorSets(m_device, &ai, &set) != VK_SUCCESS) continue;
                VkDescriptorImageInfo image{};
                image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                image.imageView   = tex.view;
                image.sampler     = tex.sampler;
                VkWriteDescriptorSet write{};
                write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet          = set;
                write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.descriptorCount = 1;
                write.pImageInfo      = &image;
                vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
                fd.pendingFreeSets.push_back(set);
                if (boundCount < 64) bound[boundCount++] = { d.texIndex, set };
            }
            if (set != current)
            {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_2dPipelineLayout, 0, 1, &set, 0, nullptr);
                current = set;
            }
            // The overlay viewport (Android portrait) moves the draw down and keeps it inside its band.
            if (pc[3] != static_cast<float>(d.viewTop))
            {
                pc[3] = static_cast<float>(d.viewTop);
                vkCmdPushConstants(cmd, m_2dPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), pc);
            }
            VkRect2D scissor = d.clipped ? d.clip : full;
            if (d.viewHeight > 0)
            {
                const int32_t bandEnd = std::max(0, std::min(d.viewTop + d.viewHeight, static_cast<int32_t>(m_swapchainExtent.height)));
                const int32_t wantTop = d.viewTop + (d.clipped ? d.clip.offset.y : 0);
                const int32_t wantEnd = d.clipped ? wantTop + static_cast<int32_t>(d.clip.extent.height) : bandEnd;
                const int32_t y0 = std::clamp(wantTop, 0, bandEnd);
                const int32_t y1 = std::clamp(wantEnd, y0, bandEnd);
                scissor.offset.y = y0;
                scissor.extent.height = static_cast<uint32_t>(y1 - y0);
            }
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdDraw(cmd, d.count, 1, d.first, 0);
            recorded = true;
        }
        vkCmdSetScissor(cmd, 0, 1, &full);              // leave the pass unclipped for what follows
    }
    q.vertices.clear();
    q.draws.clear();
    return recorded;
}

// Buffers and pipelines of the queue; called from Cleanup() while the device is still alive.
void VulkanRenderer::Release2DQueueResources()
{
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f)
        for (Vk2DBuffer& b : m_2dBuffer[f]) Destroy2DBuffer(b);
    if (m_device == VK_NULL_HANDLE) return;
    for (VkPipeline* p : { &m_2dListPipeline, &m_2dListPipelineMS, &m_2dPremulPipeline, &m_2dPremulPipelineMS })
        if (*p != VK_NULL_HANDLE) { vkDestroyPipeline(m_device, *p, nullptr); *p = VK_NULL_HANDLE; }
}
