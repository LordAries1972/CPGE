// -------------------------------------------------------------------------------------------------------------
// Gpu2DShapes.inl - turns 2D shapes into the triangle queue of the Windows GPU 2D paths
// -------------------------------------------------------------------------------------------------------------
// Shared by DX11Gpu2D.inl and DX12Gpu2D.inl, which include it with GPU2D_CLASS defined.  The class supplies
// Gpu2DVertex {x, y, rgba}, the queue m_g2Vertices, m_g2Feather and Gpu2DFlush(); drawing the queue is the
// back-end's job.  Positions are Direct2D units.
// -------------------------------------------------------------------------------------------------------------

namespace
{
    constexpr size_t   kG2StartVertices = 65536;                        // first buffer size (about 0.75 MB)
    constexpr size_t   kG2MaxVertices   = 1536u * 1024u;                // a full queue is drawn and refilled
    constexpr int      kG2MaxCorners    = 64;                           // widest polygon accepted (circles use up to 64)
    constexpr float    kG2TwoPi         = 6.28318530718f;

    inline uint32_t G2Pack(const MyColor& c)                            // bytes in memory: R, G, B, A
    {
        return static_cast<uint32_t>(c.r) | (static_cast<uint32_t>(c.g) << 8) | (static_cast<uint32_t>(c.b) << 16) | (static_cast<uint32_t>(c.a) << 24);
    }
}

// Room for `count` more vertices at the end of the queue.
GPU2D_CLASS::Gpu2DVertex* GPU2D_CLASS::Gpu2DAdd(size_t count)
{
    if (m_g2Vertices.size() + count > kG2MaxVertices) Gpu2DFlush();
    const size_t first = m_g2Vertices.size();
    m_g2Vertices.resize(first + count);
    return m_g2Vertices.data() + first;
}

void GPU2D_CLASS::Gpu2DQuad(uint32_t rgba, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3)
{
    Gpu2DVertex* v = Gpu2DAdd(6);
    v[0] = { x0, y0, rgba }; v[1] = { x1, y1, rgba }; v[2] = { x2, y2, rgba };
    v[3] = { x0, y0, rgba }; v[4] = { x2, y2, rgba }; v[5] = { x3, y3, rgba };
}

// A straight segment of the given thickness (flat ends, like Direct2D's default stroke).
void GPU2D_CLASS::Gpu2DSegment(uint32_t rgba, float x0, float y0, float x1, float y1, float thickness)
{
    const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.001f) return;
    const float half = (std::max)(thickness, 1.0f) * 0.5f, nx = -dy / len * half, ny = dx / len * half;
    Gpu2DQuad(rgba, x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny);
}

// A filled convex polygon as a triangle fan, plus the optional soft edge.
void GPU2D_CLASS::Gpu2DPolygon(const Vector2* points, int count, const MyColor& color)
{
    if (!points || count < 3 || color.a == 0) return;
    if (count > kG2MaxCorners) count = kG2MaxCorners;
    const size_t fan = static_cast<size_t>(count - 2) * 3u;
    // Soft edges only on opaque shapes: on translucent ones (shadows, glows) the strips of neighbouring faces would
    // overlap and show as darker or brighter seams.
    // Nor on specks under 3 px across: the strips would triple their cost for nothing visible.
    float lowX = points[0].x, highX = points[0].x, lowY = points[0].y, highY = points[0].y;
    for (int i = 1; i < count; ++i) { lowX = (std::min)(lowX, points[i].x); highX = (std::max)(highX, points[i].x); lowY = (std::min)(lowY, points[i].y); highY = (std::max)(highY, points[i].y); }
    const bool visible = (highX - lowX) >= 3.0f || (highY - lowY) >= 3.0f;
    const size_t soft = (m_g2Feather && g_vectorAAOff == 0 && color.a == 255 && visible) ? static_cast<size_t>(count) * 6u : 0u;
    Gpu2DVertex* v = Gpu2DAdd(fan + soft);
    const uint32_t solid = G2Pack(color);
    for (int i = 1; i + 1 < count; ++i, v += 3)
    {
        v[0] = { points[0].x, points[0].y, solid };
        v[1] = { points[i].x, points[i].y, solid };
        v[2] = { points[i + 1].x, points[i + 1].y, solid };
    }
    if (!soft) return;
    float area = 0.0f;                                                      // the sign tells which side of an edge is outside
    for (int i = 0; i < count; ++i) { const Vector2& a = points[i]; const Vector2& b = points[(i + 1) % count]; area += a.x * b.y - b.x * a.y; }
    const float side = (area >= 0.0f) ? 1.0f : -1.0f;
    const uint32_t clear = solid & 0x00FFFFFFu;                             // same colour, zero alpha
    for (int i = 0; i < count; ++i, v += 6)
    {
        const Vector2& a = points[i]; const Vector2& b = points[(i + 1) % count];
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        const float k = (len > 0.001f) ? side / len : 0.0f;                 // a zero-length edge collapses to nothing
        const float nx = dy * k, ny = -dx * k;
        v[0] = { a.x, a.y, solid };           v[1] = { b.x, b.y, solid };       v[2] = { b.x + nx, b.y + ny, clear };
        v[3] = { a.x, a.y, solid };           v[4] = { b.x + nx, b.y + ny, clear }; v[5] = { a.x + nx, a.y + ny, clear };
    }
}

// A filled (or 1 px outlined) ellipse, optionally turned by `rotRad`.  Bigger shapes get more sides.
void GPU2D_CLASS::Gpu2DEllipse(float cx, float cy, float rx, float ry, float rotRad, const MyColor& color, bool filled)
{
    if (rx <= 0.0f || ry <= 0.0f || color.a == 0) return;
    int segments = static_cast<int>((std::max)(rx, ry) * 0.75f) + 8;
    segments = (segments < 12) ? 12 : ((segments > kG2MaxCorners) ? kG2MaxCorners : segments);
    Vector2 pts[kG2MaxCorners];
    const float step = kG2TwoPi / static_cast<float>(segments);
    const float c = std::cos(step), s = std::sin(step), cr = std::cos(rotRad), sr = std::sin(rotRad);
    float ux = 1.0f, uy = 0.0f;                                             // rotate one unit vector instead of calling trig per corner
    for (int i = 0; i < segments; ++i)
    {
        const float ex = ux * rx, ey = uy * ry;
        pts[i] = Vector2(cx + ex * cr - ey * sr, cy + ex * sr + ey * cr);
        const float nextX = ux * c - uy * s;
        uy = ux * s + uy * c; ux = nextX;
    }
    if (filled) { Gpu2DPolygon(pts, segments, color); return; }
    const uint32_t rgba = G2Pack(color);
    for (int i = 0; i < segments; ++i) { const Vector2& a = pts[i]; const Vector2& b = pts[(i + 1) % segments]; Gpu2DSegment(rgba, a.x, a.y, b.x, b.y, 1.0f); }
}

void GPU2D_CLASS::Gpu2DRectangle(const Vector2& position, const Vector2& size, const MyColor& color)
{
    if (size.x <= 0.0f || size.y <= 0.0f || color.a == 0) return;
    const float x1 = position.x + size.x, y1 = position.y + size.y;
    Gpu2DQuad(G2Pack(color), position.x, position.y, x1, position.y, x1, y1, position.x, y1);
}

// A quadratic curve as straight pieces; a control point on the chord's midpoint is a plain line (DrawLine).
void GPU2D_CLASS::Gpu2DCurve(float startX, float startY, float ctrlX, float ctrlY, float endX, float endY, const MyColor& color, float thickness)
{
    if (color.a == 0) return;
    const uint32_t rgba = G2Pack(color);
    const float offX = ctrlX - (startX + endX) * 0.5f, offY = ctrlY - (startY + endY) * 0.5f;
    const float bend = std::fabs(offX) + std::fabs(offY);
    int steps = 1;
    if (bend >= 0.5f) { steps = static_cast<int>(std::sqrt(bend) * 2.0f) + 4; steps = (steps < 6) ? 6 : ((steps > 40) ? 40 : steps); }
    float px = startX, py = startY;
    for (int i = 1; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps), u = 1.0f - t;
        const float x = u * u * startX + 2.0f * u * t * ctrlX + t * t * endX;
        const float y = u * u * startY + 2.0f * u * t * ctrlY + t * t * endY;
        Gpu2DSegment(rgba, px, py, x, y, thickness);
        px = x; py = y;
    }
}
