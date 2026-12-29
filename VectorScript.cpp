// VectorScript.cpp - see VectorScript.h.
#include "VectorScript.h"

#if defined(_WIN32)
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>
#include <d2d1.h>
#include <unordered_map>
#pragma comment(lib, "dwrite.lib")

namespace
{
    constexpr float kEm = 100.0f;                  // the layout size; segments are divided by it
    constexpr int kCurveSteps = 3;                 // straight pieces per curve: enough at HUD sizes

    // Receives the glyph outlines and keeps them as line segments.  Lives on the stack, so reference counting does nothing.
    struct Sink : public IDWriteGeometrySink
    {
        std::vector<float>* out = nullptr;
        float ox = 0.0f, oy = 0.0f, lx = 0.0f, ly = 0.0f, sx = 0.0f, sy = 0.0f;

        void Line(float x, float y)
        {
            out->push_back(lx / kEm); out->push_back(ly / kEm); out->push_back(x / kEm); out->push_back(y / kEm);
            lx = x; ly = y;
        }
        STDMETHOD_(void, SetFillMode)(D2D1_FILL_MODE) override {}
        STDMETHOD_(void, SetSegmentFlags)(D2D1_PATH_SEGMENT) override {}
        STDMETHOD_(void, BeginFigure)(D2D1_POINT_2F p, D2D1_FIGURE_BEGIN) override { sx = lx = ox + p.x; sy = ly = oy + p.y; }
        STDMETHOD_(void, AddLines)(const D2D1_POINT_2F* p, UINT32 n) override { for (UINT32 i = 0; i < n; ++i) Line(ox + p[i].x, oy + p[i].y); }
        STDMETHOD_(void, AddBeziers)(const D2D1_BEZIER_SEGMENT* b, UINT32 n) override
        {
            for (UINT32 i = 0; i < n; ++i)
            {
                const float x0 = lx, y0 = ly;
                for (int k = 1; k <= kCurveSteps; ++k)
                {
                    const float t = static_cast<float>(k) / kCurveSteps, u = 1.0f - t;
                    const float a = u * u * u, c = 3.0f * u * u * t, d = 3.0f * u * t * t, e = t * t * t;
                    Line(a * x0 + c * (ox + b[i].point1.x) + d * (ox + b[i].point2.x) + e * (ox + b[i].point3.x),
                         a * y0 + c * (oy + b[i].point1.y) + d * (oy + b[i].point2.y) + e * (oy + b[i].point3.y));
                }
            }
        }
        STDMETHOD_(void, EndFigure)(D2D1_FIGURE_END end) override { if (end == D2D1_FIGURE_END_CLOSED && (lx != sx || ly != sy)) Line(sx, sy); }
        STDMETHOD(Close)() override { return S_OK; }
        STDMETHOD(QueryInterface)(REFIID, void** p) override { *p = nullptr; return E_NOINTERFACE; }
        STDMETHOD_(ULONG, AddRef)() override { return 1; }
        STDMETHOD_(ULONG, Release)() override { return 1; }
    };

    // DirectWrite hands every shaped run to this: the glyphs are already chosen, ordered and positioned.
    struct Collector : public IDWriteTextRenderer
    {
        Sink sink;
        STDMETHOD(IsPixelSnappingDisabled)(void*, BOOL* v) override { *v = TRUE; return S_OK; }
        STDMETHOD(GetCurrentTransform)(void*, DWRITE_MATRIX* m) override { *m = DWRITE_MATRIX{ 1, 0, 0, 1, 0, 0 }; return S_OK; }
        STDMETHOD(GetPixelsPerDip)(void*, FLOAT* v) override { *v = 1.0f; return S_OK; }
        STDMETHOD(DrawGlyphRun)(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override
        {
            sink.ox = x; sink.oy = y - kEm;                        // the layout's baseline is about one em down: bring it to y = 0
            return run->fontFace->GetGlyphRunOutline(run->fontEmSize, run->glyphIndices, run->glyphAdvances, run->glyphOffsets, run->glyphCount,
                                                     run->isSideways, (run->bidiLevel & 1) != 0, &sink);
        }
        STDMETHOD(DrawUnderline)(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
        STDMETHOD(DrawStrikethrough)(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
        STDMETHOD(DrawInlineObject)(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }
        STDMETHOD(QueryInterface)(REFIID, void** p) override { *p = nullptr; return E_NOINTERFACE; }
        STDMETHOD_(ULONG, AddRef)() override { return 1; }
        STDMETHOD_(ULONG, Release)() override { return 1; }
    };

    bool Build(const std::wstring& text, VectorScript::Shape& shape)
    {
        static IDWriteFactory* factory = nullptr;                   // made once, kept for the life of the program
        static IDWriteTextFormat* format = nullptr;
        if (!factory && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&factory)))) return false;
        if (!format)
        {
            if (FAILED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, kEm, L"", &format))) return false;
            format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 100000.0f, 400.0f, &layout))) return false;
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        // right-to-left text is laid out from the far side of the box: take its left edge off so that every string starts at x = 0
        Collector collect;
        collect.sink.out = &shape.segments;
        const HRESULT hr = layout->Draw(nullptr, &collect, -metrics.left, 0.0f);
        shape.width = metrics.widthIncludingTrailingWhitespace / kEm;
        layout->Release();
        return SUCCEEDED(hr) && !shape.segments.empty();
    }
}

const VectorScript::Shape* VectorScript::Get(const std::wstring& text)
{
    static std::unordered_map<std::wstring, Shape> cache;
    const auto it = cache.find(text);
    if (it != cache.end()) return it->second.segments.empty() ? nullptr : &it->second;
    if (cache.size() >= 3000) cache.clear();                        // clocks and scores make new strings for ever
    Shape shape;
    if (!Build(text, shape)) shape.segments.clear();                // (remembered too, so a failing string is tried once)
    Shape& kept = cache.emplace(text, std::move(shape)).first->second;
    return kept.segments.empty() ? nullptr : &kept;
}

#else

const VectorScript::Shape* VectorScript::Get(const std::wstring&) { return nullptr; }

#endif
