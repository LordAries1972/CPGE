// LoadingScreen.cpp -- see LoadingScreen.h.  Plain 2D polygons only: nothing is loaded or allocated per frame.
#include "Includes.h"
#include "Renderer.h"
#include "SceneManager.h"
#include "ThreadManager.h"
#include "Vectors.h"
#include "VectorRender.h"
#include "LoadingScreen.h"

#include <chrono>
#include <cmath>

extern SceneManager scene;
extern ThreadManager threadManager;

namespace
{
    float g_ldFade = 0.0f;                  // black laid over the picture while it fades in
    static void LdQuad(Renderer& r, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, const MyColor& c)
    {
        const Vector2 q[4] = { Vector2(x0, y0), Vector2(x1, y1), Vector2(x2, y2), Vector2(x3, y3) };
        r.DrawFilledPolygon(q, 4, c);
    }
    static void LdDisc(Renderer& r, float cx, float cy, float rx, float ry, const MyColor& c)
    {
        constexpr int kN = 24;
        Vector2 p[kN];
        for (int i = 0; i < kN; ++i)
        {
            const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(kN);
            p[i] = Vector2(cx + rx * std::cos(a), cy + ry * std::sin(a));
        }
        r.DrawFilledPolygon(p, kN, c);
    }
    // A soft light: stacked translucent discs, so the middle builds up and the rim fades away.  `a` = 0..1 strength.
    static void LdGlow(Renderer& r, float cx, float cy, float radius, const MyColor& c, float a)
    {
        constexpr int kRings = 7;
        const uint8_t step = static_cast<uint8_t>(MyMath::Clamp(a, 0.0f, 1.0f) * 30.0f);
        if (step == 0) return;
        for (int k = 0; k < kRings; ++k)
        {
            const float rr = radius * (1.0f - static_cast<float>(k) / static_cast<float>(kRings));
            LdDisc(r, cx, cy, rr, rr, MyColor(c.r, c.g, c.b, step));
        }
    }
    // A four-point sparkle (long cross, short diagonal cross, hot core) with its own halo.  `k` = 0..1 brightness and size.
    static void LdStar(Renderer& r, float cx, float cy, float len, float rot, const MyColor& tint, float k)
    {
        if (k <= 0.02f) return;
        LdGlow(r, cx, cy, len * 1.5f * k, tint, k);
        for (int arm = 0; arm < 4; ++arm)
        {
            const float a = rot + 0.7853982f * static_cast<float>(arm);
            const float l = len * k * ((arm & 1) ? 0.45f : 1.0f), wd = len * k * 0.075f;
            const float dx = std::cos(a), dy = std::sin(a);
            LdQuad(r, cx + dx * l, cy + dy * l, cx - dy * wd, cy + dx * wd, cx - dx * l, cy - dy * l, cx + dy * wd, cy - dx * wd,
                   MyColor(static_cast<uint8_t>(80 + tint.r * 175 / 255), static_cast<uint8_t>(80 + tint.g * 175 / 255), static_cast<uint8_t>(80 + tint.b * 175 / 255),
                           static_cast<uint8_t>(235.0f * k)));          // the arms carry the sparkle's colour (only a little white mixed in)
        }
        LdDisc(r, cx, cy, len * 0.11f * k, len * 0.11f * k, MyColor(255, 255, 255, static_cast<uint8_t>(255.0f * k)));
    }
    static float LdHash(unsigned n) { n = (n ^ 61u) ^ (n >> 16); n *= 9u; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15; return static_cast<float>(n & 0xFFFFu) / 65535.0f; }
    // Sparkles twinkling over the four corners of the panel in loading.png, each corner lighting its surroundings as they flare.
    static void LdCornerSparkles(Renderer& r, float w, float h, float s, float t)
    {
        static const float cx[4] = { 0.123f, 0.877f, 0.133f, 0.867f }, cy[4] = { 0.189f, 0.189f, 0.774f, 0.774f };
        for (int c = 0; c < 4; ++c)
        {
            const float x = w * cx[c], y = h * cy[c];
            const float breathe = 0.55f + 0.45f * std::sin(t * 2.3f + 1.7f * static_cast<float>(c));
            LdGlow(r, x, y, s * 0.15f, MyColor(255, 184, 52, 255), 0.35f + 0.35f * breathe);      // the light the corner throws
            LdGlow(r, x, y, s * 0.055f, MyColor(255, 232, 160, 255), 0.45f + 0.45f * breathe);
            // light running out along both edges of the frame
            const float ex = (c & 1) ? -1.0f : 1.0f, ey = (c & 2) ? -1.0f : 1.0f;
            for (int k = 0; k < 5; ++k)
            {
                const float a0 = s * 0.022f * static_cast<float>(k), a1 = a0 + s * 0.022f;
                const uint8_t al = static_cast<uint8_t>((90.0f - 17.0f * static_cast<float>(k)) * breathe);
                r.DrawRectangle(Vector2(ex > 0.0f ? x + a0 : x - a1, y - 1.0f), Vector2(a1 - a0, 2.0f), MyColor(255, 200, 80, al), true);
                r.DrawRectangle(Vector2(x - 1.0f, ey > 0.0f ? y + a0 : y - a1), Vector2(2.0f, a1 - a0), MyColor(255, 200, 80, al), true);
            }
            for (int i = 0; i < 5; ++i)
            {
                const unsigned id = static_cast<unsigned>(c * 5 + i);
                const float period = 0.9f + 0.7f * LdHash(id * 7u + 3u);
                const float u = t / period + LdHash(id * 13u + 1u);
                const unsigned cycle = static_cast<unsigned>(u);                 // a new spot every time a sparkle is reborn
                const float k = std::sin(3.14159265f * (u - static_cast<float>(cycle)));
                const float jx = (i == 0) ? 0.0f : (LdHash(id * 31u + cycle * 101u) - 0.5f) * s * 0.11f;
                const float jy = (i == 0) ? 0.0f : (LdHash(id * 57u + cycle * 211u) - 0.5f) * s * 0.11f;
                // a random bright colour for every sparkle, new each time it is reborn (hue from the per-cycle hash, a cosine palette kept above 110)
                const float hue = LdHash(id * 91u + cycle * 37u + 5u) * 6.2831853f;
                const MyColor tint(static_cast<uint8_t>(40.0f + 215.0f * (0.5f + 0.5f * std::cos(hue))),
                                   static_cast<uint8_t>(40.0f + 215.0f * (0.5f + 0.5f * std::cos(hue - 2.094f))),
                                   static_cast<uint8_t>(40.0f + 215.0f * (0.5f + 0.5f * std::cos(hue + 2.094f))), 255);
                LdStar(r, x + jx, y + jy, s * ((i == 0) ? 0.055f : 0.028f), 0.35f * std::sin(t * 0.7f + static_cast<float>(id)), tint, k * k);
            }
        }
    }
    // The progress bar: a bevelled metal housing with a glowing glass tube filling it.
    static void LdBar3D(Renderer& r, float bx, float by, float bw, float bh, float s, float t, float progress)
    {
        const float p = s * 0.009f, x0 = bx - p, y0 = by - p, x1 = bx + bw + p, y1 = by + bh + p;
        for (int k = 3; k >= 1; --k)                                              // drop shadow
        {
            const float g = static_cast<float>(k) * s * 0.004f;
            r.DrawRectangle(Vector2(x0 - g, y0 + g), Vector2(x1 - x0 + 2.0f * g, y1 - y0 + g), MyColor(0, 0, 0, 60), true);
        }
        LdQuad(r, x0, y0, x1, y0, bx + bw, by, bx, by, MyColor(240, 218, 150, 255));         // bevel: lit top (gold) ...
        LdQuad(r, bx, by + bh, bx + bw, by + bh, x1, y1, x0, y1, MyColor(74, 54, 18, 255));  // ... shaded bottom ...
        LdQuad(r, x0, y0, bx, by, bx, by + bh, x0, y1, MyColor(176, 144, 66, 255));         // ... and sides
        LdQuad(r, bx + bw, by, x1, y0, x1, y1, bx + bw, by + bh, MyColor(124, 96, 38, 255));
        constexpr int kStrips = 16;
        const float sh = bh / static_cast<float>(kStrips);
        const float fw = bw * MyMath::Clamp(progress, 0.0f, 1.0f);
        for (int i = 0; i < kStrips; ++i)
        {
            const float v = (static_cast<float>(i) + 0.5f) / static_cast<float>(kStrips), y = by + sh * static_cast<float>(i);
            const float dark = 8.0f + 30.0f * v;                                             // empty trough: shadowed at the top
            r.DrawRectangle(Vector2(bx, y), Vector2(bw, sh + 0.5f), MyColor(static_cast<uint8_t>(dark), static_cast<uint8_t>(dark * 0.78f), static_cast<uint8_t>(dark * 0.25f), 255), true);   // empty trough: dark bronze
            if (fw <= 0.0f) continue;
            const float lit = 0.34f + 0.66f * MyMath::Max(0.0f, std::cos((v - 0.34f) * 2.7f));   // round-tube shading
            const float gl = MyMath::Max(0.0f, 1.0f - std::fabs(v - 0.24f) * 6.0f);             // glass highlight
            r.DrawRectangle(Vector2(bx, y), Vector2(fw, sh + 0.5f),
                            MyColor(static_cast<uint8_t>(MyMath::Min(255.0f, 255.0f * lit + 60.0f * gl)),
                                    static_cast<uint8_t>(MyMath::Min(255.0f, 198.0f * lit + 190.0f * gl * gl)), static_cast<uint8_t>(MyMath::Min(255.0f, 46.0f * lit + 150.0f * gl * gl)), 255), true);   // gold tube: R > G >> B
        }
        if (fw > 1.0f)
        {
            for (int k = 0; k < 10; ++k)                                                     // warms to amber toward the leading edge
            {
                const float a = fw * static_cast<float>(k) / 10.0f;
                r.DrawRectangle(Vector2(bx + a, by), Vector2(fw - a, bh), MyColor(255, 210, 80, 9), true);
            }
            const float step = bw / 28.0f, slant = bh * 0.45f;
            for (float a = step; a < fw; a += step)                                          // slanted grooves
                LdQuad(r, bx + a, by, bx + a + 2.0f, by, bx + a + 2.0f - slant, by + bh, bx + a - slant, by + bh, MyColor(48, 30, 0, 120));
            const float sweep = std::fmod(t * 0.9f, 1.4f) * fw;                              // shine running along the tube
            for (int k = 0; k < 3; ++k)
            {
                const float half = s * (0.026f - 0.007f * static_cast<float>(k));
                const float a = MyMath::Clamp(sweep - half, 0.0f, fw), e = MyMath::Clamp(sweep + half, 0.0f, fw);
                if (e > a) LdQuad(r, bx + a, by, bx + e, by, bx + MyMath::Max(0.0f, e - slant), by + bh, bx + MyMath::Max(0.0f, a - slant), by + bh, MyColor(255, 245, 235, 55));
            }
            const float lead = bx + fw, mid = by + bh * 0.5f;
            LdDisc(r, lead, mid, bh * 0.20f, bh * 0.50f, MyColor(255, 226, 140, 255));       // the tube's end face
            LdDisc(r, lead, mid - bh * 0.12f, bh * 0.09f, bh * 0.22f, MyColor(255, 245, 235, 255));
            for (int i = 0; i < 12; ++i)                                                     // embers thrown off the front
            {
                const float u = std::fmod(t * (0.9f + LdHash(i * 17u + 5u)) + LdHash(i * 29u + 2u), 1.0f);
                const float ex = lead - u * s * 0.07f * LdHash(i * 41u + 9u), ey = mid + (LdHash(i * 53u + 11u) - 0.5f) * bh - u * s * 0.03f;
                const float rr = s * 0.0030f * (1.0f - u) + 0.6f;
                LdDisc(r, ex, ey, rr, rr, MyColor(255, 222, 120, static_cast<uint8_t>(230.0f * (1.0f - u))));
            }
            LdGlow(r, lead, mid, s * 0.06f, MyColor(255, 190, 70, 255), 0.9f);
            LdStar(r, lead, mid, s * 0.040f, t * 1.2f, MyColor(255, 205, 100, 255), 0.75f + 0.25f * std::sin(t * 9.0f));
            for (int k = 0; k < 5; ++k)                                                      // reflection on the panel below
                r.DrawRectangle(Vector2(bx, y1 + s * 0.0035f * static_cast<float>(k + 1)), Vector2(fw, s * 0.0035f), MyColor(255, 190, 50, static_cast<uint8_t>(60 - 11 * k)), true);
        }
        r.DrawRectangle(Vector2(bx, by), Vector2(bw, bh * 0.10f), MyColor(255, 255, 255, 38), true);   // glass over the whole tube
    }
}

namespace LoadingScreen
{
    void Draw(Renderer& r, int width, int height, bool drawImage)
    {
        if (threadManager.threadVars.bLoaderTaskFinished.load()) return;
        if (scene.stSceneType != SceneType::SCENE_GAMETITLE && scene.stSceneType != SceneType::SCENE_GAMEPLAY) return;
        if (width < 64 || height < 64) return;

        // A gap in drawing means this is a new load: restart the clock and the bar.
        using Clock = std::chrono::steady_clock;
        static Clock::time_point start = Clock::now(), last = start;
        static float progress = 0.0f;
        const Clock::time_point now = Clock::now();
        if (std::chrono::duration<float>(now - last).count() > 1.0f) { start = now; progress = 0.0f; }
        last = now;
        const float t = std::chrono::duration<float>(now - start).count();
        // The loader reports no total, so the bar is paced by time and holds at 95% until loading really finishes.
        const float paced = 0.95f * (1.0f - std::exp(-t / 3.0f));
        progress = (paced > progress) ? paced : progress;
        g_ldFade = (t < 1.0f) ? 1.0f - t : 0.0f;

        // loading.png is stretched over the whole window, so positions are fractions of the window and sizes of its short side.
        const float w = static_cast<float>(width), h = static_cast<float>(height), s = (w < h) ? w : h;
        auto X = [w](float f) { return w * f; };
        auto Y = [h](float f) { return h * f; };
        if (drawImage)
            r.DrawTexture(static_cast<int>(BlitObj2DIndexType::IMG_LOADING), Vector2(0.0f, 0.0f), Vector2(w, h), MyColor(255, 255, 255, 255), true);

        LdGlow(r, X(0.50f), Y(0.355f), s * 0.17f, MyColor(255, 36, 30, 255), 0.45f + 0.35f * std::sin(t * 3.1f));
        for (int i = 0; i < 26; ++i)                                             // embers drifting up inside the panel
        {
            const float u = std::fmod(t * (0.08f + 0.10f * LdHash(i * 19u + 1u)) + LdHash(i * 23u + 7u), 1.0f);
            const float ex = X(0.16f + 0.68f * LdHash(i * 37u + 3u) + 0.012f * std::sin(t * 1.7f + static_cast<float>(i))), ey = Y(0.76f - 0.54f * u);
            const float rr = s * (0.0016f + 0.0022f * LdHash(i * 43u + 5u));
            LdDisc(r, ex, ey, rr, rr, MyColor(255, 120, 80, static_cast<uint8_t>(190.0f * std::sin(3.14159265f * u))));
        }
        for (int ring = 0; ring < 2; ++ring)
        {
            const float u = std::fmod(t * 0.8f + 0.5f * static_cast<float>(ring), 1.0f), g = 1.0f + u * 0.35f;
            const MyColor c(255, 40, 40, static_cast<uint8_t>(170.0f * (1.0f - u)));
            const float cx = X(0.50f), cy = Y(0.375f);
            const float ax = cx, ay = cy - h * 0.11f * g, bx = cx - w * 0.10f * g, by = cy + h * 0.055f * g, ex = cx + w * 0.10f * g;
            r.DrawLine(ax, ay, bx, by, c, 3.0f, true); r.DrawLine(bx, by, ex, by, c, 3.0f, true); r.DrawLine(ex, by, ax, ay, c, 3.0f, true);
        }
        // scan line sweeping down the panel, and chasing lamps on both sides
        const float scan = 0.19f + std::fmod(t * 0.22f, 1.0f) * 0.60f;
        for (int k = 0; k < 6; ++k)                                              // the sweep trails a fading wake
            r.DrawRectangle(Vector2(X(0.12f), Y(scan) - s * 0.006f * static_cast<float>(k)), Vector2(w * 0.76f, (k == 0) ? 2.0f : s * 0.006f),
                            MyColor(255, 90, 90, static_cast<uint8_t>((k == 0) ? 120 : 34 - 6 * k)), true);
        for (int i = 0; i < 8; ++i)
        {
            const bool lit = (static_cast<int>(t * 10.0f) % 8) == i;
            const MyColor c = lit ? MyColor(255, 90, 70, 255) : MyColor(110, 24, 24, 255);
            r.DrawRectangle(Vector2(X(0.118f), Y(0.43f + 0.024f * i)), Vector2(w * 0.007f, h * 0.016f), c, true);
            r.DrawRectangle(Vector2(X(0.875f), Y(0.598f - 0.024f * i)), Vector2(w * 0.007f, h * 0.016f), c, true);
        }
        LdBar3D(r, X(0.19f), Y(0.648f), w * 0.62f, h * 0.038f, s, t, progress);
        wchar_t line[32];
        swprintf(line, sizeof(line) / sizeof(line[0]), L"LOADING  %d%%", static_cast<int>(progress * 100.0f));
        MyVectorText::DrawUiText(r, std::wstring(line), X(0.50f), Y(0.715f), s * 0.024f, MyColor(255, 225, 220, 255), true, w * 0.62f);
        LdCornerSparkles(r, w, h, s, t);
        if (g_ldFade > 0.0f) r.DrawRectangle(Vector2(0.0f, 0.0f), Vector2(w, h), MyColor(0, 0, 0, static_cast<uint8_t>(255.0f * g_ldFade)), true);
    }
}
