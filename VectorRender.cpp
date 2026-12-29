// ================================================================================================
//  VectorRender.cpp  -  MyVectorRender (CPU 3D pipeline) and MyVectorText (vector-stroke text)
//
//  Performance notes that shaped this file:
//    * The queues (polys / keys / points / batch lists) are reserved ONCE; clearing keeps capacity, so a frame allocates nothing.
//    * The per-mesh scratch arrays are STATIC.  A local `MyVector vv[kMaxMeshVerts]` is zero-filled by MyVector's constructor on every
//      call (about 32 KB even for an 8-vertex cube), which dominated the frame cost in scenes with many small objects.
//    * Trigonometry comes from the MathPrecalculation tables (FAST_SIN / FAST_SINCOS_DEG / FAST_UNIT_CIRCLE), never the C runtime.
//    * Shades are quantised so neighbouring faces share a colour; Flush merges consecutive same-colour polygons into one batched fill.
//    * Everything runs on ONE thread (the render thread); nothing here is locked.
// ================================================================================================

#include "Includes.h"                    // global platform / renderer definitions (must come first)
#include "FastTrig.h"
#include "VectorRender.h"
#include "Renderer.h"
#include "Configuration.h"
#include "Lights.h"                      // the vector sun, brightness and flat mode live in the Light system now

extern LightsManager lightsManager;      // defined in main.cpp
#include "MathPrecalculation.h"
#include "translate.h"                   // on-screen text in the player's language
#include "VectorScript.h"                // vector outlines for scripts the stroke font has no letters for

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstring>                        // memcpy / memset (the radix painter sort)
#include <cwchar>
#include <string>
#if !defined(PLATFORM_WINDOWS)
    #include "VectorCompat.h"          // MSVC wide-format rules (%s = wide text)
#endif

using namespace MyGeom;
using MyShapes::Face;
using MyShapes::Mesh;
using MyShapes::Shade;

namespace MyVR
{
    MyVectorRender& MyVectorRender::Instance()
    {
        static MyVectorRender s_instance;                // constructed on first use: no static-initialisation-order trouble
        return s_instance;
    }

    void MyVectorRender::Reserve()
    {
        if (m_reserved) return;
        m_polys.reserve(kMaxPolys);
        m_keys.reserve(kMaxPolys);
        m_pts.reserve(static_cast<size_t>(kMaxPolys) * 5);     // most faces are triangles / quads / pentagons
        m_batchPts.reserve(kMaxPolys);
        m_batchCnt.reserve(kMaxPolys);
        m_reserved = true;
    }

    void MyVectorRender::BeginFrame(float w, float h, float focalScale, float centreYFraction)
    {
        Reserve();
        m_polys.clear();                                 // clear() keeps the capacity: no allocation
        m_pts.clear();
        m_keys.clear();
        m_statLod = m_statCulled = m_statBatches = 0;

        m_f.w        = w;
        m_f.h        = h;
        m_f.focal    = h * focalScale;
        m_f.cx       = w * 0.5f;
        m_f.cy       = h * centreYFraction;
        lightsManager.SetVectorSun(MyVector(-0.40f, 0.60f, -0.70f));     // the shared sun, up-left toward the viewer
        m_f.lightDir = lightsManager.GetVectorSunView();
        // Mat3's default constructor leaves it uninitialised, so give the camera a defined state until ApplyCamera runs.
        m_f.viewRot       = Mat3::FromQuat(MyQuaternion::Identity());
        m_f.worldFromView = Mat3::FromQuat(MyQuaternion::Identity());
        m_f.camPos        = MyVector::Zero();
    }

    //==============================================================================================
    // Camera / projection
    //==============================================================================================
    void MyVectorRender::ApplyCamera(const MyVector& target, float pitchDeg, float yawDeg, float dist)
    {
        const MyQuaternion q = MyQuaternion::Euler(pitchDeg, yawDeg, 0.0f);
        m_f.camPos        = target + q * MyVector(0.0f, 0.0f, -dist);
        m_f.viewRot       = Mat3::FromQuat(MyQuaternion::Inverse(q));            // world -> view
        m_f.worldFromView = Mat3::FromQuat(q);                                   // view -> world
    }

    bool MyVectorRender::ProjectPoint(const MyVector& world, Vector2& out) const
    {
        const MyVector v = m_f.viewRot.Mul(world - m_f.camPos);
        if (v.z < 0.1f) return false;
        const float invZ = m_f.focal / v.z;
        out = Vector2(m_f.cx + v.x * invZ, m_f.cy - v.y * invZ);
        return true;
    }

    bool MyVectorRender::ScreenToPlane(float sx, float sy, const MyVector& n, float d, MyVector& out) const
    {
        const MyVector viewDir((sx - m_f.cx) / m_f.focal, -(sy - m_f.cy) / m_f.focal, 1.0f);
        const MyVector dir = m_f.worldFromView.Mul(viewDir);
        const float denom = n.Dot(dir);
        if (MyMath::Abs(denom) < 1e-6f) return false;
        const float t = (d - n.Dot(m_f.camPos)) / denom;
        if (t <= 0.0f) return false;
        out = m_f.camPos + dir * t;
        return true;
    }

    // Largest axis-aligned rectangle of the floor (y = planeY) that is fully visible; room is left for a title above and a HUD below.
    Rect2 MyVectorRender::FloorField(float planeY) const
    {
        Rect2 f = { -8.0f, 8.0f, -5.0f, 5.0f };
        MyVector tl, tr, bl, br;
        const float L = 0.05f * m_f.w, R = 0.95f * m_f.w, T = 0.14f * m_f.h, B = 0.86f * m_f.h;
        if (ScreenToPlane(L, T, MyVector::Up(), planeY, tl) && ScreenToPlane(R, T, MyVector::Up(), planeY, tr) &&
            ScreenToPlane(L, B, MyVector::Up(), planeY, bl) && ScreenToPlane(R, B, MyVector::Up(), planeY, br))
        {
            f.x0 = MyMath::Max(tl.x, bl.x);  f.x1 = MyMath::Min(tr.x, br.x);
            f.y0 = MyMath::Max(bl.z, br.z);  f.y1 = MyMath::Min(tl.z, tr.z);
        }
        return f;
    }

    // FloorField with the screen margins given (fractions of the screen) and a width mix for a tilted camera: the far edge of the floor is
    // narrower on screen than the near edge, so FloorField is limited by the far edge.  mix 0 = that far-limited width; mix 1 = the width at the
    // middle of the area; in between gives a bigger, nearer picture whose far corners may clip a little (the caller scrolls the view).
    Rect2 MyVectorRender::FloorFieldMix(float planeY, float T, float B, float L, float R, float mix) const
    {
        Rect2 f = { -8.0f, 8.0f, -5.0f, 5.0f };
        MyVector tl, tr, bl, br, ml, mr;
        const float midY = 0.5f * (T + B) * m_f.h;
        if (ScreenToPlane(L * m_f.w, T * m_f.h, MyVector::Up(), planeY, tl) && ScreenToPlane(R * m_f.w, T * m_f.h, MyVector::Up(), planeY, tr) &&
            ScreenToPlane(L * m_f.w, B * m_f.h, MyVector::Up(), planeY, bl) && ScreenToPlane(R * m_f.w, B * m_f.h, MyVector::Up(), planeY, br) &&
            ScreenToPlane(L * m_f.w, midY, MyVector::Up(), planeY, ml) && ScreenToPlane(R * m_f.w, midY, MyVector::Up(), planeY, mr))
        {
            const float x0 = MyMath::Max(tl.x, bl.x), x1 = MyMath::Min(tr.x, br.x);
            const float wFar = x1 - x0, wMid = mr.x - ml.x, cx = 0.5f * (x0 + x1);
            const float w = wFar + (wMid - wFar) * mix;
            f.x0 = cx - 0.5f * w; f.x1 = cx + 0.5f * w;
            f.y0 = MyMath::Max(bl.z, br.z); f.y1 = MyMath::Min(tl.z, tr.z);
        }
        return f;
    }

    // Same for the vertical plane z = 0 (side-scrolling games): x0..x1 along world X, y0..y1 along world Y.
    Rect2 MyVectorRender::SideField() const
    {
        Rect2 f = { -9.0f, 9.0f, -5.0f, 5.0f };
        MyVector tl, tr, bl, br;
        const float L = 0.03f * m_f.w, R = 0.97f * m_f.w, T = 0.17f * m_f.h, B = 0.88f * m_f.h;
        if (ScreenToPlane(L, T, MyVector::Forward(), 0.0f, tl) && ScreenToPlane(R, T, MyVector::Forward(), 0.0f, tr) &&
            ScreenToPlane(L, B, MyVector::Forward(), 0.0f, bl) && ScreenToPlane(R, B, MyVector::Forward(), 0.0f, br))
        {
            f.x0 = MyMath::Max(tl.x, bl.x);  f.x1 = MyMath::Min(tr.x, br.x);
            f.y0 = MyMath::Max(bl.y, br.y);  f.y1 = MyMath::Min(tl.y, tr.y);
        }
        return f;
    }

    //==============================================================================================
    // Polygon queue
    //==============================================================================================
    // Offscreen and sub-pixel polygons cost a draw call and show nothing: reject them here.
    bool MyVectorRender::PolyVisible(const Vector2* p, int n) const
    {
        float minX = p[0].x, maxX = p[0].x, minY = p[0].y, maxY = p[0].y;
        for (int i = 1; i < n; ++i)
        {
            if (p[i].x < minX) minX = p[i].x; else if (p[i].x > maxX) maxX = p[i].x;
            if (p[i].y < minY) minY = p[i].y; else if (p[i].y > maxY) maxY = p[i].y;
        }
        if (maxX < 0.0f || minX > m_f.w || maxY < 0.0f || minY > m_f.h) return false;
        return (maxX - minX) >= 0.9f || (maxY - minY) >= 0.9f;
    }

    void MyVectorRender::PushPoly(const Vector2* p, int n, const MyColor& c, float depth)
    {
        m_polys.push_back({ static_cast<int>(m_pts.size()), n, c });
        for (int i = 0; i < n; ++i) m_pts.push_back(p[i]);
        m_keys.push_back({ depth, static_cast<int>(m_polys.size()) - 1 });
    }

    // DISPLAY ADJUSTMENT (Video tab: brightness / contrast, 0.5 - 1.5, 1 = neutral).  The 3D model shaders already apply these; this vector painter never did, so changing them had no effect on the
    // vector games.  Every colour is mapped through the same transform as the shaders - contrast about mid-grey, then brightness - at the moment a batch is filled, so equal colours still map to equal
    // colours and keep batching.  A 256-entry table is rebuilt only when either setting changes, and nothing at all is done while both are neutral.  The config is read live: the Video tab's sliders
    // apply as they move, and a saved / reloaded value takes effect on the next frame.
    static uint8_t s_dispLut[256]; static float s_dispB = -1.0f, s_dispC = -1.0f; static bool s_dispNeutral = true;
    static void RefreshDisplayLut()
    {
        const float b = static_cast<float>(std::clamp(config.myConfig.brightness, 0.5L, 1.5L)), c = static_cast<float>(std::clamp(config.myConfig.contrast, 0.5L, 1.5L));
        if (b == s_dispB && c == s_dispC) return;
        s_dispB = b; s_dispC = c; s_dispNeutral = std::fabs(b - 1.0f) < 0.002f && std::fabs(c - 1.0f) < 0.002f;
        for (int i = 0; i < 256; ++i) { const float x = (static_cast<float>(i) / 255.0f - 0.5f) * c + 0.5f, y = x * b; s_dispLut[i] = static_cast<uint8_t>(std::clamp(y, 0.0f, 1.0f) * 255.0f + 0.5f); }
    }
    // THE PAINTER'S SORT, far to near.  This runs every frame over up to kMaxPolys (49152) keys, so big frames use an LSD RADIX SORT: three 11 / 11 / 10-bit passes over a packed
    // 64-bit key (depth bits high, submission index low) through preallocated static buffers - about 3-5 times faster than std::sort with a two-field comparator.  The float depth is
    // turned into an unsigned integer that sorts in the same order (flip every bit of a negative, only the sign bit of a positive) and then inverted, so ASCENDING integer order is
    // DESCENDING depth (far first).  A radix sort is STABLE, so equal depths keep their submission order exactly like the comparator's index tie-break.  Small frames (under 512 keys)
    // keep std::sort: zeroing the 3 x 2048 histograms would cost more than it saves.  Render thread only (the buffers are function statics, grown once, never shrunk).
    static void SortKeysFarToNear(std::vector<SortKey>& keys)
    {
        const size_t n = keys.size();
        if (n < 2) return;
        if (n < 512)
        {
            std::sort(keys.begin(), keys.end(), [](const SortKey& a, const SortKey& b) { return (a.depth != b.depth) ? (a.depth > b.depth) : (a.index < b.index); });
            return;
        }
        static std::vector<uint64_t> bufA, bufB;
        if (bufA.size() < n) { bufA.resize(n); bufB.resize(n); }
        static uint32_t hist[3][2048];
        std::memset(hist, 0, sizeof(hist));
        for (size_t i = 0; i < n; ++i)
        {
            uint32_t u; std::memcpy(&u, &keys[i].depth, 4);
            u ^= (u & 0x80000000u) ? 0xFFFFFFFFu : 0x80000000u;                           // ascending integer order = ascending float order
            u = ~u;                                                                       // ... = DESCENDING depth
            bufA[i] = (static_cast<uint64_t>(u) << 32) | static_cast<uint32_t>(keys[i].index);
            ++hist[0][u & 2047u]; ++hist[1][(u >> 11) & 2047u]; ++hist[2][u >> 22];
        }
        for (int pass = 0; pass < 3; ++pass)                                              // exclusive prefix sums
        {
            uint32_t sum = 0;
            for (int bin = 0; bin < 2048; ++bin) { const uint32_t c = hist[pass][bin]; hist[pass][bin] = sum; sum += c; }
        }
        for (size_t i = 0; i < n; ++i) { const uint32_t u = static_cast<uint32_t>(bufA[i] >> 32); bufB[hist[0][u & 2047u]++] = bufA[i]; }
        for (size_t i = 0; i < n; ++i) { const uint32_t u = static_cast<uint32_t>(bufB[i] >> 32); bufA[hist[1][(u >> 11) & 2047u]++] = bufB[i]; }
        for (size_t i = 0; i < n; ++i) { const uint32_t u = static_cast<uint32_t>(bufA[i] >> 32); bufB[hist[2][u >> 22]++] = bufA[i]; }
        for (size_t i = 0; i < n; ++i)                                                    // back into the keys (the depth is recovered from the key; Flush only uses the index)
        {
            uint32_t u = ~static_cast<uint32_t>(bufB[i] >> 32);
            u ^= (u & 0x80000000u) ? 0x80000000u : 0xFFFFFFFFu;
            float d; std::memcpy(&d, &u, 4);
            keys[i].depth = d; keys[i].index = static_cast<int>(static_cast<uint32_t>(bufB[i]));
        }
    }

    // Sorts far to near and fills.  Consecutive polygons of ONE colour become ONE batch (one path geometry + one fill instead of one per
    // polygon: shadows, grid lines and pellets collapse to a few calls).
    void MyVectorRender::Flush(Renderer& r)
    {
        // far to near; equal depths keep their SUBMISSION order (radix sort above: stable; std::sort path: the index is the tie-break)
        SortKeysFarToNear(m_keys);

        RefreshDisplayLut();                                                                  // (once per flush: picks up a slider change or a saved value at once)
        m_batchPts.clear(); m_batchCnt.clear();
        MyColor curColor;
        bool haveColor = false;
        int batches = 0;
        auto flushBatch = [&]()
        {
            if (m_batchCnt.empty()) return;
            MyColor fillColor = curColor; if (!s_dispNeutral) { fillColor.r = s_dispLut[curColor.r]; fillColor.g = s_dispLut[curColor.g]; fillColor.b = s_dispLut[curColor.b]; }       // the Video tab's brightness / contrast
            r.DrawFilledPolygonBatch(m_batchPts.data(), m_batchCnt.data(), static_cast<int>(m_batchCnt.size()), fillColor);
            m_batchPts.clear(); m_batchCnt.clear();
            ++batches;
        };
        for (const SortKey& key : m_keys)
        {
            const Poly& p = m_polys[key.index];
            if (!haveColor || p.color.r != curColor.r || p.color.g != curColor.g || p.color.b != curColor.b || p.color.a != curColor.a || m_batchCnt.size() >= 384)
            {
                flushBatch();
                curColor = p.color;
                haveColor = true;
            }
            m_batchPts.push_back(&m_pts[p.first]);
            m_batchCnt.push_back(p.count);
        }
        flushBatch();
        m_statBatches = batches;
    }

    //==============================================================================================
    // Mesh submission
    //==============================================================================================
    void MyVectorRender::SubmitMesh(const Mesh& mesh, const Mat3& modelRot, const MyVector& scale, const MyVector& pos,
                                    const MyColor& base, bool drawFirst, bool keepShape)
    {
        const size_t nv = mesh.verts.size();
        if (nv == 0 || nv > static_cast<size_t>(kMaxMeshVerts)) return;

        if (m_capture)                                                       // every face, in world space, with its own paint
        {
            MyVector out[kMaxPolyVerts];
            for (const Face& face : mesh.faces)
            {
                const int cnt = static_cast<int>(face.idx.size());
                if (cnt < 3 || cnt > kMaxPolyVerts) continue;
                for (int k = 0; k < cnt; ++k)
                {
                    const MyVector& v = mesh.verts[face.idx[k]];
                    out[k] = modelRot.Mul(MyVector(v.x * scale.x, v.y * scale.y, v.z * scale.z)) + pos;
                }
                m_capture(m_captureUser, out, cnt, face.fixedColor ? face.color : base);
            }
            return;
        }

        const MyVector T = m_f.viewRot.Mul(pos - m_f.camPos);                // instance centre in view space
        if (!drawFirst)
        {
            const float worldR = mesh.radius * MyMath::Max(scale.x, MyMath::Max(scale.y, scale.z));
            if (T.z + worldR < 0.1f) { ++m_statCulled; return; }
            if (T.z > worldR + 0.1f)
            {
                const float inv = m_f.focal / T.z;
                const float pr = worldR * inv, sx = m_f.cx + T.x * inv, sy = m_f.cy - T.y * inv;
                if (sx + pr < 0.0f || sx - pr > m_f.w || sy + pr < 0.0f || sy - pr > m_f.h) { ++m_statCulled; return; }
                // The thresholds scale with the vector-quality level: a slower machine swaps models for dots (and drops tiny ones) sooner.
                if (keepShape)
                {
                    if (pr < kLodCullPx) { ++m_statCulled; return; }                                              // only a sub-pixel speck is skipped
                }
                else if (pr < kLodBillboardPx * m_vq.lodMul)
                {
                    if (pr < kLodCullPx * m_vq.lodMul) { ++m_statCulled; return; }
                    static const float kHx[6] = { 1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f }, kHy[6] = { 0.0f, 0.866f, 0.866f, 0.0f, -0.866f, -0.866f };
                    Vector2 hex[6];
                    for (int i = 0; i < 6; ++i) hex[i] = Vector2(sx + kHx[i] * pr, sy + kHy[i] * pr);
                    const MyColor& src = (!lightsManager.GetVectorFlat() && !mesh.faces.empty() && mesh.faces[0].fixedColor) ? mesh.faces[0].color : base;
                    const float lk = 0.72f * lightsManager.GetVectorBrightness();                                                        // distant dots obey the torch-light too
                    PushPoly(hex, 6, MyColor(static_cast<uint8_t>(src.r * lk), static_cast<uint8_t>(src.g * lk), static_cast<uint8_t>(src.b * lk), static_cast<uint8_t>(src.a * m_meshAlpha)), T.z);
                    ++m_statLod;
                    return;
                }
            }
        }

        // M turns normals (rotation only); Ms = M * diag(scale) takes a local vertex straight to view space: view = Ms * local + T.
        const Mat3 M  = m_f.viewRot * modelRot;
        const Mat3 Ms = M.Scaled(scale);

        static MyVector vv[kMaxMeshVerts];                                   // view-space vertices
        static Vector2  sv[kMaxMeshVerts];                                   // their screen positions (valid where vv[i].z >= 0.1)
        for (size_t i = 0; i < nv; ++i)
        {
            const MyVector v = Ms.Mul(mesh.verts[i]) + T;
            vv[i] = v;
            if (v.z >= 0.1f)                                                 // ONE perspective divide per vertex, shared by every face that uses it
            {
                const float invZ = m_f.focal / v.z;
                sv[i] = Vector2(m_f.cx + v.x * invZ, m_f.cy - v.y * invZ);
            }
        }

        static Vector2 pp[kMaxPolyVerts];
        float lr = 0.0f, lg = 0.0f, lb = 0.0f;                                // light spilling onto this instance, 0..255 added
        if (m_spill > 0.0f && !drawFirst && mesh.radius * MyMath::Max(scale.x, MyMath::Max(scale.y, scale.z)) < 14.0f)
        {
            lightsManager.VectorLightColourAt(pos, lr, lg, lb);
            lr *= 255.0f * m_spill; lg *= 255.0f * m_spill; lb *= 255.0f * m_spill;
        }
        for (const Face& face : mesh.faces)
        {
            if (m_polys.size() >= static_cast<size_t>(kMaxPolys)) return;

            const MyVector n = M.Mul(face.normal);                           // rotation-only: valid while scale is mild
            if (n.Dot(vv[face.idx[0]]) >= 0.0f) continue;                    // faces away from the eye (eye = view-space origin)

            const int cnt = static_cast<int>(face.idx.size());
            float zSum = 0.0f;
            bool ok = true;
            for (int k = 0; k < cnt; ++k)
            {
                const int vi = face.idx[k];
                if (vv[vi].z < 0.1f) { ok = false; break; }                  // behind / too close to the camera
                pp[k] = sv[vi];
                zSum += vv[vi].z;
            }
            if (!ok || !PolyVisible(pp, cnt)) continue;

            float shade = (face.glow || lightsManager.GetVectorFlat()) ? 1.0f : lightsManager.VectorLambert(n) * face.tone;   // ambient + diffuse (flat: full brightness)
            shade = std::floor(shade * 10.0f + 0.5f) * 0.1f;                  // quantise: neighbouring faces share a colour -> bigger batches
            const MyColor& bc = (face.fixedColor && !lightsManager.GetVectorFlat()) ? face.color : base;          // per-face paint overrides the instance colour (except in flat mode)
            shade *= lightsManager.GetVectorBrightness();                                             // after quantising, so dim light stays smooth
            // The light TINT (lightsManager.SetVectorTint): the lamp's colour multiplies the lit colour of every face, so a warm lamp warms the model.  Off (1,1,1) unless a game sets it.
            float sr = shade, sg = shade, sb = shade;
            if (lightsManager.VectorTinted() && !face.glow && !lightsManager.GetVectorFlat()) { sr *= lightsManager.GetVectorTintR(); sg *= lightsManager.GetVectorTintG(); sb *= lightsManager.GetVectorTintB(); }
            PushPoly(pp, cnt, MyColor(static_cast<uint8_t>((std::min)(255.0f, bc.r * sr + lr)), static_cast<uint8_t>((std::min)(255.0f, bc.g * sg + lg)), static_cast<uint8_t>((std::min)(255.0f, bc.b * sb + lb)), static_cast<uint8_t>(bc.a * m_meshAlpha)),
                     drawFirst ? 1.0e9f : zSum * FAST_INV_INT(cnt) - face.depthBias);          // average depth: table reciprocal instead of a divide
        }
    }

    // A big CONVEX body (a planet): its visible faces never overlap, so their draw order does not matter.  Every face gets the SAME depth
    // plus a tiny per-colour rank, so faces of one colour sit side by side after the depth sort and merge into one batched fill - roughly
    // 160 faces become a few dozen fills.  depthBias < 0 draws the body later (nearer): clouds, haze.
    void MyVectorRender::SubmitMeshGrouped(const Mesh& mesh, const Mat3& modelRot, const MyVector& scale, const MyVector& pos,
                                           const MyColor& base, float depthBias)
    {
        const size_t nv = mesh.verts.size();
        if (nv == 0 || nv > static_cast<size_t>(kMaxMeshVerts)) return;
        const MyVector T = m_f.viewRot.Mul(pos - m_f.camPos);
        if (T.z < 0.5f) return;
        const Mat3 M  = m_f.viewRot * modelRot;
        const Mat3 Ms = M.Scaled(scale);                                     // scale folded into the matrix: one multiply per vertex
        static MyVector vv[kMaxMeshVerts];
        for (size_t i = 0; i < nv; ++i) vv[i] = Ms.Mul(mesh.verts[i]) + T;

        static std::vector<uint32_t> colourKey;                              // grow-only scratch (no per-call allocation once warm)
        static std::vector<int> order;
        colourKey.clear();
        const size_t firstKey = m_keys.size();
        static Vector2 pp[kMaxPolyVerts];
        for (const Face& face : mesh.faces)
        {
            if (m_polys.size() >= static_cast<size_t>(kMaxPolys)) break;
            const MyVector n = M.Mul(face.normal);
            if (n.Dot(vv[face.idx[0]]) >= 0.0f) continue;
            const int cnt = static_cast<int>(face.idx.size());
            bool ok = true;
            for (int k = 0; k < cnt; ++k)
            {
                const MyVector& v = vv[face.idx[k]];
                if (v.z < 0.1f) { ok = false; break; }
                const float invZ = m_f.focal / v.z;
                pp[k] = Vector2(m_f.cx + v.x * invZ, m_f.cy - v.y * invZ);
            }
            if (!ok || !PolyVisible(pp, cnt)) continue;
            float shade = face.glow ? 1.0f : lightsManager.VectorLambert(n) * face.tone;
            // 20 brightness steps for the big grouped bodies: a smooth terminator.  Below detail 0.75 only 10 steps: half as many colours means
            // roughly half as many fill batches for the thousands of faces of a planet (Vector Quality reaches the planets through here).
            const float steps = (m_vq.detail > 0.75f) ? 20.0f : 10.0f;
            shade = std::floor(shade * steps + 0.5f) / steps;
            const MyColor& bc = face.fixedColor ? face.color : base;
            const MyColor c(static_cast<uint8_t>(bc.r * shade), static_cast<uint8_t>(bc.g * shade), static_cast<uint8_t>(bc.b * shade), bc.a);
            PushPoly(pp, cnt, c, T.z);
            colourKey.push_back((static_cast<uint32_t>(c.r) << 24) | (static_cast<uint32_t>(c.g) << 16) | (static_cast<uint32_t>(c.b) << 8) | c.a);
        }
        const size_t count = colourKey.size();
        order.resize(count);
        for (size_t i = 0; i < count; ++i) order[i] = static_cast<int>(i);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return colourKey[a] < colourKey[b]; });
        float rank = 0.0f;
        for (size_t i = 0; i < count; ++i)
        {
            if (i > 0 && colourKey[order[i]] != colourKey[order[i - 1]]) rank += 1.0f;
            m_keys[firstKey + order[i]].depth = T.z + depthBias + rank * 1.0e-4f;                  // one colour = one depth = one batch
        }
    }

    void MyVectorRender::SubmitArrow(const Mesh& arrowMesh, const MyVector& origin, const MyVector& v, const MyColor& color, float thickness)
    {
        const float len = v.Magnitude();
        if (len < 0.02f) return;
        const MyQuaternion q = MyQuaternion::FromToRotation(MyVector::Right(), v);   // trig-free alignment of +X onto v
        SubmitMesh(arrowMesh, Mat3::FromQuat(q), MyVector(len, thickness, thickness), origin, color);
    }

    void MyVectorRender::SubmitObject(const Mesh& mesh, const MyQuaternion& q, const MyVector& scale, const MyVector& pos,
                                      const MyColor& color, float shadowY, const MyColor& shadowColor, float shadowDepth, float shadowBias)
    {
        const Mat3 rot = Mat3::FromQuat(q);
        SubmitShadow(mesh, rot, scale, pos, shadowY, shadowColor, shadowDepth, shadowBias);
        SubmitMesh(mesh, rot, scale, pos, color);
    }

    //==============================================================================================
    // Level of detail
    //==============================================================================================
    // A triangle-faced sphere of F faces covering radius r shows about F / 2 faces of area 2.3 * r^2 / F each, so one face's edge is
    // sqrt(2.3 * r^2 / F) pixels; once that falls below ~5.5 px extra faces are invisible work, so a coarser tier is used.  The minimum edge
    // grows with the quality level (lodMul), so Low / Auto-under-load drop tiers sooner.  Pass a projected radius that does not change as
    // the object moves (computed at a fixed distance) so the tier cannot flicker.
    const Mesh& MyVectorRender::PickMeshLod(const Mesh* const* tiers, int topTier, float projectedRadiusPx) const
    {
        const float minEdge = 5.5f * m_vq.lodMul;
        const float minEdge2 = minEdge * minEdge;
        for (int t = topTier; t > 0; --t)
        {
            const float faces = static_cast<float>(tiers[t]->faces.size());
            if (faces > 0.0f && 2.3f * projectedRadiusPx * projectedRadiusPx / faces >= minEdge2) return *tiers[t];
        }
        return *tiers[0];
    }

    // The dense (subdiv 5, 20480 faces) planet only pays off when the globe is big: its faces are ~2 px across at a projected radius of ~190 px,
    // so smaller than that the light one looks identical and costs a quarter.  It is ONLY used at full quality (detail >= 1).
    const Mesh& MyVectorRender::PlanetLod(const Mesh& hi, const Mesh& lo, const Mesh& mn, const MyVector& pos, float radius) const
    {
        if (m_vq.detail <= 0.45f && !mn.verts.empty()) return mn;
        if (hi.verts.empty() || m_vq.detail < 0.999f) return lo;
        const float z = m_f.viewRot.Mul(pos - m_f.camPos).z;
        if (z < 0.5f) return lo;
        return (radius * m_f.focal / z >= 190.0f * m_vq.lodMul) ? hi : lo;
    }

    //==============================================================================================
    // World polygons, shadows, floor
    //==============================================================================================
    void MyVectorRender::SubmitWorldPoly(const MyVector* pts, int n, const MyColor& color, float depth, float bias)
    {
        if (n < 3 || n > kMaxPolyVerts) return;
        if (m_capture) { m_capture(m_captureUser, pts, n, color); return; }
        if (m_polys.size() >= static_cast<size_t>(kMaxPolys)) return;
        // Transform to view space and CLIP against the near plane (dropping the whole polygon when one corner was behind the camera made big
        // floors, grids and lines vanish as the camera moved toward a map edge).
        const float kNear = 0.5f;
        static MyVector vs[kMaxPolyVerts];                                   // static scratch: no per-call zero-fill (runs thousands of times a frame)
        bool anyBehind = false, anyFront = false;
        for (int k = 0; k < n; ++k)
        {
            vs[k] = m_f.viewRot.Mul(pts[k] - m_f.camPos);
            if (vs[k].z < kNear) anyBehind = true; else anyFront = true;
        }
        if (!anyFront) return;                                               // entirely behind the camera
        static MyVector clipped[kMaxPolyVerts * 2];
        const MyVector* src = vs;
        int cnt = n;
        if (anyBehind)                                                       // Sutherland-Hodgman against z = kNear
        {
            cnt = 0;
            for (int k = 0; k < n; ++k)
            {
                const MyVector& a = vs[k]; const MyVector& b = vs[(k + 1) % n];
                const bool ain = a.z >= kNear, bin = b.z >= kNear;
                if (ain) clipped[cnt++] = a;
                if (ain != bin)
                {
                    const float f = (kNear - a.z) / (b.z - a.z);
                    clipped[cnt++] = MyVector(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, kNear);
                }
            }
            if (cnt < 3) return;
            src = clipped;
        }
        static Vector2 pp[kMaxPolyVerts * 2];
        float zSum = 0.0f;
        for (int k = 0; k < cnt; ++k)
        {
            const float invZ = m_f.focal / src[k].z;
            pp[k] = Vector2(m_f.cx + src[k].x * invZ, m_f.cy - src[k].y * invZ);
            zSum += src[k].z;
        }
        if (!PolyVisible(pp, cnt)) { ++m_statCulled; return; }
        MyColor lit = color;
        if (m_spill > 0.0f && color.a >= 200)
        {
            const MyVector across = pts[n / 2] - pts[0];
            if (across.Dot(across) < 200.0f)
            {
                float r = 0.0f, g = 0.0f, b = 0.0f;
                lightsManager.VectorLightColourAt((pts[0] + pts[n / 2]) * 0.5f, r, g, b);
                const float k = 255.0f * m_spill;
                lit.r = static_cast<uint8_t>((std::min)(255.0f, color.r + r * k));
                lit.g = static_cast<uint8_t>((std::min)(255.0f, color.g + g * k));
                lit.b = static_cast<uint8_t>((std::min)(255.0f, color.b + b * k));
            }
        }
        PushPoly(pp, cnt, lit, (depth > 0.0f) ? depth : zSum * FAST_INV_INT(cnt) - bias);
    }

    MyVector MyVectorRender::LightTravel()
    {
        static const MyVector d = MyVector(-0.35f, -1.0f, -0.25f).Normalized();
        return d;
    }

    MyVector MyVectorRender::ProjectToPlaneY(const MyVector& p, float planeY)
    {
        const MyVector L = LightTravel();
        float s = (planeY - p.y) / L.y;
        if (s < 0.0f) s = 0.0f;
        MyVector q = p + L * s;
        q.y = planeY + 0.004f;                                               // hair above the surface: no z-fight
        return q;
    }

    // Shadow of a convex mesh projected straight down onto a stepped terrain top (the land is a row of cube columns).
    void MyVectorRender::SubmitTerrainShadow(const Mesh& mesh, const Mat3& rot, const MyVector& scale, const MyVector& pos, const MyColor& color)
    {
        const TerrainShadowCtx& T = m_tshadow;
        if (!T.top) return;
        const float invW = 1.0f / T.colW;
        const Mat3 rs = rot.Scaled(scale);                                   // scale folded into the matrix: one multiply per vertex
        static MyVector wv[kMaxMeshVerts];
        // Height cue: the higher the object is above the land under its centre, the smaller its shadow (down to 35 % at 11+ units up).
        const float h0 = pos.y - T.top((std::floor(pos.x * invW) + 0.5f) * T.colW, T.arg);
        const float k = MyMath::Clamp(1.0f - 0.06f * MyMath::Max(0.0f, h0), 0.35f, 1.0f);
        for (size_t i = 0; i < mesh.verts.size(); ++i)
        {
            const MyVector w = rs.Mul(mesh.verts[i]) + pos;
            const float wx = pos.x + (w.x - pos.x) * k;                                     // shrunk about the object's centre
            const float xc = (std::floor(wx * invW) + 0.5f) * T.colW;                       // centre of the column this vertex is over
            const float z = MyMath::Clamp(T.zc + (w.z - pos.z) * k, T.zc - T.zHalf, T.zc + T.zHalf);   // centred on the top face, never over its edges
            wv[i] = MyVector(wx, T.top(xc, T.arg) + 0.004f, z);                            // a hair above the top: no z-fight
        }
        MyVector fp[kMaxPolyVerts];
        for (const Face& face : mesh.faces)
        {
            if (rot.Mul(face.normal).y <= 0.0f) continue;                                   // straight-down light: only up-facing faces form the silhouette
            const int n = static_cast<int>(face.idx.size());
            if (n > kMaxPolyVerts) continue;
            for (int q = 0; q < n; ++q) fp[q] = wv[face.idx[q]];
            SubmitWorldPoly(fp, n, color, T.depth, (T.depth > 0.0f) ? 0.0f : 0.15f);        // explicit depth (T.depth) or real depth with a small bias: just after the tops it lies on
        }
    }

    void MyVectorRender::SubmitTopEllipse(const MyVector& centre, const MyVector& ax, const MyVector& az, float rx, float rz, const MyColor& color, float bias)
    {
        if (!m_vq.shadows) return;                                           // it is a shadow: honour the Vector Shadows setting
        const auto& ring = FAST_UNIT_CIRCLE(8);                              // precalculated octagon: no trig per frame
        if (ring.size() < 8) return;
        MyVector pts[8];
        for (int i = 0; i < 8; ++i) pts[i] = centre + ax * (ring[i].x * rx) + az * (ring[i].y * rz);
        SubmitWorldPoly(pts, 8, color, 0.0f, bias);
    }

    void MyVectorRender::SubmitShadow(const Mesh& mesh, const Mat3& rot, const MyVector& scale, const MyVector& pos, float planeY,
                                      const MyColor& color, float depth, float bias)
    {
        if (!m_vq.shadows) return;                                           // the Video tab's "Vector Shadows" switch (or the Auto level under load)
        if (mesh.verts.empty() || mesh.verts.size() > static_cast<size_t>(kMaxMeshVerts)) return;
        {   // A shadow under an object smaller than a few pixels is invisible: skip the projection altogether.
            const MyVector tv = m_f.viewRot.Mul(pos - m_f.camPos);
            if (tv.z > 0.1f && mesh.radius * MyMath::Max(scale.x, MyMath::Max(scale.y, scale.z)) * m_f.focal / tv.z < 4.0f * m_vq.lodMul) return;
        }
        if (m_tshadow.active) { SubmitTerrainShadow(mesh, rot, scale, pos, color); return; }     // landscape games: land the shadow on the column tops
        const MyVector L = LightTravel();
        const Mat3 rs = rot.Scaled(scale);
        static MyVector wv[kMaxMeshVerts];
        // Height cue: the higher the object is above the plane, the smaller its shadow (down to 35 % at 11+ units), shrunk about where its centre lands.
        const float k = MyMath::Clamp(1.0f - 0.06f * MyMath::Max(0.0f, pos.y - planeY), 0.35f, 1.0f);
        const MyVector c = ProjectToPlaneY(pos, planeY);
        for (size_t i = 0; i < mesh.verts.size(); ++i)
        {
            const MyVector q = ProjectToPlaneY(rs.Mul(mesh.verts[i]) + pos, planeY);
            wv[i] = MyVector(c.x + (q.x - c.x) * k, q.y, c.z + (q.z - c.z) * k);
        }
        MyVector fp[kMaxPolyVerts];
        for (const Face& face : mesh.faces)
        {
            if (rot.Mul(face.normal).Dot(L) >= 0.0f) continue;               // faces away from the light
            const int n = static_cast<int>(face.idx.size());
            if (n > kMaxPolyVerts) continue;
            for (int q = 0; q < n; ++q) fp[q] = wv[face.idx[q]];
            SubmitWorldPoly(fp, n, color, depth, bias);
        }
    }

    void MyVectorRender::SubmitHullShadow(const Mesh& mesh, const Mat3& rot, const MyVector& scale, const MyVector& pos, float planeY,
                                          const MyColor& color, float depth, float bias)
    {
        if (!m_vq.shadows) return;
        const size_t nv = mesh.verts.size();
        if (nv < 3 || nv > static_cast<size_t>(kMaxMeshVerts)) return;
        {   // invisible under a tiny object: same test as SubmitShadow
            const MyVector tv = m_f.viewRot.Mul(pos - m_f.camPos);
            if (tv.z > 0.1f && mesh.radius * MyMath::Max(scale.x, MyMath::Max(scale.y, scale.z)) * m_f.focal / tv.z < 4.0f * m_vq.lodMul) return;
        }

        // Project every vertex along the light ray onto the plane (the maths of ProjectToPlaneY, with the light direction fetched once).
        const MyVector L = LightTravel();
        const float invLy = 1.0f / L.y;
        const Mat3 rs = rot.Scaled(scale);
        static MyVector wv[kMaxMeshVerts];
        static int order[kMaxMeshVerts];
        const float k = MyMath::Clamp(1.0f - 0.06f * MyMath::Max(0.0f, pos.y - planeY), 0.35f, 1.0f);
        const float cs = MyMath::Max(0.0f, (planeY - pos.y) * invLy), cx = pos.x + L.x * cs, cz = pos.z + L.z * cs;
        for (size_t i = 0; i < nv; ++i)
        {
            const MyVector p = rs.Mul(mesh.verts[i]) + pos;
            float s = (planeY - p.y) * invLy;
            if (s < 0.0f) s = 0.0f;
            wv[i] = MyVector(cx + (p.x + L.x * s - cx) * k, planeY + 0.004f, cz + (p.z + L.z * s - cz) * k);
            order[i] = static_cast<int>(i);
        }

        // Andrew's monotone chain on (x, z): sort by x then z, build the lower hull, then the upper hull.
        std::sort(order, order + nv, [](int a, int b) { return wv[a].x < wv[b].x || (wv[a].x == wv[b].x && wv[a].z < wv[b].z); });
        static int hull[kMaxMeshVerts + 1];
        int h = 0;
        auto cross = [](int o, int a, int b) { return (wv[a].x - wv[o].x) * (wv[b].z - wv[o].z) - (wv[a].z - wv[o].z) * (wv[b].x - wv[o].x); };
        for (size_t i = 0; i < nv; ++i)
        {
            while (h >= 2 && cross(hull[h - 2], hull[h - 1], order[i]) <= 0.0f) --h;
            hull[h++] = order[i];
        }
        const int lowerEnd = h + 1;
        for (int i = static_cast<int>(nv) - 2; i >= 0; --i)
        {
            while (h >= lowerEnd && cross(hull[h - 2], hull[h - 1], order[i]) <= 0.0f) --h;
            hull[h++] = order[i];
        }
        --h;                                                                 // the last point repeats the first
        if (h < 3) return;

        // A convex hull can be cut into fans that share hull[0]; each fan stays within the polygon size limit.
        static MyVector poly[kMaxPolyVerts];
        int start = 1;
        while (start < h - 1)
        {
            int n = 0;
            poly[n++] = wv[hull[0]];
            const int stop = (std::min)(h, start + (kMaxPolyVerts - 1));
            for (int i = start; i < stop; ++i) poly[n++] = wv[hull[i]];
            if (n >= 3) SubmitWorldPoly(poly, n, color, depth, bias);
            start = stop - 1;                                                // the next fan begins at this fan's last point
        }
    }

    void MyVectorRender::SubmitFloor(const Rect2& f, const MyColor& floorCol, const MyColor& gridCol, float spacing)
    {
        if (spacing <= 0.0f) return;
        const float m = 4.0f;                                                // draw a little beyond the playfield
        const MyVector quad[4] = { MyVector(f.x0 - m, 0, f.y0 - m), MyVector(f.x1 + m, 0, f.y0 - m),
                                   MyVector(f.x1 + m, 0, f.y1 + m), MyVector(f.x0 - m, 0, f.y1 + m) };
        SubmitWorldPoly(quad, 4, floorCol, kDepthFloor);
        const float t = 0.035f;
        for (float x = std::ceil(f.x0 / spacing) * spacing; x <= f.x1; x += spacing)
        {
            const MyVector q[4] = { MyVector(x - t, 0.002f, f.y0), MyVector(x + t, 0.002f, f.y0), MyVector(x + t, 0.002f, f.y1), MyVector(x - t, 0.002f, f.y1) };
            SubmitWorldPoly(q, 4, gridCol, kDepthGrid);
        }
        for (float z = std::ceil(f.y0 / spacing) * spacing; z <= f.y1; z += spacing)
        {
            const MyVector q[4] = { MyVector(f.x0, 0.002f, z - t), MyVector(f.x1, 0.002f, z - t), MyVector(f.x1, 0.002f, z + t), MyVector(f.x0, 0.002f, z + t) };
            SubmitWorldPoly(q, 4, gridCol, kDepthGrid);
        }
    }

    //==============================================================================================
    // Explosions
    //==============================================================================================
    void MyVectorRender::SubmitFx(const MyExplosionFX& fx, const MyBlastStyles& bs, const FxMeshes& meshes)
    {
        if (!m_vq.fx || !meshes.puff || !meshes.cube || !meshes.octa) return;     // the Video tab's "Vector Effects" switch
        const Mesh& puff = *meshes.puff;
        const Mesh& cube = *meshes.cube;
        const Mesh& octa = *meshes.octa;
        static float cs[25], sn[25];                                         // the 24-segment unit circle, built once
        static bool init = false;
        if (!init) { for (int i = 0; i <= 24; ++i) { const float a = static_cast<float>(i) * MyMath::kTwoPi / 24.0f; cs[i] = FastTrig::Cos(a); sn[i] = FastTrig::Sin(a); } init = true; }
        const Mat3 ident = Mat3::FromQuat(MyQuaternion::Identity());
        const int stride = m_vq.ringStride;                                  // 1, 2 or 3: 24, 12 or 8 segments (all divide 24)

        // ---- the signature blast styles --------------------------------------------------------------------------------------------
        for (size_t i = 0; i < bs.Capacity(); ++i)
        {
            if (m_polys.size() >= kFxPolyBudget) return;                     // keep headroom for the ships and shots drawn around the blast
            const MyBlastParticle& p = bs.At(i);
            if (p.life <= 0.0f || p.delay > 0.0f) continue;
            const int aq = static_cast<int>(MyBlastStyles::Alpha(p) * 7.0f + 0.5f);   // opacity in 7 steps so neighbouring particles share a colour and batch
            if (aq <= 0) continue;
            const float k = static_cast<float>(aq) / 7.0f;
            const float prog = MyBlastStyles::Progress(p);
            const uint8_t A = static_cast<uint8_t>(36 * aq);
            const MyColor col(static_cast<uint8_t>(p.r * k), static_cast<uint8_t>(p.g * k), static_cast<uint8_t>(p.b * k), A);
            switch (p.type)
            {
            case MyBlastType::Ember:                                        // a glowing bead that shrinks as it cools
            {
                const float e = p.size * (0.4f + 0.6f * (1.0f - prog));
                SubmitMesh(puff, ident, MyVector(e, e, e), p.pos, col);
                break;
            }
            case MyBlastType::Shard:                                        // a tumbling plate (flat < 1) or a cube; Pixelate shards snap to a grid and blink out
            {
                MyVector pos = p.pos;
                if (p.thick > 0.0f)
                {
                    if (prog > 0.6f && (static_cast<int>(p.life * 24.0f) & 1)) break;
                    pos = MyVector(std::floor(pos.x / p.thick) * p.thick, std::floor(pos.y / p.thick) * p.thick, std::floor(pos.z / p.thick) * p.thick);
                }
                const float e = p.size * (0.5f + 0.5f * (1.0f - prog));
                SubmitMesh(cube, Mat3::FromQuat(p.orient), MyVector(e, e * p.flat, e), pos, MyColor(p.r, p.g, p.b, 255));
                break;
            }
            case MyBlastType::Bolt:                                         // a streak along its direction; lightning links flicker
            {
                if (p.thick > 0.0f && p.vel.SqrMagnitude() < 1.0e-4f && (static_cast<int>(p.life * 60.0f) & 1)) break;
                const float len = p.size * (0.6f + 0.4f * (1.0f - prog));
                const MyQuaternion q = MyQuaternion::FromToRotation(MyVector::Right(), p.dir);
                SubmitMesh(octa, Mat3::FromQuat(q), MyVector(len, p.thick, p.thick), p.pos, col);
                break;
            }
            case MyBlastType::Orb:                                          // a translucent glowing shell
            {
                const float R = MyBlastStyles::Radius(p);
                SubmitMesh(puff, ident, MyVector(R, R, R), p.pos, MyColor(p.r, p.g, p.b, static_cast<uint8_t>(18 * aq)));
                break;
            }
            default:                                                        // Ring: thin quads round a circle in the plane of p.dir
            {
                const float rr = MyBlastStyles::Radius(p);
                if (rr < 0.05f) break;
                MyVector u = p.dir.Cross(MyVector::Up());
                if (u.SqrMagnitude() < 1.0e-4f) u = p.dir.Cross(MyVector::Right());
                u = u.Normalized();
                const MyVector v = p.dir.Cross(u);
                const float th = p.thick * (1.0f - 0.5f * prog);
                const float ri = MyMath::Max(0.0f, rr - th), ro = rr + th;
                for (int s = 0; s < 24; s += stride)
                {
                    const int s1 = s + stride;
                    const MyVector q[4] = { p.pos + u * (ri * cs[s]) + v * (ri * sn[s]), p.pos + u * (ro * cs[s]) + v * (ro * sn[s]),
                                            p.pos + u * (ro * cs[s1]) + v * (ro * sn[s1]), p.pos + u * (ri * cs[s1]) + v * (ri * sn[s1]) };
                    SubmitWorldPoly(q, 4, col, 0.0f, 0.0f);
                }
                break;
            }
            }
        }

        // ---- the explosion family: shock-waves, fireballs, sparks, smoke, flak ---------------------------------------------------------
        for (size_t i = 0; i < fx.Capacity(); ++i)
        {
            if (m_polys.size() >= kFxPolyBudget) return;
            const MyExpParticle& p = fx.At(i);
            if (p.life <= 0.0f) continue;
            const float prog = MyExplosionFX::Progress(p);
            const int aq = static_cast<int>(MyExplosionFX::Alpha(p) * 7.0f + 0.5f);
            if (aq <= 0) continue;
            const float k = static_cast<float>(aq) / 7.0f;                   // fades brightness as well as opacity (it works on any background)
            const uint8_t A = static_cast<uint8_t>(36 * aq);
            const float R = MyExplosionFX::Radius(p);
            switch (p.type)
            {
            case MyExpType::Shockwave:
            case MyExpType::Implosion:                                      // rings: thin quads round a circle in the plane of p.normal
            {
                MyVector u = p.normal.Cross(MyVector::Up());
                if (u.SqrMagnitude() < 1.0e-4f) u = p.normal.Cross(MyVector::Right());
                u = u.Normalized();
                const MyVector v = p.normal.Cross(u);
                for (int rp = 0; rp < p.ripples; ++rp)                      // the second ring ripples along behind the first, thinner and fainter
                {
                    const float rr = R * (1.0f - 0.17f * static_cast<float>(rp));
                    if (rr < 0.05f) continue;
                    const float th = p.thickness * (1.0f - 0.55f * prog) * (1.0f - 0.35f * static_cast<float>(rp));
                    const float rk = k * (1.0f - 0.45f * static_cast<float>(rp));
                    const MyColor col(static_cast<uint8_t>(p.r * rk), static_cast<uint8_t>(p.g * rk), static_cast<uint8_t>(p.b * rk), A);
                    const float ri = MyMath::Max(0.0f, rr - th), ro = rr + th;
                    for (int s = 0; s < 24; s += stride)
                    {
                        const int s1 = s + stride;
                        const MyVector q[4] = { p.pos + u * (ri * cs[s]) + v * (ri * sn[s]), p.pos + u * (ro * cs[s]) + v * (ro * sn[s]),
                                                p.pos + u * (ro * cs[s1]) + v * (ro * sn[s1]), p.pos + u * (ri * cs[s1]) + v * (ri * sn[s1]) };
                        SubmitWorldPoly(q, 4, col, 0.0f, 0.0f);
                    }
                }
                break;
            }
            case MyExpType::Fireball:                                       // white-hot -> the blast colour -> dark red as it cools
            {
                const float hr = 255.0f, hg = 248.0f, hb = 215.0f, cr = 110.0f, cg = 28.0f, cb = 18.0f;
                float fr, fg, fb;
                if (prog < 0.35f) { const float f = prog / 0.35f;           fr = hr + (p.r - hr) * f; fg = hg + (p.g - hg) * f; fb = hb + (p.b - hb) * f; }
                else              { const float f = (prog - 0.35f) / 0.65f; fr = p.r + (cr - p.r) * f; fg = p.g + (cg - p.g) * f; fb = p.b + (cb - p.b) * f; }
                SubmitMesh(puff, ident, MyVector(R, R, R), p.pos, MyColor(static_cast<uint8_t>(fr * k), static_cast<uint8_t>(fg * k), static_cast<uint8_t>(fb * k), A));
                break;
            }
            case MyExpType::Sparks:                                         // a streak along the direction of travel, shrinking as it dies
            {
                if (p.vel.SqrMagnitude() < 1.0e-4f) break;
                const float len = p.size * (0.5f + 0.5f * (1.0f - prog));
                const MyQuaternion q = MyQuaternion::FromToRotation(MyVector::Right(), p.vel.Normalized());
                SubmitMesh(octa, Mat3::FromQuat(q), MyVector(len, len * 0.12f, len * 0.12f), p.pos, MyColor(static_cast<uint8_t>(p.r * k), static_cast<uint8_t>(p.g * k), static_cast<uint8_t>(p.b * k), A));
                break;
            }
            case MyExpType::Smoke:
                SubmitMesh(puff, ident, MyVector(R, R, R), p.pos, MyColor(static_cast<uint8_t>(p.r * k), static_cast<uint8_t>(p.g * k), static_cast<uint8_t>(p.b * k), A));
                break;
            default:                                                        // flak: a near-black puff with a red core that dies first
                SubmitMesh(puff, ident, MyVector(R, R, R), p.pos, MyColor(static_cast<uint8_t>(34 * k), static_cast<uint8_t>(30 * k), static_cast<uint8_t>(36 * k), A));
                if (prog < 0.5f) { const float c = R * 0.55f, f = 1.0f - 2.0f * prog; SubmitMesh(puff, ident, MyVector(c, c, c), p.pos, MyColor(static_cast<uint8_t>(255 * f), static_cast<uint8_t>(90 * f), static_cast<uint8_t>(40 * f), 255)); }
                break;
            }
        }
    }

    void MyVectorRender::SubmitCubeBooms(const MyCubeExplosion& boom, const Mesh& cube, float shadowY)
    {
        for (size_t i = 0; i < boom.Capacity(); ++i)
        {
            if (m_polys.size() >= kFxCubePolyBudget) break;
            const MyCubeParticle& p = boom.At(i);
            if (p.life <= 0.0f) continue;
            const float s = p.size * (0.35f + 0.65f * MyCubeExplosion::Fade(p));      // shrink as the debris dies
            const MyVector scale(s, s, s);
            const Mat3 rot = Mat3::FromQuat(p.orient);
            if (shadowY > -1.0e8f)
                SubmitShadow(cube, rot, scale, p.pos, shadowY, MyColor(10, 12, 24, 255), kDepthShadow);
            SubmitMesh(cube, rot, scale, p.pos, MyColor(p.r, p.g, p.b, 255));
        }
    }

    //==============================================================================================
    // Quality governor
    //==============================================================================================
    void MyVectorRender::UpdateQuality(const QualitySettings& c, float dt, bool resetScene)
    {
        const bool optimise = c.quality == 0 && c.autoOptimizeGames;
        AdaptiveGameOptions fitted;
        if (optimise) {
            m_autoQuality.Update(0, c.targetFps, false);
            fitted = m_autoGames.Update(dt, c.targetFps, c.game, c.activeGameplay && !resetScene, c.environment);
        }
        else m_autoGames.Suspend();
        const float automaticDetail = optimise ? fitted.detail
            : m_autoQuality.Update(dt, c.targetFps, c.quality == 0, resetScene);
        float detail;
        switch (c.quality)
        {
        case 1:  detail = 0.25f; break;
        case 2:  detail = 0.60f; break;
        case 3:  detail = 1.00f; break;
        default: detail = automaticDetail; break;
        }

        const float userDist = MyMath::Clamp(c.detailDist, 0.5f, 2.0f) * fitted.distance;
        m_vq.detail     = detail;
        if (resetScene || m_lodDetail < 0.0f || MyMath::Abs(detail - m_lodDetail) >= 0.2f || detail >= 0.999f)
            m_lodDetail = detail;
        m_vq.lodMul     = (1.0f + (1.0f - m_lodDetail) * 2.5f) / userDist;                    // 1 at full detail; 3.5 at the minimum; the user's Detail Distance divides it
        // Hysteresis, and only the lowest levels drop shadows: off below 0.25 (the fixed Low level and Auto's bottom steps), back on above 0.35.  Auto moves the detail in steps of
        // 0.1 / 0.05 around its target; a hard threshold made every shadow pop on and off each time it crossed, and higher thresholds kept them off for minutes in a busy scene.
        if (detail < 0.25f) m_shadowsOn = false; else if (detail > 0.35f) m_shadowsOn = true;
        m_vq.shadows    = c.shadows && m_shadowsOn && fitted.shadows;
        m_vq.fx         = c.effects && fitted.effects;
        m_vq.lighting   = (std::min)(std::clamp(c.lighting, 0, 3), fitted.lighting);
        m_vq.ringStride = (detail > 0.75f) ? 1 : ((detail > 0.45f) ? 2 : 3);
        m_vq.particles  = MyMath::Clamp(c.particles, 0.25f, 1.0f) * (0.35f + 0.65f * detail);
    }

    void MyVectorRender::UpdateQualityFromConfig(float dt, bool resetScene, int game, bool activeGameplay)
    {
        const MyConfig& c = config.myConfig;
        QualitySettings s;
        s.quality    = c.vectorQuality;
        s.targetFps  = c.vectorTargetFps;
        s.detailDist = static_cast<float>(c.vectorDetailDist);          // long double in the config; plain float in the hot paths
        s.shadows    = c.vectorShadows;
        s.particles  = static_cast<float>(c.vectorParticles);
        s.effects    = c.vectorEffects;
        s.autoOptimizeGames = c.vectorAutoOptimizeGames;
        s.lighting = c.vectorLighting; s.game = game; s.activeGameplay = activeGameplay;
        s.environment = AdaptiveGameQuality::Environment(static_cast<int>(m_f.w), static_cast<int>(m_f.h), c.rendererType,
            c.vectorLighting, c.vectorShadows, c.vectorEffects, s.detailDist, s.particles,
            c.enableVSync, c.antiAliasingEnabled, c.msaaEnabled, c.msaaSamples);
        UpdateQuality(s, dt, resetScene);
    }

    void MyVectorRender::ApplyParticleDensity(MyCubeExplosion& boom, MyExplosionFX& fx, MyBlastStyles& bs) const
    {
        boom.SetDensity(m_vq.particles);                                 // cheap, so it is simply set every frame
        fx.SetDensity(m_vq.particles);
        bs.SetDensity(m_vq.particles);
    }

    // Hue wheel built from ONE table lookup: cos(a - 120) and cos(a - 240) are rotations of (cos a, sin a).
    MyColor HueColor(float hue01, float value)
    {
        float s, c;
        FAST_SINCOS_DEG(hue01 * 360.0f, s, c);
        const float r = 0.5f + 0.5f * c;
        const float g = 0.5f + 0.5f * (-0.5f * c + 0.8660254f * s);
        const float b = 0.5f + 0.5f * (-0.5f * c - 0.8660254f * s);
        return MyColor(static_cast<uint8_t>(255.0f * r * value), static_cast<uint8_t>(255.0f * g * value),
                       static_cast<uint8_t>(255.0f * b * value), 255);
    }

    // ---- Universal 2D drawing helpers (see VectorRender.h) --------------------------------------------------------------------------------------------------
    void DrawThickSegment(Renderer& r, float x0, float y0, float x1, float y1, float width, const MyColor& color)
    {
        const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
        if (len2 < 1.0e-6f) return;                                                    // a zero-length segment has no direction: nothing to draw
        const float k = width * 0.5f / std::sqrt(len2);                                // half the width along the unit normal
        const float nx = -dy * k, ny = dx * k;
        const Vector2 q[4] = { Vector2(x0 + nx, y0 + ny), Vector2(x1 + nx, y1 + ny), Vector2(x1 - nx, y1 - ny), Vector2(x0 - nx, y0 - ny) };
        r.DrawFilledPolygon(q, 4, color);
    }

    void DrawCloud2D(Renderer& r, float cx, float cy, float w, unsigned seed, const MyColor& lit, const MyColor& shade, float alpha)
    {
        constexpr int N = 12, M = 14;                                                  // puffs, and points per puff outline
        // PERFORMANCE: fixed static buffers (no allocation per cloud) and a sine / cosine table built once.  Render thread only.
        static Vector2 pts[N * M];
        static const Vector2* ptr[N]; static int cnt[N];
        static float cs[M], sn[M]; static bool init = false;
        if (!init)
        {
            for (int i = 0; i < M; ++i) { const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(M); cs[i] = FastTrig::Cos(a); sn[i] = FastTrig::Sin(a); }
            init = true;
        }
        auto hash = [seed](int k, int t) { unsigned h = seed * 747796405u + static_cast<unsigned>(k) * 2891336453u + static_cast<unsigned>(t) * 1274126177u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return static_cast<float>(h & 0xFFFF) / 65535.0f; };
        float px[N], py[N], rd[N], dm[N];
        for (int k = 0; k < N; ++k)
        {
            const float u = (static_cast<float>(k) + 0.5f) / static_cast<float>(N) * 2.0f - 1.0f;      // -1 .. 1 across the cloud
            dm[k] = std::sqrt(MyMath::Max(0.0f, 1.0f - u * u));                                         // dome height at this puff
            rd[k] = w * (0.060f + 0.090f * dm[k] * (0.55f + 0.9f * hash(k, 1)));
            px[k] = cx + u * w * 0.46f + (hash(k, 2) - 0.5f) * w * 0.05f;
            py[k] = cy - rd[k] * 0.85f - dm[k] * w * 0.11f * (0.35f + 0.65f * hash(k, 3));               // the lowest puffs rest on the base line, the middle ones pile higher
        }
        // One pass = every puff (or only the upper ones) as an ellipse offset / scaled by its radius, all in ONE batched fill of one colour.
        auto pass = [&](float ox, float oy, float sc, float ry, const MyColor& c, float a, bool topOnly)
        {
            int n = 0;
            for (int k = 0; k < N; ++k)
            {
                if (topOnly && dm[k] < 0.55f) continue;
                Vector2* q = &pts[n * M];
                const float x = px[k] + ox * rd[k], y = py[k] + oy * rd[k], rx = rd[k] * sc, rry = rd[k] * sc * ry;
                for (int i = 0; i < M; ++i) q[i] = Vector2(x + cs[i] * rx, y + sn[i] * rry);
                ptr[n] = q; cnt[n] = M; ++n;
            }
            if (n > 0) r.DrawFilledPolygonBatch(ptr, cnt, n, MyColor(c.r, c.g, c.b, static_cast<uint8_t>(MyMath::Clamp(a * alpha, 0.0f, 255.0f))));
        };
        const MyColor mid(static_cast<uint8_t>((shade.r + lit.r) / 2), static_cast<uint8_t>((shade.g + lit.g) / 2), static_cast<uint8_t>((shade.b + lit.b) / 2), 255);
        pass(0.0f, 0.0f, 1.55f, 0.85f, lit, 26.0f, false);                             // soft haze round the edge
        pass(0.0f, 0.18f, 1.00f, 0.92f, shade, 240.0f, false);                         // the dark underside
        pass(-0.06f, -0.06f, 0.93f, 0.92f, mid, 245.0f, false);                        // the body
        pass(-0.17f, -0.27f, 0.66f, 0.88f, lit, 250.0f, true);                         // sunlit tops
        pass(-0.28f, -0.40f, 0.30f, 0.80f, MyColor(255, 255, 255, 255), 120.0f, true); // a few brighter highlights
        {   // the flat base: a stretched ellipse in the shade colour hides the lower curve of the bottom puffs
            Vector2 base[M];
            for (int i = 0; i < M; ++i) base[i] = Vector2(cx + cs[i] * w * 0.52f, cy + 0.004f * w + sn[i] * w * 0.028f);
            r.DrawFilledPolygon(base, M, MyColor(shade.r, shade.g, shade.b, static_cast<uint8_t>(MyMath::Clamp(150.0f * alpha, 0.0f, 255.0f))));
        }
    }
}

//==================================================================================================
// MyVectorText
//==================================================================================================
namespace MyVectorText
{
    float SinW(float a) { return FAST_SIN(MyMath::Repeat(a, MyMath::kTwoPi)); }       // table sine with an O(1) wrap (animations never stop)

    void TextF(Renderer& r, float x, float y, const MyColor& col, float size, const wchar_t* fmt, ...)
    {
        wchar_t buf[256];
        va_list args;
        va_start(args, fmt);
        #if defined(PLATFORM_WINDOWS)
            std::vswprintf(buf, sizeof(buf) / sizeof(buf[0]), fmt, args);   // truncates (and terminates) when the text is too long
        #else
            VcVswprintf(buf, sizeof(buf) / sizeof(buf[0]), fmt, args);
        #endif
        va_end(args);
        buf[(sizeof(buf) / sizeof(buf[0])) - 1] = L'\0';
        r.DrawMyText(std::wstring(buf), Vector2(x, y), col, size);
    }

    // The 7-segment layout shared by DrawNumber and the digit glyphs: A=1 B=2 C=4 D=8 E=16 F=32 G=64.
    static const uint8_t kSevenMask[10] = { 63, 6, 91, 79, 102, 109, 125, 7, 127, 111 };
    static const float   kSevenSeg[7][4] = { {-0.3f, 0.5f, 0.3f, 0.5f}, {0.3f, 0.5f, 0.3f, 0.0f}, {0.3f, 0.0f, 0.3f, -0.5f},
                                             {-0.3f, -0.5f, 0.3f, -0.5f}, {-0.3f, 0.0f, -0.3f, -0.5f}, {-0.3f, 0.5f, -0.3f, 0.0f},
                                             {-0.3f, 0.0f, 0.3f, 0.0f} };

    // Symbols and punctuation: ! @ # $ % ^ & * ( ) _ + = - < > ; : ' " , . / ? ` ~  (lower case letters map to the capitals).  Dots are short strokes so every consumer of the font draws them.
    static const Glyph* GetSymbolGlyph(wchar_t c)
    {
        switch (c)
        {
        case L'!': { static const Glyph g = { 2, { {0.0f, 0.5f, 0.0f, -0.15f}, {0.0f, -0.42f, 0.0f, -0.5f} } }; return &g; }
        case L'@': { static const Glyph g = { 12, { {0.3f, -0.15f, 0.3f, -0.25f}, {0.3f, -0.25f, 0.15f, -0.5f}, {0.15f, -0.5f, -0.15f, -0.5f}, {-0.15f, -0.5f, -0.3f, -0.3f}, {-0.3f, -0.3f, -0.3f, 0.3f}, {-0.3f, 0.3f, -0.15f, 0.5f}, {-0.15f, 0.5f, 0.15f, 0.5f}, {0.15f, 0.5f, 0.3f, 0.3f}, {-0.1f, 0.15f, 0.1f, 0.15f}, {0.1f, 0.15f, 0.1f, -0.15f}, {0.1f, -0.15f, -0.1f, -0.15f}, {-0.1f, -0.15f, -0.1f, 0.15f} } }; return &g; }
        case L'#': { static const Glyph g = { 4, { {-0.08f, 0.5f, -0.16f, -0.5f}, {0.16f, 0.5f, 0.08f, -0.5f}, {-0.3f, 0.18f, 0.3f, 0.18f}, {-0.3f, -0.18f, 0.3f, -0.18f} } }; return &g; }
        case L'$': { static const Glyph g = { 7, { {0.3f, 0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, -0.3f, 0.0f}, {-0.3f, 0.0f, 0.3f, 0.0f}, {0.3f, 0.0f, 0.3f, -0.5f}, {0.3f, -0.5f, -0.3f, -0.5f}, {0.0f, 0.62f, 0.0f, 0.5f}, {0.0f, -0.5f, 0.0f, -0.62f} } }; return &g; }
        case L'%': { static const Glyph g = { 9, { {-0.3f, 0.5f, -0.08f, 0.5f}, {-0.08f, 0.5f, -0.08f, 0.14f}, {-0.08f, 0.14f, -0.3f, 0.14f}, {-0.3f, 0.14f, -0.3f, 0.5f}, {0.08f, -0.14f, 0.3f, -0.14f}, {0.3f, -0.14f, 0.3f, -0.5f}, {0.3f, -0.5f, 0.08f, -0.5f}, {0.08f, -0.5f, 0.08f, -0.14f}, {-0.3f, -0.5f, 0.3f, 0.5f} } }; return &g; }
        case L'^': { static const Glyph g = { 2, { {-0.25f, 0.0f, 0.0f, 0.5f}, {0.0f, 0.5f, 0.25f, 0.0f} } }; return &g; }
        case L'&': { static const Glyph g = { 8, { {0.0f, 0.5f, -0.2f, 0.35f}, {-0.2f, 0.35f, -0.2f, 0.15f}, {-0.2f, 0.15f, 0.3f, -0.5f}, {0.0f, 0.5f, 0.2f, 0.35f}, {0.2f, 0.35f, -0.3f, -0.3f}, {-0.3f, -0.3f, -0.15f, -0.5f}, {-0.15f, -0.5f, 0.1f, -0.5f}, {0.1f, -0.5f, 0.3f, -0.15f} } }; return &g; }
        case L'*': { static const Glyph g = { 3, { {0.0f, 0.3f, 0.0f, -0.3f}, {-0.25f, 0.15f, 0.25f, -0.15f}, {-0.25f, -0.15f, 0.25f, 0.15f} } }; return &g; }
        case L'(': { static const Glyph g = { 3, { {0.1f, 0.5f, -0.1f, 0.3f}, {-0.1f, 0.3f, -0.1f, -0.3f}, {-0.1f, -0.3f, 0.1f, -0.5f} } }; return &g; }
        case L')': { static const Glyph g = { 3, { {-0.1f, 0.5f, 0.1f, 0.3f}, {0.1f, 0.3f, 0.1f, -0.3f}, {0.1f, -0.3f, -0.1f, -0.5f} } }; return &g; }
        case L'_': { static const Glyph g = { 1, { {-0.3f, -0.5f, 0.3f, -0.5f} } }; return &g; }
        case L'+': { static const Glyph g = { 2, { {-0.25f, 0.0f, 0.25f, 0.0f}, {0.0f, 0.25f, 0.0f, -0.25f} } }; return &g; }
        case L'=': { static const Glyph g = { 2, { {-0.25f, 0.12f, 0.25f, 0.12f}, {-0.25f, -0.12f, 0.25f, -0.12f} } }; return &g; }
        case L'<': { static const Glyph g = { 2, { {0.2f, 0.35f, -0.2f, 0.0f}, {-0.2f, 0.0f, 0.2f, -0.35f} } }; return &g; }
        case L'>': { static const Glyph g = { 2, { {-0.2f, 0.35f, 0.2f, 0.0f}, {0.2f, 0.0f, -0.2f, -0.35f} } }; return &g; }
        case L';': { static const Glyph g = { 3, { {0.0f, 0.2f, 0.0f, 0.12f}, {0.0f, -0.15f, 0.0f, -0.3f}, {0.0f, -0.3f, -0.08f, -0.45f} } }; return &g; }
        case L'\'': { static const Glyph g = { 1, { {0.0f, 0.5f, 0.0f, 0.25f} } }; return &g; }
        case L'\"': { static const Glyph g = { 2, { {-0.1f, 0.5f, -0.1f, 0.25f}, {0.1f, 0.5f, 0.1f, 0.25f} } }; return &g; }
        case L',': { static const Glyph g = { 2, { {0.0f, -0.4f, 0.0f, -0.5f}, {0.0f, -0.5f, -0.08f, -0.62f} } }; return &g; }
        case L'.': { static const Glyph g = { 1, { {0.0f, -0.42f, 0.0f, -0.5f} } }; return &g; }
        case L'/': { static const Glyph g = { 1, { {-0.25f, -0.5f, 0.25f, 0.5f} } }; return &g; }
        case L'?': { static const Glyph g = { 7, { {-0.3f, 0.3f, -0.15f, 0.5f}, {-0.15f, 0.5f, 0.15f, 0.5f}, {0.15f, 0.5f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.3f, 0.15f}, {0.3f, 0.15f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, -0.15f}, {0.0f, -0.42f, 0.0f, -0.5f} } }; return &g; }
        case L'`': { static const Glyph g = { 1, { {-0.1f, 0.5f, 0.05f, 0.3f} } }; return &g; }
        case L'~': { static const Glyph g = { 3, { {-0.3f, -0.05f, -0.15f, 0.1f}, {-0.15f, 0.1f, 0.15f, -0.1f}, {0.15f, -0.1f, 0.3f, 0.05f} } }; return &g; }
        default: return nullptr;
        }
    }

    const Glyph* GetGlyph(wchar_t c)
    {
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - 32);          // lower case draws as the capital
        static const Glyph G = { 5, { {-0.3f, 0.5f, 0.3f, 0.5f}, {-0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, -0.5f}, {0.3f, -0.5f, 0.3f, 0.0f}, {0.3f, 0.0f, 0.0f, 0.0f} } };
        static const Glyph A = { 3, { {-0.3f, -0.5f, 0.0f, 0.5f}, {0.0f, 0.5f, 0.3f, -0.5f}, {-0.15f, -0.1f, 0.15f, -0.1f} } };
        static const Glyph M = { 4, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.3f, 0.5f}, {0.3f, 0.5f, 0.3f, -0.5f} } };
        static const Glyph E = { 4, { {-0.3f, 0.5f, 0.3f, 0.5f}, {-0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, 0.0f, 0.2f, 0.0f}, {-0.3f, -0.5f, 0.3f, -0.5f} } };
        static const Glyph O = { 8, { {-0.3f, 0.3f, -0.15f, 0.5f}, {-0.15f, 0.5f, 0.15f, 0.5f}, {0.15f, 0.5f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.3f, -0.3f},
                                      {0.3f, -0.3f, 0.15f, -0.5f}, {0.15f, -0.5f, -0.15f, -0.5f}, {-0.15f, -0.5f, -0.3f, -0.3f}, {-0.3f, -0.3f, -0.3f, 0.3f} } };
        static const Glyph D = { 6, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.1f, 0.5f}, {0.1f, 0.5f, 0.3f, 0.25f}, {0.3f, 0.25f, 0.3f, -0.25f}, {0.3f, -0.25f, 0.1f, -0.5f}, {0.1f, -0.5f, -0.3f, -0.5f} } };
        static const Glyph W = { 4, { {-0.3f, 0.5f, -0.15f, -0.5f}, {-0.15f, -0.5f, 0.0f, 0.1f}, {0.0f, 0.1f, 0.15f, -0.5f}, {0.15f, -0.5f, 0.3f, 0.5f} } };
        if (c >= L'0' && c <= L'9')
        {
            static Glyph dg[10]; static bool built = false;                                    // built once from the 7-segment masks the score digits use
            if (!built)
            {
                for (int d = 0; d < 10; ++d)
                {
                    dg[d].n = 0;
                    for (int sg = 0; sg < 7; ++sg) if (kSevenMask[d] & (1 << sg)) { for (int k = 0; k < 4; ++k) dg[d].s[dg[d].n][k] = kSevenSeg[sg][k]; ++dg[d].n; }
                }
                built = true;
            }
            return &dg[c - L'0'];
        }
        static const Glyph V = { 2, { {-0.3f, 0.5f, 0.0f, -0.5f}, {0.0f, -0.5f, 0.3f, 0.5f} } };
        static const Glyph R = { 7, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.2f, 0.5f}, {0.2f, 0.5f, 0.3f, 0.35f}, {0.3f, 0.35f, 0.3f, 0.15f},
                                      {0.3f, 0.15f, 0.2f, 0.0f}, {0.2f, 0.0f, -0.3f, 0.0f}, {0.0f, 0.0f, 0.3f, -0.5f} } };
        static const Glyph S = { 5, { {0.3f, 0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, -0.3f, 0.0f}, {-0.3f, 0.0f, 0.3f, 0.0f}, {0.3f, 0.0f, 0.3f, -0.5f}, {0.3f, -0.5f, -0.3f, -0.5f} } };
        static const Glyph H = { 3, { {-0.3f, -0.5f, -0.3f, 0.5f}, {0.3f, -0.5f, 0.3f, 0.5f}, {-0.3f, 0.0f, 0.3f, 0.0f} } };
        static const Glyph I = { 3, { {-0.2f, 0.5f, 0.2f, 0.5f}, {0.0f, 0.5f, 0.0f, -0.5f}, {-0.2f, -0.5f, 0.2f, -0.5f} } };
        static const Glyph P = { 4, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.3f, 0.5f}, {0.3f, 0.5f, 0.3f, 0.0f}, {0.3f, 0.0f, -0.3f, 0.0f} } };
        static const Glyph N = { 3, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.3f, -0.5f}, {0.3f, -0.5f, 0.3f, 0.5f} } };
        static const Glyph Colon = { 2, { {0.0f, 0.28f, 0.0f, 0.16f}, {0.0f, -0.16f, 0.0f, -0.28f} } };
        // The rest of the alphabet and a dash, so any name ("FLAT GRID", "CYLINDER", "TRIANGLE PRISM" ...) can be written in full.
        static const Glyph B = { 8, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.2f, 0.5f}, {0.2f, 0.5f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.2f, 0.0f},
                                      {0.2f, 0.0f, -0.3f, 0.0f}, {0.2f, 0.0f, 0.3f, -0.3f}, {0.3f, -0.3f, 0.2f, -0.5f}, {0.2f, -0.5f, -0.3f, -0.5f} } };
        static const Glyph C = { 3, { {0.3f, 0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, -0.5f} } };
        static const Glyph F = { 3, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.5f, 0.3f, 0.5f}, {-0.3f, 0.0f, 0.2f, 0.0f} } };
        static const Glyph J = { 4, { {0.0f, 0.5f, 0.3f, 0.5f}, {0.15f, 0.5f, 0.15f, -0.3f}, {0.15f, -0.3f, 0.0f, -0.5f}, {0.0f, -0.5f, -0.3f, -0.3f} } };
        static const Glyph K = { 3, { {-0.3f, -0.5f, -0.3f, 0.5f}, {-0.3f, 0.0f, 0.3f, 0.5f}, {-0.1f, 0.15f, 0.3f, -0.5f} } };
        static const Glyph L = { 2, { {-0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, -0.5f} } };
        static const Glyph Q = { 9, { {-0.3f, 0.3f, -0.15f, 0.5f}, {-0.15f, 0.5f, 0.15f, 0.5f}, {0.15f, 0.5f, 0.3f, 0.3f}, {0.3f, 0.3f, 0.3f, -0.3f},
                                      {0.3f, -0.3f, 0.15f, -0.5f}, {0.15f, -0.5f, -0.15f, -0.5f}, {-0.15f, -0.5f, -0.3f, -0.3f}, {-0.3f, -0.3f, -0.3f, 0.3f}, {0.05f, -0.2f, 0.35f, -0.55f} } };
        static const Glyph T = { 2, { {-0.3f, 0.5f, 0.3f, 0.5f}, {0.0f, 0.5f, 0.0f, -0.5f} } };
        static const Glyph U = { 3, { {-0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, -0.5f}, {0.3f, -0.5f, 0.3f, 0.5f} } };
        static const Glyph X = { 2, { {-0.3f, 0.5f, 0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, 0.5f} } };
        static const Glyph Y = { 3, { {-0.3f, 0.5f, 0.0f, 0.0f}, {0.3f, 0.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, -0.5f} } };
        static const Glyph Z = { 3, { {-0.3f, 0.5f, 0.3f, 0.5f}, {0.3f, 0.5f, -0.3f, -0.5f}, {-0.3f, -0.5f, 0.3f, -0.5f} } };
        static const Glyph Dash = { 1, { {-0.2f, 0.0f, 0.2f, 0.0f} } };
        // Small punctuation uses the same unit box as letters but sits on the
        // baseline, keeping comma/period spacing correct in centred labels.
        static const Glyph Period = { 1, { {0.0f, -0.40f, 0.0f, -0.50f} } };
        static const Glyph Comma = { 2, { {0.0f, -0.40f, 0.0f, -0.50f}, {0.0f, -0.50f, -0.08f, -0.62f} } };
        switch (c) { case L'S': return &S; case L'H': return &H; case L'I': return &I; case L'P': return &P; case L'N': return &N; case L':': return &Colon;
                     case L'G': return &G; case L'A': return &A; case L'M': return &M; case L'E': return &E; case L'O': return &O; case L'V': return &V; case L'D': return &D; case L'W': return &W; case L'R': return &R;
                     case L'B': return &B; case L'C': return &C; case L'F': return &F; case L'J': return &J; case L'K': return &K; case L'L': return &L; case L'Q': return &Q;
                     case L'T': return &T; case L'U': return &U; case L'X': return &X; case L'Y': return &Y; case L'Z': return &Z; case L'-': return &Dash;
                     case L'.': return &Period; case L',': return &Comma; default: return GetSymbolGlyph(c); }      // every other symbol (see GetSymbolGlyph)
    }

    // SCRIPTS WITHOUT STROKE SHAPES (accented, Cyrillic, East Asian, Indic, Arabic ...): when the string holds such a letter the WHOLE string is drawn
    // from font outlines (VectorScript), or by the platform's text renderer where no outlines exist.  Returns false when the stroke font can draw it.
    // Pure ASCII costs one pass over the string.  Render thread only.  y is the text's vertical centre; maxWidth > 0 shrinks the line to fit.
    static bool ScriptText(Renderer& r, const wchar_t* s, size_t n, float x, float y, float h, const MyColor& col, bool centered, float maxWidth)
    {
        float ems = 0.0f; bool needed = false;
        for (size_t i = 0; i < n; ++i)
        {
            ems += (s[i] >= 0x2E80) ? 1.0f : 0.55f;                                // East Asian letters are full width
            if (!needed && s[i] >= 0x80 && !GetGlyph(s[i])) needed = true;
        }
        if (!needed) return false;
        static std::wstring text; text.assign(s, n);                               // (reused: no allocation once grown)
        if (const VectorScript::Shape* shape = VectorScript::Get(text))
        {
            float em = h * 1.40f;
            if (maxWidth > 0.0f && shape->width * em > maxWidth) em = maxWidth / shape->width;
            const float left = centered ? x - shape->width * em * 0.5f : x, base = y + em * 0.35f;
            const float th = (std::max)(0.55f, em * 0.026f);
            const std::vector<float>& g = shape->segments;
            for (size_t i = 0; i + 3 < g.size(); i += 4)
            {
                const float xa = left + g[i] * em, ya = base + g[i + 1] * em, xb = left + g[i + 2] * em, yb = base + g[i + 3] * em;
                const float dx = xb - xa, dy = yb - ya, len = std::sqrt(dx * dx + dy * dy);
                if (len < 0.01f) continue;
                const float ux = -dy / len * th, uy = dx / len * th;
                const Vector2 quad[4] = { Vector2(xa + ux, ya + uy), Vector2(xb + ux, yb + uy), Vector2(xb - ux, yb - uy), Vector2(xa - ux, ya - uy) };
                r.DrawFilledPolygon(quad, 4, col);
            }
            return true;
        }
        float size = h * 1.45f, width = ems * size;
        if (maxWidth > 0.0f && width > maxWidth) { size *= maxWidth / width; width = maxWidth; }
        r.DrawMyText(text, Vector2(centered ? x - width * 0.5f : x, y - size * 0.6f), col, size);
        return true;
    }

    void DrawVectorText(Renderer& r, const std::wstring& english, float x, float y,
                        float h, const MyColor& col, bool centered)
    {
        const std::wstring& text = Translator::Get().Active() ? Translator::Get().Tr(english) : english;
        if (ScriptText(r, text.c_str(), text.size(), x, y, h, col, centered, 0.0f)) return;
        const float adv = h * 0.78f;
        const float start = centered ? x - static_cast<float>(text.size()) * adv * 0.5f : x;
        const float thickness = (std::max)(1.0f, h * 0.075f);
        for (size_t i = 0; i < text.size(); ++i) {
            wchar_t c = text[i];
            if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
            const Glyph* glyph = GetGlyph(c);
            if (!glyph) continue;
            const float gx = start + static_cast<float>(i) * adv;
            for (int k = 0; k < glyph->n; ++k) {
                const float x0 = gx + glyph->s[k][0] * h;
                const float y0 = y - glyph->s[k][1] * h;
                const float x1 = gx + glyph->s[k][2] * h;
                const float y1 = y - glyph->s[k][3] * h;
                const float dx = x1 - x0, dy = y1 - y0;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < 0.001f) continue;
                const float nx = -dy / len * thickness, ny = dx / len * thickness;
                const Vector2 quad[4] = {
                    Vector2(x0 + nx, y0 + ny), Vector2(x1 + nx, y1 + ny),
                    Vector2(x1 - nx, y1 - ny), Vector2(x0 - nx, y0 - ny)
                };
                r.DrawFilledPolygon(quad, 4, col);
            }
        }
    }

    // ---- DrawUiText: the clear, crisp stroke text of the vector windows (see VectorRender.h) ----
    void DrawUiText(Renderer& r, const std::wstring& english, float x, float y, float h, const MyColor& col, bool centered, float maxWidth)
    {
        if (english.empty() || h <= 0.5f) return;
        const std::wstring& text = Translator::Get().Active() ? Translator::Get().Tr(english) : english;
        if (ScriptText(r, text.c_str(), text.size(), x, y, h, col, centered, maxWidth)) return;
        // Layout: every character takes one advance cell (a space a little less).  Measured first so maxWidth can shrink the whole line to fit.
        const float kAdv = 0.84f, kSpace = 0.62f;
        float cells = 0.0f;
        for (wchar_t c : text) cells += (c == L' ') ? kSpace : 1.0f;
        float size = h;
        if (maxWidth > 0.0f && cells * size * kAdv > maxWidth)
            size = (std::max)(h * 0.55f, maxWidth / (cells * kAdv));                 // fit the control, but never become unreadable
        const float adv = size * kAdv;
        const float width = cells * adv;

        // Whole-pixel origin: strokes then fall on the same sub-pixel phase in every frame (no shimmer) and horizontal / vertical strokes stay sharp.
        const float left = std::floor((centered ? x - width * 0.5f : x) + 0.5f);
        const float midY = std::floor(y + 0.5f);

        // Stroke width: thin at small sizes (a 2 px stroke fills a 6 px letter), growing with the size.  `half` is the half width.
        const float half = (std::max)(0.65f, size * 0.056f);
        const float sh = (std::max)(1.0f, std::floor(size * 0.07f + 0.5f));        // shadow offset in pixels

        // Two passes: a soft dark shadow first (contrast over the moving backdrop), then the text itself.
        for (int pass = 0; pass < 2; ++pass)
        {
            const bool shadow = (pass == 0);
            if (shadow && col.a < 40) continue;                                    // a faded-out label casts no shadow
            const MyColor drawCol = shadow ? MyColor(0, 0, 0, static_cast<uint8_t>((std::min)(160, static_cast<int>(col.a) * 3 / 5))) : col;
            const float ox = shadow ? sh : 0.0f, oy = shadow ? sh : 0.0f;
            float cx = left;                                                       // left edge of the current cell
            for (wchar_t c : text)
            {
                const float cell = ((c == L' ') ? kSpace : 1.0f) * adv;
                if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
                const Glyph* glyph = GetGlyph(c);
                const float gx = cx + cell * 0.5f + ox;                            // glyphs are centred on x = 0 of their unit box
                cx += cell;
                if (!glyph) continue;
                for (int k = 0; k < glyph->n; ++k)
                {
                    const float x0 = gx + glyph->s[k][0] * size, y0 = midY + oy - glyph->s[k][1] * size;
                    const float x1 = gx + glyph->s[k][2] * size, y1 = midY + oy - glyph->s[k][3] * size;
                    float dx = x1 - x0, dy = y1 - y0;
                    const float len = std::sqrt(dx * dx + dy * dy);
                    if (len < 0.001f) continue;
                    dx /= len; dy /= len;                                          // unit direction of the stroke
                    // Square caps: the stroke is lengthened by `half` at both ends, so two strokes meeting at a corner overlap into a clean joint
                    // instead of leaving a notch.  (nx, ny) is the half-width normal.
                    const float ax = x0 - dx * half, ay = y0 - dy * half, bx = x1 + dx * half, by = y1 + dy * half;
                    const float nx = -dy * half, ny = dx * half;
                    const Vector2 quad[4] = { Vector2(ax + nx, ay + ny), Vector2(bx + nx, by + ny), Vector2(bx - nx, by - ny), Vector2(ax - nx, ay - ny) };
                    r.DrawFilledPolygon(quad, 4, drawCol);
                }
            }
        }
    }

    void DrawNumber(Renderer& r, int value, int digits, float x, float y, float h, const MyColor& col, float time, float pop)
    {
        const float hh = h * (1.0f + 0.35f * pop);                              // score "pop" when points are scored
        const float adv = hh * 0.85f, th = hh * 0.085f;
        int divisor = 1;
        for (int i = 0; i < digits - 1; ++i) divisor *= 10;
        bool leading = true;
        for (int i = 0; i < digits; ++i)
        {
            const int d = (value / divisor) % 10;
            divisor /= 10;
            if (d != 0 || i == digits - 1) leading = false;
            const MyColor c = leading ? Shade(col, 0.28f) : col;                // dim leading zeros
            float s, co;
            FAST_SINCOS_DEG(26.0f * FAST_SIN(time * 2.0f + i * 0.8f), s, co);   // each digit swings about its own vertical axis
            const float cx = x + i * adv;
            for (int sg = 0; sg < 7; ++sg)
            {
                if (!(kSevenMask[d] & (1 << sg))) continue;
                const float ax = kSevenSeg[sg][0], ay = kSevenSeg[sg][1], bx = kSevenSeg[sg][2], by = kSevenSeg[sg][3];
                const float pa = 1.0f / (1.0f + (-ax * s) * 0.9f);              // tiny perspective from the swing depth
                const float pb = 1.0f / (1.0f + (-bx * s) * 0.9f);
                const float x0 = cx + ax * co * hh * pa, y0 = y - ay * hh * pa;
                const float x1 = cx + bx * co * hh * pb, y1 = y - by * hh * pb;
                const float dx = x1 - x0, dy = y1 - y0;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < 0.001f) continue;
                const float nx = -dy / len * th, ny = dx / len * th;            // stroke half-thickness, perpendicular
                const Vector2 quad[4] = { Vector2(x0 + nx, y0 + ny), Vector2(x1 + nx, y1 + ny), Vector2(x1 - nx, y1 - ny), Vector2(x0 - nx, y0 - ny) };
                r.DrawFilledPolygon(quad, 4, c);
            }
        }
    }

    void DrawBanner(Renderer& r, const wchar_t* text, float cx, float cy, float h, const MyColor& col, float time, float age, float maxWidth)
    {
        text = Translator::Get().TrC(text);
        const int n = static_cast<int>(std::wcslen(text));
        if (ScriptText(r, text, static_cast<size_t>(n), cx, cy, h, col, true, maxWidth)) return;   // (drawn whole, without the letter animation)
        // Letters advance 0.8 x height, plus one letter width: shrink when a width limit is given.
        if (maxWidth > 0.0f && n > 0) h = (std::min)(h, maxWidth / (0.80f * static_cast<float>(n - 1) + 1.0f));
        const float adv = h * 0.80f, x0 = cx - static_cast<float>(n - 1) * adv * 0.5f;
        const MyColor hot(static_cast<uint8_t>((std::min)(255, col.r + 110)), static_cast<uint8_t>((std::min)(255, col.g + 110)), static_cast<uint8_t>((std::min)(255, col.b + 110)), 255);
        for (int i = 0; i < n; ++i)
        {
            const Glyph* gl = GetGlyph(text[i]);
            if (!gl) continue;                                                  // spaces
            const float appear = MyMath::Clamp01((age - static_cast<float>(i) * 0.10f) / 0.45f);     // letters arrive one after another
            if (appear <= 0.0f) continue;
            const float ease = 1.0f - (1.0f - appear) * (1.0f - appear);
            const float lx = x0 + static_cast<float>(i) * adv;
            const float ly = cy + h * 0.07f * SinW(time * 3.2f + static_cast<float>(i) * 0.7f) - (1.0f - ease) * h * 2.5f;     // drops in, then bobs
            const float sc = (0.6f + 0.4f * ease) * (1.0f + 0.05f * SinW(time * 5.0f + static_cast<float>(i)));
            float s, co;
            FAST_SINCOS_DEG(30.0f * SinW(time * 1.7f + static_cast<float>(i) * 0.9f), s, co);                          // swing about the vertical axis
            const float flick = ((static_cast<int>(time * 14.0f) + i * 3) % 23 == 0) ? 0.55f : 1.0f;                   // phosphor flicker
            for (int pass = 0; pass < 3; ++pass)
            {
                const float th = h * (pass == 0 ? 0.080f : (pass == 1 ? 0.040f : 0.016f)) * sc;
                const MyColor c = (pass == 0) ? Shade(col, 0.30f * flick) : ((pass == 1) ? Shade(col, flick) : Shade(hot, flick));
                for (int k = 0; k < gl->n; ++k)
                {
                    const float ax = gl->s[k][0], ay = gl->s[k][1], bx = gl->s[k][2], by = gl->s[k][3];
                    const float pa = 1.0f / (1.0f + (-ax * s) * 0.9f), pb = 1.0f / (1.0f + (-bx * s) * 0.9f);
                    const float xa = lx + ax * co * h * sc * pa, ya = ly - ay * h * sc * pa;
                    const float xb = lx + bx * co * h * sc * pb, yb = ly - by * h * sc * pb;
                    const float dx = xb - xa, dy = yb - ya, len = std::sqrt(dx * dx + dy * dy);
                    if (len < 0.001f) continue;
                    const float nx = -dy / len * th, ny = dx / len * th;
                    const Vector2 quad[4] = { Vector2(xa + nx, ya + ny), Vector2(xb + nx, yb + ny), Vector2(xb - nx, yb - ny), Vector2(xa - nx, ya - ny) };
                    r.DrawFilledPolygon(quad, 4, c);
                }
            }
        }
    }

    // ---- DrawDotText / DrawDotNumber: the dot-matrix display (DMD) text, defined here
    // (not inline in VectorRender.h) because they call Renderer methods and Renderer
    // is only forward-declared in the header (C2027 if defined there). ----
    void DrawDotText(Renderer& r, const std::wstring& text, float x, float y, float pitch, const MyColor& col,
                            bool centered, float maxWidth)
    {
        if (text.empty() || pitch <= 0.5f) return;
        const float fit = DotFitPitch(text, pitch, maxWidth);
        const float width = DotTextWidth(text, fit);
        const float left = centered ? x - width * 0.5f : x;
        const float dot = fit * 0.72f, core = fit * 0.30f;   // lit dot size, bright centre size
        const MyColor hot(static_cast<uint8_t>((std::min)(255, static_cast<int>(col.r) + 110)),
                          static_cast<uint8_t>((std::min)(255, static_cast<int>(col.g) + 110)),
                          static_cast<uint8_t>((std::min)(255, static_cast<int>(col.b) + 110)), col.a);
        for (size_t i = 0; i < text.size(); ++i)
        {
            const DotGlyph* g = DotGlyphFor(text[i]);
            const float cx = left + static_cast<float>(i) * 6.0f * fit;
            for (int row = 0; row < 7; ++row)
                for (int c = 0; c < 5; ++c)
                {
                    const float px = cx + (static_cast<float>(c) + 0.5f) * fit;
                    const float py = y + (static_cast<float>(row) + 0.5f) * fit;
                    if (!g || ((g->row[row] >> (4 - c)) & 1) == 0) continue;   // unlit dots are not drawn: the display is transparent
                    const float half = dot * 0.5f;
                    const Vector2 quad[4] = { Vector2(px - half, py - half), Vector2(px + half, py - half),
                                              Vector2(px + half, py + half), Vector2(px - half, py + half) };
                    r.DrawFilledPolygon(quad, 4, col);
                    // the LED look: a brighter centre inside the lit dot
                    {
                        const float ch = core * 0.5f;
                        const Vector2 coreQuad[4] = { Vector2(px - ch, py - ch), Vector2(px + ch, py - ch),
                                                      Vector2(px + ch, py + ch), Vector2(px - ch, py + ch) };
                        r.DrawFilledPolygon(coreQuad, 4, hot);
                    }
                }
        }
    }

    void DrawDotNumber(Renderer& r, int value, int digits, float x, float y, float pitch, const MyColor& col,
                              bool centered, float pop)
    {
        if (digits <= 0 || pitch <= 0.5f) return;
        const float p = pitch * (1.0f + 0.12f * (std::clamp)(pop, 0.0f, 1.0f));   // score pop, as DrawNumber does
        wchar_t buf[16];
        int divisor = 1;
        for (int i = 0; i < digits - 1; ++i) divisor *= 10;
        bool leading = true;
        float cx = centered ? x - DotTextWidth(std::wstring(static_cast<size_t>(digits), L'0'), p) * 0.5f : x;
        for (int i = 0; i < digits; ++i)
        {
            const int d = (value / divisor) % 10;
            divisor /= 10;
            if (d != 0 || i == digits - 1) leading = false;
            buf[0] = static_cast<wchar_t>(L'0' + d); buf[1] = L'\0';
            const MyColor c = leading ? MyColor(col.r, col.g, col.b, static_cast<uint8_t>(col.a / 5)) : col;   // faint, see-through
            DrawDotText(r, std::wstring(buf, 1), cx, y, p, c);
            cx += 6.0f * p;
        }
    }
}

// ---- forwarders: the brightness / flat state is owned by the Light system (declared in VectorRender.h) ----
void  MyVR::MyVectorRender::SetMeshLight(float l) { lightsManager.SetVectorBrightness(l); }
float MyVR::MyVectorRender::GetMeshLight() const  { return lightsManager.GetVectorBrightness(); }
void  MyVR::MyVectorRender::SetMeshFlat(bool f)   { lightsManager.SetVectorFlat(f); }
bool  MyVR::MyVectorRender::GetMeshFlat() const   { return lightsManager.GetVectorFlat(); }
