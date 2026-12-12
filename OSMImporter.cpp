// ================================================================================================
//  OSMImporter.cpp  -  OpenStreetMap loader (XML / PBF / gzip) and vector-world builder.  See OSMImporter.h for the overview.
//
//  Layout of this file
//    1. Small helpers          numbers, lengths, colours, hashing, value noise
//    2. OSMDataSet / projection / terrain sampling
//    3. Inflate                RFC 1950 / 1951 / 1952 decoder (no zlib dependency; PBF blobs and .gz files)
//    4. Protobuf reader + PBF  OSMHeader / OSMData blocks, DenseNodes, Ways, Relations
//    5. XML reader             the engine's XMLParser in SAX mode (ParseMemorySAX: streams the buffer in place, no DOM)
//    6. Geometry               ring clean-up, Douglas-Peucker, hole bridging + ear clipping, scan-line fill
//    7. Classification         tag -> ground / line / point classes (GDAL osmconf.ini rules), heights, colours
//    8. WorldBuilder           features -> terrain -> ground paint -> sea -> water -> contours -> trees -> tiled meshes
//                              (walls + roof forms, water, contour ribbons) -> snap grid
//    9. OSMWorld queries       snapping, names
//   10. Animated water         swells, surf, whitecaps (SampleWater / AnimateWaterChunk)
//
//  Dependencies: C++17 standard library + XMLParser (engine core, shared with the Master CPGE project).
//  No exceptions are thrown on bad input: every decoder checks its bounds and reports LastError().
// ================================================================================================
#include "XMLParser.h"                   // engine XML parser (pulls in Includes.h first, as engine headers require)
#include "OSMImporter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace CPGEOsm
{
    namespace
    {
        // ============================================================================================================================
        //  1. SMALL HELPERS
        // ============================================================================================================================
        constexpr double kPi        = 3.14159265358979323846;
        constexpr float  kPiF       = 3.14159265f;
        constexpr size_t kMaxBlob   = 32u * 1024u * 1024u;       // PBF spec: an uncompressed blob never exceeds 32 MiB
        constexpr size_t kMaxHeader = 64u * 1024u;               // PBF spec: a BlobHeader never exceeds 64 KiB

        inline float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
        inline int   Clampi(int v, int lo, int hi)       { return v < lo ? lo : (v > hi ? hi : v); }

        inline uint32_t Rgba(int r, int g, int b, int a = 255)
        {
            return static_cast<uint32_t>(Clampi(r, 0, 255)) | (static_cast<uint32_t>(Clampi(g, 0, 255)) << 8) |
                   (static_cast<uint32_t>(Clampi(b, 0, 255)) << 16) | (static_cast<uint32_t>(Clampi(a, 0, 255)) << 24);
        }
        // Scales the RGB channels of a packed colour (alpha kept).  Used for subtle per-vertex variation, not lighting (the renderer lights).
        inline uint32_t ShadeRgba(uint32_t c, float k)
        {
            return Rgba(static_cast<int>((c & 0xFF) * k), static_cast<int>(((c >> 8) & 0xFF) * k), static_cast<int>(((c >> 16) & 0xFF) * k), static_cast<int>(c >> 24));
        }
        inline uint32_t MixRgba(uint32_t a, uint32_t b, float t)
        {
            auto ch = [&](int s) { return static_cast<int>(((a >> s) & 0xFF) + (static_cast<float>((b >> s) & 0xFF) - static_cast<float>((a >> s) & 0xFF)) * t); };
            return Rgba(ch(0), ch(8), ch(16), ch(24));
        }

        // Integer hash (lowbias32): deterministic scatter and noise without any random-number state.
        inline uint32_t Hash32(uint32_t x)
        {
            x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
            return x;
        }
        inline float Hash01(uint32_t a, uint32_t b, uint32_t seed)
        {
            return static_cast<float>(Hash32(a * 0x9E3779B1u ^ Hash32(b + seed * 0x85EBCA6Bu)) >> 8) * (1.0f / 16777216.0f);
        }
        // Smooth value noise in [-1, 1] on a lattice of `scale` metres; three octaves give mountain ridges and gullies.
        float ValueNoise(float x, float z, float scale, uint32_t seed)
        {
            const float fx = x / scale, fz = z / scale;
            const float ix = std::floor(fx), iz = std::floor(fz);
            float tx = fx - ix, tz = fz - iz;
            tx = tx * tx * (3.0f - 2.0f * tx);  tz = tz * tz * (3.0f - 2.0f * tz);
            const uint32_t x0 = static_cast<uint32_t>(static_cast<int32_t>(ix)), z0 = static_cast<uint32_t>(static_cast<int32_t>(iz));
            const float a = Hash01(x0, z0, seed),     b = Hash01(x0 + 1, z0, seed);
            const float c = Hash01(x0, z0 + 1, seed), d = Hash01(x0 + 1, z0 + 1, seed);
            return ((a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * tz) * 2.0f - 1.0f;
        }
        float Fbm(float x, float z, float scale, uint32_t seed)
        {
            return ValueNoise(x, z, scale, seed) * 0.57f + ValueNoise(x, z, scale * 0.5f, seed + 1) * 0.29f + ValueNoise(x, z, scale * 0.25f, seed + 2) * 0.14f;
        }

        // Locale-independent number parser (strtod depends on the C locale's decimal point).  `used` = characters consumed.
        double ParseNumber(std::string_view s, size_t& used, bool& ok)
        {
            static const double kPow10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
            size_t i = 0;
            const size_t n = s.size();
            while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
            bool neg = false;
            if (i < n && (s[i] == '-' || s[i] == '+')) { neg = s[i] == '-'; ++i; }
            uint64_t mant = 0;
            int  exp10 = 0;
            bool any = false;
            while (i < n && s[i] >= '0' && s[i] <= '9')
            {
                any = true;
                if (mant < 100000000000000000ull) mant = mant * 10 + static_cast<uint64_t>(s[i] - '0'); else ++exp10;
                ++i;
            }
            if (i < n && (s[i] == '.' || s[i] == ','))           // ',' : some mappers write "12,5"
            {
                const size_t dot = i++;
                bool fracDigits = false;
                while (i < n && s[i] >= '0' && s[i] <= '9')
                {
                    fracDigits = true; any = true;
                    if (mant < 100000000000000000ull) { mant = mant * 10 + static_cast<uint64_t>(s[i] - '0'); --exp10; }
                    ++i;
                }
                if (!fracDigits) i = dot;                           // "12." or a list separator: give the character back
            }
            if (any && i < n && (s[i] == 'e' || s[i] == 'E'))
            {
                size_t j = i + 1;
                bool eneg = false;
                if (j < n && (s[j] == '-' || s[j] == '+')) { eneg = s[j] == '-'; ++j; }
                if (j < n && s[j] >= '0' && s[j] <= '9')
                {
                    int e = 0;
                    while (j < n && s[j] >= '0' && s[j] <= '9') { if (e < 400) e = e * 10 + (s[j] - '0'); ++j; }
                    exp10 += eneg ? -e : e;
                    i = j;
                }
            }
            ok = any;
            used = i;
            double v = static_cast<double>(mant);
            if (exp10 < 0)      v = (exp10 >= -22) ? v / kPow10[-exp10] : v * std::pow(10.0, exp10);
            else if (exp10 > 0) v = (exp10 <= 22) ? v * kPow10[exp10] : v * std::pow(10.0, exp10);
            return neg ? -v : v;
        }
        inline double ParseDouble(std::string_view s, double fallback = 0.0)
        {
            size_t used = 0; bool ok = false;
            const double v = ParseNumber(s, used, ok);
            return ok ? v : fallback;
        }
        inline int64_t ParseInt64(std::string_view s)
        {
            size_t i = 0;
            bool neg = false;
            if (i < s.size() && (s[i] == '-' || s[i] == '+')) { neg = s[i] == '-'; ++i; }
            int64_t v = 0;
            for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) v = v * 10 + (s[i] - '0');
            return neg ? -v : v;
        }
        inline bool StartsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
        inline bool IsYes(std::string_view v) { return !v.empty() && v != "no" && v != "false" && v != "0"; }

        // OSM length values: "12", "12.5 m", "12m", "40'", "40 ft", "12'6\"", "0.2 km", "3 mi".  Returns false without a number.
        bool ParseLength(std::string_view s, float& out)
        {
            size_t used = 0; bool ok = false;
            double v = ParseNumber(s, used, ok);
            if (!ok) return false;
            std::string_view rest = s.substr(used);
            while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
            if (StartsWith(rest, "'"))
            {
                double inches = 0.0;
                rest.remove_prefix(1);
                size_t u2 = 0; bool ok2 = false;
                const double in = ParseNumber(rest, u2, ok2);
                if (ok2) inches = in;
                v = v * 0.3048 + inches * 0.0254;
            }
            else if (StartsWith(rest, "ft") || StartsWith(rest, "feet")) v *= 0.3048;
            else if (StartsWith(rest, "km"))                              v *= 1000.0;
            else if (StartsWith(rest, "mi"))                              v *= 1609.344;
            else if (StartsWith(rest, "cm"))                              v *= 0.01;
            out = static_cast<float>(v);
            return std::isfinite(out);
        }

        // building:colour / roof:colour: "#rrggbb", "#rgb" or a common colour name.  Returns false when not understood.
        bool ParseColour(std::string_view s, uint32_t& out)
        {
            auto hex = [](char c) -> int
            {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            if (!s.empty() && s[0] == '#')
            {
                if (s.size() == 7)
                {
                    int v[6];
                    for (int i = 0; i < 6; ++i) { v[i] = hex(s[1 + i]); if (v[i] < 0) return false; }
                    out = Rgba(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5]);
                    return true;
                }
                if (s.size() == 4)
                {
                    int v[3];
                    for (int i = 0; i < 3; ++i) { v[i] = hex(s[1 + i]); if (v[i] < 0) return false; }
                    out = Rgba(v[0] * 17, v[1] * 17, v[2] * 17);
                    return true;
                }
                return false;
            }
            struct Named { const char* name; uint8_t r, g, b; };
            static const Named kNames[] =
            {
                { "white", 236, 236, 232 }, { "black", 40, 40, 40 },     { "grey", 150, 150, 150 },   { "gray", 150, 150, 150 },
                { "silver", 190, 190, 195 }, { "red", 175, 70, 60 },     { "maroon", 120, 40, 40 },   { "brown", 130, 90, 60 },
                { "orange", 210, 130, 60 }, { "yellow", 225, 205, 120 }, { "beige", 220, 205, 175 },  { "tan", 205, 180, 140 },
                { "cream", 238, 228, 200 }, { "green", 90, 140, 90 },    { "olive", 128, 128, 60 },   { "blue", 80, 110, 170 },
                { "navy", 50, 60, 110 },    { "pink", 225, 170, 175 },   { "purple", 120, 80, 140 },  { "lightgrey", 200, 200, 200 },
                { "lightgray", 200, 200, 200 }, { "darkgrey", 95, 95, 95 }, { "darkgray", 95, 95, 95 }, { "sandybrown", 220, 165, 100 },
            };
            for (const Named& n : kNames)
                if (s == n.name) { out = Rgba(n.r, n.g, n.b); return true; }
            return false;
        }

        struct V3 { float x, y, z; };
        inline V3    Sub(const V3& a, const V3& b)   { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
        inline V3    Cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
        inline float Dot(const V3& a, const V3& b)   { return a.x * b.x + a.y * b.y + a.z * b.z; }

        // 2D (x = east, z = north) helpers.  Area2 > 0  <=>  a, b, c turn counter-clockwise seen from above.
        inline float Area2(const Vec2& a, const Vec2& b, const Vec2& c) { return (b.x - a.x) * (c.z - a.z) - (b.z - a.z) * (c.x - a.x); }
        inline bool  SamePos(const Vec2& a, const Vec2& b)              { return a.x == b.x && a.z == b.z; }
        float SignedArea(const Vec2* p, size_t n)
        {
            double a = 0.0;
            for (size_t i = 0, j = n - 1; i < n; j = i++) a += static_cast<double>(p[j].x) * p[i].z - static_cast<double>(p[i].x) * p[j].z;
            return static_cast<float>(a * 0.5);
        }
    }

    // ================================================================================================================================
    //  2. DATA SET / PROJECTION / TERRAIN SAMPLING
    // ================================================================================================================================
    void GeoBounds::Expand(double lat, double lon)
    {
        if (!valid) { minLat = maxLat = lat; minLon = maxLon = lon; valid = true; return; }
        if (lat < minLat) minLat = lat;
        if (lat > maxLat) maxLat = lat;
        if (lon < minLon) minLon = lon;
        if (lon > maxLon) maxLon = lon;
    }

    void OSMDataSet::Clear()
    {
        // swap with empties: clear() keeps the capacity, and the point of Clear / ReleaseData is to give the memory back.
        std::vector<Node>().swap(nodes);          std::vector<Way>().swap(ways);
        std::vector<Relation>().swap(relations);  std::vector<Tag>().swap(tags);
        std::vector<int64_t>().swap(wayRefs);     std::vector<Member>().swap(members);
        m_lookup.clear();                         std::deque<std::string>().swap(m_strings);
        std::vector<std::pair<int64_t, uint32_t>>().swap(m_nodeIndex);
        std::vector<std::pair<int64_t, uint32_t>>().swap(m_wayIndex);
        bounds = GeoBounds();
        headerBounds = false;
        m_nodesSorted = m_waysSorted = true;
    }

    uint32_t OSMDataSet::Intern(std::string_view s)
    {
        const auto it = m_lookup.find(s);
        if (it != m_lookup.end()) return it->second;
        m_strings.emplace_back(s);
        const uint32_t id = static_cast<uint32_t>(m_strings.size() - 1);
        m_lookup.emplace(std::string_view(m_strings.back()), id);     // the view points into the deque element, which never moves
        return id;
    }

    uint32_t OSMDataSet::FindString(std::string_view s) const
    {
        const auto it = m_lookup.find(s);
        return it == m_lookup.end() ? kNoString : it->second;
    }

    const std::string& OSMDataSet::Str(uint32_t id) const
    {
        static const std::string kEmpty;
        return id < m_strings.size() ? m_strings[id] : kEmpty;
    }

    std::string_view OSMDataSet::TagValue(uint32_t tagFirst, uint32_t tagCount, uint32_t key) const
    {
        if (key == kNoString) return {};
        const uint32_t end = tagFirst + tagCount;
        for (uint32_t i = tagFirst; i < end; ++i)
            if (tags[i].key == key) return Str(tags[i].value);
        return {};
    }

    void OSMDataSet::FinalizeIndex()
    {
        // Planet extracts are id-sorted, so normally both checks pass and lookups binary-search the element arrays directly.
        m_nodesSorted = std::is_sorted(nodes.begin(), nodes.end(), [](const Node& a, const Node& b) { return a.id < b.id; });
        m_waysSorted  = std::is_sorted(ways.begin(), ways.end(), [](const Way& a, const Way& b) { return a.id < b.id; });
        m_nodeIndex.clear();
        m_wayIndex.clear();
        if (!m_nodesSorted)
        {
            m_nodeIndex.reserve(nodes.size());
            for (uint32_t i = 0; i < nodes.size(); ++i) m_nodeIndex.emplace_back(nodes[i].id, i);
            std::sort(m_nodeIndex.begin(), m_nodeIndex.end());
        }
        if (!m_waysSorted)
        {
            m_wayIndex.reserve(ways.size());
            for (uint32_t i = 0; i < ways.size(); ++i) m_wayIndex.emplace_back(ways[i].id, i);
            std::sort(m_wayIndex.begin(), m_wayIndex.end());
        }
        if (!bounds.valid)
            for (const Node& n : nodes) bounds.Expand(n.lat, n.lon);
    }

    int32_t OSMDataSet::FindNode(int64_t id) const
    {
        if (m_nodesSorted)
        {
            const auto it = std::lower_bound(nodes.begin(), nodes.end(), id, [](const Node& n, int64_t v) { return n.id < v; });
            return (it != nodes.end() && it->id == id) ? static_cast<int32_t>(it - nodes.begin()) : -1;
        }
        const auto it = std::lower_bound(m_nodeIndex.begin(), m_nodeIndex.end(), std::make_pair(id, 0u));
        return (it != m_nodeIndex.end() && it->first == id) ? static_cast<int32_t>(it->second) : -1;
    }

    int32_t OSMDataSet::FindWay(int64_t id) const
    {
        if (m_waysSorted)
        {
            const auto it = std::lower_bound(ways.begin(), ways.end(), id, [](const Way& w, int64_t v) { return w.id < v; });
            return (it != ways.end() && it->id == id) ? static_cast<int32_t>(it - ways.begin()) : -1;
        }
        const auto it = std::lower_bound(m_wayIndex.begin(), m_wayIndex.end(), std::make_pair(id, 0u));
        return (it != m_wayIndex.end() && it->first == id) ? static_cast<int32_t>(it->second) : -1;
    }

    // WGS84 metres per degree at the origin latitude (series expansion of the ellipsoid; < 1 cm error per km near the origin).
    // GPSTracking.cpp uses the identical formulas so both modules agree to the millimetre.
    void LocalProjection::SetOrigin(double lat, double lon)
    {
        OriginLat = lat;
        OriginLon = lon;
        const double p = lat * kPi / 180.0;
        MetresPerDegLat = 111132.92 - 559.82 * std::cos(2.0 * p) + 1.175 * std::cos(4.0 * p) - 0.0023 * std::cos(6.0 * p);
        MetresPerDegLon = 111412.84 * std::cos(p) - 93.5 * std::cos(3.0 * p) + 0.118 * std::cos(5.0 * p);
        if (MetresPerDegLon < 1.0) MetresPerDegLon = 1.0;                  // poles: keep the inverse finite
    }

    void LocalProjection::ToLocal(double lat, double lon, float& east, float& north) const
    {
        double dLon = lon - OriginLon;
        if (dLon > 180.0) dLon -= 360.0; else if (dLon < -180.0) dLon += 360.0;     // data crossing the antimeridian
        east  = static_cast<float>(dLon * MetresPerDegLon);
        north = static_cast<float>((lat - OriginLat) * MetresPerDegLat);
    }

    void LocalProjection::ToGeo(float east, float north, double& lat, double& lon) const
    {
        lat = OriginLat + north / MetresPerDegLat;
        lon = OriginLon + east / MetresPerDegLon;
    }

    float Terrain::HeightAt(float x, float z) const
    {
        if (cols < 2 || rows < 2) return 0.0f;
        const float fx = Clampf((x - originX) / cell, 0.0f, static_cast<float>(cols - 1) - 1e-4f);
        const float fz = Clampf((z - originZ) / cell, 0.0f, static_cast<float>(rows - 1) - 1e-4f);
        const int   i = static_cast<int>(fx), j = static_cast<int>(fz);
        const float tx = fx - static_cast<float>(i), tz = fz - static_cast<float>(j);
        const float* r0 = &height[static_cast<size_t>(j) * cols + i];
        const float* r1 = r0 + cols;
        const float a = r0[0] + (r0[1] - r0[0]) * tx;
        const float b = r1[0] + (r1[1] - r1[0]) * tx;
        return a + (b - a) * tz;
    }

    GroundClass Terrain::GroundAt(float x, float z) const
    {
        if (cols < 1 || rows < 1) return GroundClass::Default;
        const int i = Clampi(static_cast<int>(std::lround((x - originX) / cell)), 0, cols - 1);
        const int j = Clampi(static_cast<int>(std::lround((z - originZ) / cell)), 0, rows - 1);
        return ground[static_cast<size_t>(j) * cols + i];
    }

    void Terrain::NormalAt(float x, float z, float& nx, float& ny, float& nz) const
    {
        const float d  = cell;
        const float dx = HeightAt(x + d, z) - HeightAt(x - d, z);
        const float dz = HeightAt(x, z + d) - HeightAt(x, z - d);
        // Surface y = h(x, z): normal ~ (-dh/dx, 1, -dh/dz).
        nx = -dx; ny = 2.0f * d; nz = -dz;
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        nx /= len; ny /= len; nz /= len;
    }

    // ================================================================================================================================
    //  3. INFLATE  (raw DEFLATE, zlib and gzip wrappers)
    //     One-level Huffman lookup tables sized to the longest code of each block: decoding a symbol is one table read.
    // ================================================================================================================================
    namespace
    {
        struct BitIn
        {
            const uint8_t* src = nullptr;
            size_t   size = 0, pos = 0;
            uint64_t buf = 0;
            int      count = 0;
            size_t   pad = 0;                         // zero bytes fed past the end of the input (for overrun detection)

            inline void Refill()
            {
                while (count <= 56)
                {
                    uint64_t b = 0;
                    if (pos < size) b = src[pos++]; else ++pad;
                    buf |= b << count;
                    count += 8;
                }
            }
            inline uint32_t Bits(int n)             // n <= 32
            {
                if (count < n) Refill();
                const uint32_t v = static_cast<uint32_t>(buf & ((1ull << n) - 1));
                buf >>= n; count -= n;
                return v;
            }
            // True once a padding bit has actually been consumed, i.e. the stream asked for more bits than the input holds.
            bool Overrun() const { return pad * 8 > static_cast<size_t>(count); }
            // Byte-aligns and returns the read position in the source (used by stored blocks and to find the end of a gzip member).
            size_t AlignedPos()
            {
                buf >>= (count & 7); count -= (count & 7);
                const size_t buffered = static_cast<size_t>(count / 8);
                const size_t real = buffered > pad ? buffered - pad : 0;
                return pos - real;
            }
            void Seek(size_t p) { pos = p; buf = 0; count = 0; pad = 0; }
        };

        struct Huff { std::vector<uint16_t> table; int maxLen = 0; };     // entry = (symbol << 4) | codeLength; 0 = invalid code

        bool BuildHuff(Huff& h, const uint8_t* lens, int n)
        {
            int count[16] = {};
            for (int i = 0; i < n; ++i) ++count[lens[i]];
            count[0] = 0;
            int maxLen = 0;
            for (int l = 1; l < 16; ++l) if (count[l]) maxLen = l;
            h.maxLen = maxLen;
            if (maxLen == 0) { h.table.clear(); return true; }            // an empty distance code is legal (literal-only block)
            int left = 1;
            for (int l = 1; l < 16; ++l) { left <<= 1; left -= count[l]; if (left < 0) return false; }   // over-subscribed
            int next[16] = {};
            int code = 0;
            for (int l = 1; l < 16; ++l) { code = (code + count[l - 1]) << 1; next[l] = code; }
            h.table.assign(static_cast<size_t>(1) << maxLen, 0);
            for (int sym = 0; sym < n; ++sym)
            {
                const int l = lens[sym];
                if (!l) continue;
                int c = next[l]++, rev = 0;
                for (int b = 0; b < l; ++b) { rev = (rev << 1) | (c & 1); c >>= 1; }     // DEFLATE stores codes bit-reversed
                for (int i = rev; i < (1 << maxLen); i += (1 << l)) h.table[static_cast<size_t>(i)] = static_cast<uint16_t>((sym << 4) | l);
            }
            return true;
        }

        inline int DecodeSym(BitIn& in, const Huff& h)
        {
            if (h.maxLen == 0) return -1;
            if (in.count < h.maxLen) in.Refill();
            const uint16_t e = h.table[static_cast<size_t>(in.buf & ((1ull << h.maxLen) - 1))];
            const int l = e & 15;
            if (!l) return -1;
            in.buf >>= l; in.count -= l;
            return e >> 4;
        }

        const uint16_t kLenBase[29]  = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        const uint8_t  kLenExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        const uint16_t kDistBase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
                                         4097, 6145, 8193, 12289, 16385, 24577 };
        const uint8_t  kDistExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

        // Decodes one raw DEFLATE stream starting at in.pos, appending to `out`.  On success `endPos` is the first byte after the stream.
        bool InflateRaw(BitIn& in, std::vector<uint8_t>& out, size_t& endPos, std::string& err)
        {
            // Fixed-code tables (RFC 1951 3.2.6), built once.  A function-local static is initialised thread-safely (C++11), so
            // several importers may inflate in parallel; afterwards the tables are read-only.
            struct FixedTables
            {
                Huff lit, dist;
                FixedTables()
                {
                    uint8_t l[288];
                    for (int i = 0; i < 144; ++i) l[i] = 8;
                    for (int i = 144; i < 256; ++i) l[i] = 9;
                    for (int i = 256; i < 280; ++i) l[i] = 7;
                    for (int i = 280; i < 288; ++i) l[i] = 8;
                    BuildHuff(lit, l, 288);
                    uint8_t d[30];
                    for (int i = 0; i < 30; ++i) d[i] = 5;
                    BuildHuff(dist, d, 30);
                }
            };
            static const FixedTables kFixed;
            const Huff& fixedLit = kFixed.lit;
            const Huff& fixedDist = kFixed.dist;
            Huff dynLit, dynDist, dynLen;
            bool final = false;
            do
            {
                final = in.Bits(1) != 0;
                const uint32_t type = in.Bits(2);
                if (type == 0)                                // stored block: LEN, NLEN, raw bytes
                {
                    const size_t p = in.AlignedPos();
                    if (p + 4 > in.size) { err = "inflate: truncated stored block"; return false; }
                    const uint32_t len  = in.src[p] | (in.src[p + 1] << 8);
                    const uint32_t nlen = in.src[p + 2] | (in.src[p + 3] << 8);
                    if ((len ^ 0xFFFFu) != nlen) { err = "inflate: stored block length check failed"; return false; }
                    if (p + 4 + len > in.size) { err = "inflate: truncated stored block"; return false; }
                    out.insert(out.end(), in.src + p + 4, in.src + p + 4 + len);
                    in.Seek(p + 4 + len);
                    continue;
                }
                const Huff* lit = &fixedLit;
                const Huff* dist = &fixedDist;
                if (type == 2)                                // dynamic Huffman tables
                {
                    static const uint8_t kOrder[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
                    const int hlit = static_cast<int>(in.Bits(5)) + 257, hdist = static_cast<int>(in.Bits(5)) + 1, hclen = static_cast<int>(in.Bits(4)) + 4;
                    if (hlit > 286 || hdist > 30) { err = "inflate: bad table sizes"; return false; }
                    uint8_t cl[19] = {};
                    for (int i = 0; i < hclen; ++i) cl[kOrder[i]] = static_cast<uint8_t>(in.Bits(3));
                    if (!BuildHuff(dynLen, cl, 19)) { err = "inflate: bad code-length code"; return false; }
                    uint8_t lens[286 + 30] = {};
                    int n = 0;
                    while (n < hlit + hdist)
                    {
                        const int sym = DecodeSym(in, dynLen);
                        if (sym < 0) { err = "inflate: bad code length"; return false; }
                        if (sym < 16) { lens[n++] = static_cast<uint8_t>(sym); continue; }
                        int rep = 0; uint8_t val = 0;
                        if (sym == 16) { if (n == 0) { err = "inflate: repeat with no previous length"; return false; } val = lens[n - 1]; rep = 3 + static_cast<int>(in.Bits(2)); }
                        else if (sym == 17) rep = 3 + static_cast<int>(in.Bits(3));
                        else                rep = 11 + static_cast<int>(in.Bits(7));
                        if (n + rep > hlit + hdist) { err = "inflate: code lengths overflow"; return false; }
                        while (rep--) lens[n++] = val;
                    }
                    if (lens[256] == 0) { err = "inflate: no end-of-block code"; return false; }
                    if (!BuildHuff(dynLit, lens, hlit) || !BuildHuff(dynDist, lens + hlit, hdist)) { err = "inflate: bad Huffman table"; return false; }
                    lit = &dynLit;
                    dist = &dynDist;
                }
                else if (type != 1) { err = "inflate: invalid block type"; return false; }

                for (;;)                                      // literal / length / distance loop
                {
                    const int sym = DecodeSym(in, *lit);
                    if (sym < 0) { err = "inflate: bad literal code"; return false; }
                    if (sym < 256) { out.push_back(static_cast<uint8_t>(sym)); continue; }
                    if (sym == 256) break;
                    const int li = sym - 257;
                    if (li >= 29) { err = "inflate: bad length symbol"; return false; }
                    const size_t len = kLenBase[li] + in.Bits(kLenExtra[li]);
                    const int ds = DecodeSym(in, *dist);
                    if (ds < 0 || ds >= 30) { err = "inflate: bad distance symbol"; return false; }
                    const size_t d = kDistBase[ds] + in.Bits(kDistExtra[ds]);
                    if (d > out.size()) { err = "inflate: distance beyond output"; return false; }
                    // Byte-wise copy: the source may overlap the bytes being written (run-length matches).
                    size_t from = out.size() - d;
                    for (size_t k = 0; k < len; ++k) out.push_back(out[from++]);
                }
                if (in.Overrun()) { err = "inflate: unexpected end of data"; return false; }
            } while (!final);
            endPos = in.AlignedPos();
            return true;
        }
    }

    bool OSMImporter::Inflate(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, size_t expectedSize, bool zlibHeader, std::string* error)
    {
        std::string err;
        out.clear();
        if (expectedSize) out.reserve(expectedSize);
        size_t start = 0;
        if (zlibHeader)
        {
            // CMF / FLG: method 8 (deflate), header checksum multiple of 31, no preset dictionary.
            if (srcSize < 2 || (src[0] & 0x0F) != 8 || ((src[0] << 8) | src[1]) % 31 != 0 || (src[1] & 0x20))
            {
                if (error) *error = "inflate: not a zlib stream";
                return false;
            }
            start = 2;
        }
        BitIn in;
        in.src = src; in.size = srcSize; in.pos = start;
        size_t endPos = 0;
        if (!InflateRaw(in, out, endPos, err)) { if (error) *error = err; return false; }
        return true;                                          // the Adler-32 trailer is not verified (PBF blobs carry raw_size instead)
    }

    bool OSMImporter::Gunzip(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, std::string* error)
    {
        out.clear();
        size_t p = 0;
        std::string err;
        while (p + 18 <= srcSize && src[p] == 0x1F && src[p + 1] == 0x8B)    // a .gz file may hold several members back to back
        {
            if (src[p + 2] != 8) { if (error) *error = "gzip: unsupported method"; return false; }
            const uint8_t flg = src[p + 3];
            size_t q = p + 10;
            if (flg & 4)  { if (q + 2 > srcSize) break; q += 2 + (src[q] | (src[q + 1] << 8)); }       // FEXTRA
            if (flg & 8)  { while (q < srcSize && src[q]) ++q; ++q; }                                    // FNAME
            if (flg & 16) { while (q < srcSize && src[q]) ++q; ++q; }                                    // FCOMMENT
            if (flg & 2)  q += 2;                                                                        // FHCRC
            if (q >= srcSize) { if (error) *error = "gzip: truncated header"; return false; }
            BitIn in;
            in.src = src; in.size = srcSize; in.pos = q;
            size_t endPos = 0;
            if (!InflateRaw(in, out, endPos, err)) { if (error) *error = err; return false; }
            p = endPos + 8;                                                                              // CRC32 + ISIZE trailer
        }
        if (out.empty()) { if (error) *error = "gzip: no data"; return false; }
        return true;
    }

    // ================================================================================================================================
    //  4. PROTOBUF READER + PBF
    // ================================================================================================================================
    namespace
    {
        // Minimal protocol-buffer reader over a byte range.  Any malformed input sets ok = false and stops every further read.
        struct Pb
        {
            const uint8_t* p = nullptr;
            const uint8_t* e = nullptr;
            bool ok = true;

            Pb() = default;
            Pb(const uint8_t* data, size_t n) : p(data), e(data + n) {}

            bool AtEnd() const { return !ok || p >= e; }
            uint64_t Varint()
            {
                uint64_t r = 0;
                for (int shift = 0; p < e && shift < 64; shift += 7)
                {
                    const uint8_t b = *p++;
                    r |= static_cast<uint64_t>(b & 0x7F) << shift;
                    if (!(b & 0x80)) return r;
                }
                ok = false;
                return 0;
            }
            int64_t SVarint() { const uint64_t v = Varint(); return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1); }
            bool Next(uint32_t& field, uint32_t& wire)
            {
                if (AtEnd()) return false;
                const uint64_t k = Varint();
                if (!ok) return false;
                field = static_cast<uint32_t>(k >> 3);
                wire  = static_cast<uint32_t>(k & 7);
                return true;
            }
            Pb Sub()
            {
                const uint64_t n = Varint();
                if (!ok || n > static_cast<uint64_t>(e - p)) { ok = false; return Pb(); }
                Pb s(p, static_cast<size_t>(n));
                p += n;
                return s;
            }
            std::string_view Str() { Pb s = Sub(); return std::string_view(reinterpret_cast<const char*>(s.p), static_cast<size_t>(s.e - s.p)); }
            void Skip(uint32_t wire)
            {
                switch (wire)
                {
                    case 0: Varint(); break;
                    case 1: if (e - p < 8) ok = false; else p += 8; break;
                    case 2: Sub(); break;
                    case 5: if (e - p < 4) ok = false; else p += 4; break;
                    default: ok = false; break;
                }
            }
        };

        // Repeated scalar fields: accepts both the packed (wire 2) and the unpacked (wire 0) encodings.
        void ReadU32s(Pb& r, uint32_t wire, std::vector<uint32_t>& v)
        {
            if (wire == 2) { Pb s = r.Sub(); while (!s.AtEnd()) v.push_back(static_cast<uint32_t>(s.Varint())); if (!s.ok) r.ok = false; }
            else if (wire == 0) v.push_back(static_cast<uint32_t>(r.Varint()));
            else r.Skip(wire);
        }
        void ReadS64Delta(Pb& r, uint32_t wire, std::vector<int64_t>& v)
        {
            int64_t acc = v.empty() ? 0 : v.back();
            if (wire == 2) { Pb s = r.Sub(); while (!s.AtEnd()) { acc += s.SVarint(); v.push_back(acc); } if (!s.ok) r.ok = false; }
            else if (wire == 0) { acc += r.SVarint(); v.push_back(acc); }
            else r.Skip(wire);
        }

        // Per-load scratch reused by every PBF block, so decoding allocates only while the buffers grow.
        struct PbfScratch
        {
            std::vector<uint8_t>  blob;
            std::vector<uint32_t> strMap, keys, vals, roles, types;
            std::vector<int64_t>  refs;
            std::vector<std::pair<const uint8_t*, size_t>> groups;
        };

        class PbfReader
        {
        public:
            PbfReader(OSMDataSet& d, PbfScratch& s) : m_d(d), m_s(s) {}

            bool Header(const uint8_t* data, size_t n, std::string& err)
            {
                Pb r(data, n);
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (f == 1 && w == 2)                                       // HeaderBBox, nanodegrees
                    {
                        Pb b = r.Sub();
                        int64_t v[5] = {};
                        uint32_t bf, bw;
                        while (b.Next(bf, bw)) { if (bf >= 1 && bf <= 4 && bw == 0) v[bf] = b.SVarint(); else b.Skip(bw); }
                        if (b.ok)
                        {
                            m_d.bounds = GeoBounds();
                            m_d.bounds.Expand(v[4] * 1e-9, v[1] * 1e-9);         // bottom, left
                            m_d.bounds.Expand(v[3] * 1e-9, v[2] * 1e-9);         // top, right
                            m_d.headerBounds = true;
                        }
                    }
                    else if (f == 4 && w == 2)                                  // required_features
                    {
                        const std::string_view feat = r.Str();
                        if (feat != "OsmSchema-V0.6" && feat != "DenseNodes")
                        {
                            err = "PBF requires an unsupported feature: " + std::string(feat);
                            return false;
                        }
                    }
                    else r.Skip(w);
                }
                if (!r.ok) { err = "PBF: corrupt OSMHeader"; return false; }
                return true;
            }

            bool Block(const uint8_t* data, size_t n, std::string& err)
            {
                Pb r(data, n);
                const uint8_t* st = nullptr; size_t stLen = 0;
                int64_t gran = 100, latOff = 0, lonOff = 0;
                m_s.groups.clear();
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (f == 1 && w == 2)       { Pb s = r.Sub(); st = s.p; stLen = static_cast<size_t>(s.e - s.p); }
                    else if (f == 2 && w == 2)  { Pb s = r.Sub(); m_s.groups.emplace_back(s.p, static_cast<size_t>(s.e - s.p)); }
                    else if (f == 17 && w == 0) gran   = static_cast<int64_t>(r.Varint());
                    else if (f == 19 && w == 0) latOff = static_cast<int64_t>(r.Varint());
                    else if (f == 20 && w == 0) lonOff = static_cast<int64_t>(r.Varint());
                    else r.Skip(w);
                }
                if (!r.ok) { err = "PBF: corrupt PrimitiveBlock"; return false; }
                m_gran = gran; m_latOff = latOff; m_lonOff = lonOff;

                // String table -> global string ids (index 0 is the empty delimiter string by convention).
                m_s.strMap.clear();
                Pb s(st, stLen);
                while (s.Next(f, w)) { if (f == 1 && w == 2) m_s.strMap.push_back(m_d.Intern(s.Str())); else s.Skip(w); }
                if (!s.ok) { err = "PBF: corrupt string table"; return false; }

                for (const auto& g : m_s.groups)
                {
                    Pb gr(g.first, g.second);
                    while (gr.Next(f, w))
                    {
                        if (w != 2) { gr.Skip(w); continue; }
                        Pb sub = gr.Sub();
                        bool good = true;
                        switch (f)
                        {
                            case 1: good = PlainNode(sub); break;
                            case 2: good = Dense(sub);     break;
                            case 3: good = WayMsg(sub);    break;
                            case 4: good = RelMsg(sub);    break;
                            default: break;                                     // changesets: ignored
                        }
                        if (!good) { err = "PBF: corrupt primitive group"; return false; }
                    }
                    if (!gr.ok) { err = "PBF: corrupt primitive group"; return false; }
                }
                return true;
            }

        private:
            uint32_t S(uint64_t i) const { return i < m_s.strMap.size() ? m_s.strMap[static_cast<size_t>(i)] : kNoString; }
            double Lat(int64_t v) const  { return 1e-9 * static_cast<double>(m_latOff + m_gran * v); }
            double Lon(int64_t v) const  { return 1e-9 * static_cast<double>(m_lonOff + m_gran * v); }

            void PushKeyVals(uint32_t& first, uint32_t& count)
            {
                first = static_cast<uint32_t>(m_d.tags.size());
                const size_t n = (std::min)(m_s.keys.size(), m_s.vals.size());
                for (size_t i = 0; i < n; ++i) m_d.tags.push_back({ S(m_s.keys[i]), S(m_s.vals[i]) });
                count = static_cast<uint32_t>(n);
            }

            bool PlainNode(Pb r)
            {
                Node node;
                int64_t lat = 0, lon = 0;
                m_s.keys.clear(); m_s.vals.clear();
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (f == 1 && w == 0)      node.id = r.SVarint();
                    else if (f == 2)           ReadU32s(r, w, m_s.keys);
                    else if (f == 3)           ReadU32s(r, w, m_s.vals);
                    else if (f == 8 && w == 0) lat = r.SVarint();
                    else if (f == 9 && w == 0) lon = r.SVarint();
                    else r.Skip(w);
                }
                if (!r.ok) return false;
                node.lat = Lat(lat); node.lon = Lon(lon);
                PushKeyVals(node.tagFirst, node.tagCount);
                m_d.nodes.push_back(node);
                return true;
            }

            bool Dense(Pb r)
            {
                Pb ids, lats, lons, kv;
                bool hasKv = false;
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (w == 2 && (f == 1 || f == 8 || f == 9 || f == 10))
                    {
                        Pb s = r.Sub();
                        if (f == 1) ids = s; else if (f == 8) lats = s; else if (f == 9) lons = s; else { kv = s; hasKv = true; }
                    }
                    else r.Skip(w);                                             // denseinfo (5): metadata is not needed for rendering
                }
                if (!r.ok) return false;
                int64_t id = 0, lat = 0, lon = 0;
                while (!ids.AtEnd())
                {
                    id += ids.SVarint(); lat += lats.SVarint(); lon += lons.SVarint();
                    Node node;
                    node.id = id; node.lat = Lat(lat); node.lon = Lon(lon);
                    node.tagFirst = static_cast<uint32_t>(m_d.tags.size());
                    if (hasKv)
                        while (!kv.AtEnd())
                        {
                            const uint64_t k = kv.Varint();
                            if (k == 0) break;                                  // 0 ends this node's key / value pairs
                            const uint64_t v = kv.Varint();
                            m_d.tags.push_back({ S(k), S(v) });
                        }
                    node.tagCount = static_cast<uint32_t>(m_d.tags.size()) - node.tagFirst;
                    m_d.nodes.push_back(node);
                }
                return ids.ok && lats.ok && lons.ok && kv.ok;
            }

            bool WayMsg(Pb r)
            {
                Way way;
                m_s.keys.clear(); m_s.vals.clear(); m_s.refs.clear();
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (f == 1 && w == 0) way.id = static_cast<int64_t>(r.Varint());
                    else if (f == 2)      ReadU32s(r, w, m_s.keys);
                    else if (f == 3)      ReadU32s(r, w, m_s.vals);
                    else if (f == 8)      ReadS64Delta(r, w, m_s.refs);
                    else r.Skip(w);
                }
                if (!r.ok) return false;
                PushKeyVals(way.tagFirst, way.tagCount);
                way.refFirst = static_cast<uint32_t>(m_d.wayRefs.size());
                way.refCount = static_cast<uint32_t>(m_s.refs.size());
                m_d.wayRefs.insert(m_d.wayRefs.end(), m_s.refs.begin(), m_s.refs.end());
                m_d.ways.push_back(way);
                return true;
            }

            bool RelMsg(Pb r)
            {
                Relation rel;
                m_s.keys.clear(); m_s.vals.clear(); m_s.refs.clear(); m_s.roles.clear(); m_s.types.clear();
                uint32_t f, w;
                while (r.Next(f, w))
                {
                    if (f == 1 && w == 0) rel.id = static_cast<int64_t>(r.Varint());
                    else if (f == 2)      ReadU32s(r, w, m_s.keys);
                    else if (f == 3)      ReadU32s(r, w, m_s.vals);
                    else if (f == 8)      ReadU32s(r, w, m_s.roles);
                    else if (f == 9)      ReadS64Delta(r, w, m_s.refs);
                    else if (f == 10)     ReadU32s(r, w, m_s.types);
                    else r.Skip(w);
                }
                if (!r.ok) return false;
                PushKeyVals(rel.tagFirst, rel.tagCount);
                rel.memberFirst = static_cast<uint32_t>(m_d.members.size());
                const size_t n = m_s.refs.size();
                for (size_t i = 0; i < n; ++i)
                {
                    Member m;
                    m.ref  = m_s.refs[i];
                    m.role = i < m_s.roles.size() ? S(m_s.roles[i]) : kNoString;
                    m.type = static_cast<MemberType>(i < m_s.types.size() ? (m_s.types[i] <= 2 ? m_s.types[i] : 0) : 0);
                    m_d.members.push_back(m);
                }
                rel.memberCount = static_cast<uint32_t>(n);
                m_d.relations.push_back(rel);
                return true;
            }

            OSMDataSet& m_d;
            PbfScratch& m_s;
            int64_t     m_gran = 100, m_latOff = 0, m_lonOff = 0;
        };
    }

    bool OSMImporter::LoadPbf(const uint8_t* data, size_t size)
    {
        m_data.Clear();
        PbfScratch scratch;
        PbfReader reader(m_data, scratch);
        std::string err;
        size_t pos = 0;
        while (pos < size)
        {
            if (size - pos < 4) return Fail("PBF: truncated blob header length");
            const uint32_t hlen = (static_cast<uint32_t>(data[pos]) << 24) | (static_cast<uint32_t>(data[pos + 1]) << 16) |
                                  (static_cast<uint32_t>(data[pos + 2]) << 8) | data[pos + 3];      // big-endian
            pos += 4;
            if (hlen > kMaxHeader || hlen > size - pos) return Fail("PBF: bad BlobHeader size");
            Pb hb(data + pos, hlen);
            pos += hlen;
            std::string_view type;
            uint64_t dataSize = 0;
            uint32_t f, w;
            while (hb.Next(f, w))
            {
                if (f == 1 && w == 2)      type = hb.Str();
                else if (f == 3 && w == 0) dataSize = hb.Varint();
                else hb.Skip(w);
            }
            if (!hb.ok || dataSize > size - pos || dataSize > kMaxBlob) return Fail("PBF: corrupt BlobHeader");
            const uint8_t* blob = data + pos;
            pos += static_cast<size_t>(dataSize);
            if (type != "OSMHeader" && type != "OSMData") continue;             // unknown blob types are skippable by design

            Pb b(blob, static_cast<size_t>(dataSize));
            const uint8_t* raw = nullptr; size_t rawLen = 0;
            const uint8_t* zd  = nullptr; size_t zLen = 0;
            uint64_t rawSize = 0;
            const char* unsupported = nullptr;
            while (b.Next(f, w))
            {
                if (f == 1 && w == 2)      { Pb s = b.Sub(); raw = s.p; rawLen = static_cast<size_t>(s.e - s.p); }
                else if (f == 2 && w == 0) rawSize = b.Varint();
                else if (f == 3 && w == 2) { Pb s = b.Sub(); zd = s.p; zLen = static_cast<size_t>(s.e - s.p); }
                else if (f == 4) { unsupported = "LZMA"; b.Skip(w); }
                else if (f == 5) { unsupported = "bzip2"; b.Skip(w); }
                else if (f == 6) { unsupported = "LZ4"; b.Skip(w); }
                else if (f == 7) { unsupported = "ZSTD"; b.Skip(w); }
                else b.Skip(w);
            }
            if (!b.ok) return Fail("PBF: corrupt Blob");
            const uint8_t* payload = raw;
            size_t payloadLen = rawLen;
            if (zd)
            {
                if (rawSize > kMaxBlob) return Fail("PBF: blob too large");
                if (!Inflate(zd, zLen, scratch.blob, static_cast<size_t>(rawSize), true, &err)) return Fail("PBF: " + err);
                payload = scratch.blob.data();
                payloadLen = scratch.blob.size();
            }
            else if (!raw)
                return Fail(std::string("PBF: ") + (unsupported ? unsupported : "unknown") + " blob compression is not supported (re-export with zlib)");

            const bool good = (type == "OSMHeader") ? reader.Header(payload, payloadLen, err) : reader.Block(payload, payloadLen, err);
            if (!good) return Fail(err);
        }
        m_data.FinalizeIndex();
        return true;
    }

    // ================================================================================================================================
    //  5. XML READER  (through the engine's XMLParser, SAX mode)
    //     XMLParser streams the buffer in place (ParseMemorySAX: no DOM, no copy of the file) and hands each start / end tag to the
    //     callbacks below, with entities already decoded.  Only what OSM uses is read: <bounds>, <node>, <way>, <relation>, <tag>,
    //     <nd>, <member>.  Elements marked action="delete" (JOSM) or visible="false" are dropped.
    // ================================================================================================================================
    bool OSMImporter::LoadXml(const uint8_t* data, size_t size)
    {
        m_data.Clear();

        enum class Cur { None, NodeE, WayE, RelE };
        Cur  cur = Cur::None;
        bool skip = false;
        bool inDelete = false;                                          // OsmChange (.osc): everything inside <delete> is a removal
        Node node; Way way; Relation rel;
        uint32_t tagMark = 0, refMark = 0, memMark = 0;

        // Ends the open node / way / relation: its tags, refs and members are already in the shared pools, so only the
        // element record is pushed (or, for a dropped element, the pools are rolled back to where it started).
        auto finish = [&]()
        {
            if (cur == Cur::None) return;
            const uint32_t tagCount = static_cast<uint32_t>(m_data.tags.size()) - tagMark;
            if (skip)
            {
                m_data.tags.resize(tagMark);
                m_data.wayRefs.resize(refMark);
                m_data.members.resize(memMark);
            }
            else if (cur == Cur::NodeE) { node.tagFirst = tagMark; node.tagCount = tagCount; m_data.nodes.push_back(node); }
            else if (cur == Cur::WayE)
            {
                way.tagFirst = tagMark; way.tagCount = tagCount;
                way.refFirst = refMark; way.refCount = static_cast<uint32_t>(m_data.wayRefs.size()) - refMark;
                m_data.ways.push_back(way);
            }
            else
            {
                rel.tagFirst = tagMark; rel.tagCount = tagCount;
                rel.memberFirst = memMark; rel.memberCount = static_cast<uint32_t>(m_data.members.size()) - memMark;
                m_data.relations.push_back(rel);
            }
            cur = Cur::None;
            skip = false;
        };

        XMLSAXCallbacks cb;
        cb.onStartElement = [&](const std::string& name, const std::string&, const std::string&, const std::vector<XMLAttribute>& attrs)
        {
            auto attr = [&](const char* key) -> std::string_view
            {
                for (const XMLAttribute& a : attrs) if (a.name == key) return a.value;
                return {};
            };
            auto startElement = [&](Cur kind)
            {
                finish();                                               // a well-formed file never needs this; harmless otherwise
                cur = kind;
                tagMark = static_cast<uint32_t>(m_data.tags.size());
                refMark = static_cast<uint32_t>(m_data.wayRefs.size());
                memMark = static_cast<uint32_t>(m_data.members.size());
                skip = inDelete || attr("action") == "delete" || attr("visible") == "false";
            };

            if (name == "delete") inDelete = true;
            else if (name == "node")
            {
                startElement(Cur::NodeE);
                node = Node();
                node.id  = ParseInt64(attr("id"));
                node.lat = ParseDouble(attr("lat"));
                node.lon = ParseDouble(attr("lon"));
                if (attr("lat").empty()) skip = true;                   // deleted nodes in some exports carry no position
            }
            else if (name == "way")
            {
                startElement(Cur::WayE);
                way = Way();
                way.id = ParseInt64(attr("id"));
            }
            else if (name == "relation")
            {
                startElement(Cur::RelE);
                rel = Relation();
                rel.id = ParseInt64(attr("id"));
            }
            else if (name == "tag")
            {
                if (cur != Cur::None) m_data.tags.push_back({ m_data.Intern(attr("k")), m_data.Intern(attr("v")) });
            }
            else if (name == "nd")
            {
                if (cur == Cur::WayE) m_data.wayRefs.push_back(ParseInt64(attr("ref")));
            }
            else if (name == "member")
            {
                if (cur == Cur::RelE)
                {
                    Member m;
                    const std::string_view t = attr("type");
                    m.type = t == "way" ? MemberType::Way : (t == "relation" ? MemberType::Relation : MemberType::Node);
                    m.ref  = ParseInt64(attr("ref"));
                    m.role = m_data.Intern(attr("role"));
                    m_data.members.push_back(m);
                }
            }
            else if (name == "bounds")
            {
                m_data.bounds = GeoBounds();
                m_data.bounds.Expand(ParseDouble(attr("minlat")), ParseDouble(attr("minlon")));
                m_data.bounds.Expand(ParseDouble(attr("maxlat")), ParseDouble(attr("maxlon")));
                m_data.headerBounds = true;
            }
        };
        // XMLParser fires the end event for both <node .../> and <node>...</node>, so this is the one place elements close.
        cb.onEndElement = [&](const std::string& name, const std::string&, const std::string&)
        {
            if (name == "node" || name == "way" || name == "relation") finish();
            else if (name == "delete") inDelete = false;
        };

        XMLParser parser;
        parser.SetNamespaceProcessing(false);                           // OSM uses no namespaces: skip the prefix bookkeeping
        const XMLParseResult res = parser.ParseMemorySAX(data, size, cb);
        finish();
        if (!res)
            return Fail("OSM XML: " + res.description + " (line " + std::to_string(res.line) + ", column " + std::to_string(res.column) + ")");
        if (m_data.nodes.empty() && m_data.ways.empty()) return Fail("OSM XML: no nodes or ways found");
        m_data.FinalizeIndex();
        return true;
    }

    // ================================================================================================================================
    //  LOADING ENTRY POINTS
    // ================================================================================================================================
    FileFormat OSMImporter::DetectFormat(const uint8_t* data, size_t size)
    {
        if (size >= 2 && data[0] == 0x1F && data[1] == 0x8B) return FileFormat::Gzip;
        // PBF: 4-byte big-endian header length, then field 1 (0x0A) holding "OSMHeader".
        if (size >= 16 && data[0] == 0 && data[1] == 0 && data[4] == 0x0A)
        {
            const std::string_view head(reinterpret_cast<const char*>(data + 4), (std::min)(size - 4, static_cast<size_t>(32)));
            if (head.find("OSMHeader") != std::string_view::npos || head.find("OSMData") != std::string_view::npos) return FileFormat::Pbf;
        }
        const std::string_view head(reinterpret_cast<const char*>(data), (std::min)(size, static_cast<size_t>(4096)));
        if (head.find("<osm") != std::string_view::npos) return FileFormat::Xml;
        return FileFormat::Unknown;
    }

    // LoadFile / LoadFromMemory / AddFile / AddFromMemory: see section 14 (they share one detect-unwrap-dispatch path).

    bool OSMImporter::Import(const std::string& path, const ImportSettings& settings, OSMWorld& out)
    {
        return LoadFile(path) && BuildWorld(settings, out);
    }

    // ================================================================================================================================
    //  6. GEOMETRY
    // ================================================================================================================================
    namespace
    {
        // Douglas-Peucker on an open polyline: marks the points to keep (iterative: very long ways cannot overflow the stack).
        void SimplifyMarks(const Vec2* p, size_t first, size_t last, float tol2, std::vector<uint8_t>& keep, std::vector<std::pair<size_t, size_t>>& stack)
        {
            stack.clear();
            stack.emplace_back(first, last);
            while (!stack.empty())
            {
                const auto seg = stack.back();
                stack.pop_back();
                const size_t a = seg.first, b = seg.second;
                if (b <= a + 1) continue;
                const float dx = p[b].x - p[a].x, dz = p[b].z - p[a].z;
                const float len2 = dx * dx + dz * dz;
                float best = -1.0f;
                size_t bi = a;
                for (size_t i = a + 1; i < b; ++i)
                {
                    float d2;
                    if (len2 < 1e-12f) { const float ex = p[i].x - p[a].x, ez = p[i].z - p[a].z; d2 = ex * ex + ez * ez; }
                    else { const float c = (p[i].x - p[a].x) * dz - (p[i].z - p[a].z) * dx; d2 = c * c / len2; }
                    if (d2 > best) { best = d2; bi = i; }
                }
                if (best > tol2) { keep[bi] = 1; stack.emplace_back(a, bi); stack.emplace_back(bi, b); }
            }
        }

        // Cleans a ring in place: drops the closing duplicate and repeated points, simplifies it, rejects slivers and orients it
        // (counter-clockwise for outer rings, clockwise for holes).  Returns false when nothing usable is left.
        bool PrepareRing(std::vector<Vec2>& r, float tol, bool outer)
        {
            if (r.size() >= 2 && SamePos(r.front(), r.back())) r.pop_back();
            size_t w = 0;
            for (size_t i = 0; i < r.size(); ++i)
                if (w == 0 || !SamePos(r[i], r[w - 1])) r[w++] = r[i];
            r.resize(w);
            if (r.size() >= 2 && SamePos(r.front(), r.back())) r.pop_back();
            if (r.size() < 3) return false;
            if (tol > 0.0f && r.size() > 4)
            {
                // Split the ring at point 0 and the point farthest from it, then simplify both halves.
                size_t far_i = 0;
                float  far_d = -1.0f;
                for (size_t i = 1; i < r.size(); ++i)
                {
                    const float dx = r[i].x - r[0].x, dz = r[i].z - r[0].z, d = dx * dx + dz * dz;
                    if (d > far_d) { far_d = d; far_i = i; }
                }
                std::vector<Vec2> loop(r);
                loop.push_back(r[0]);
                std::vector<uint8_t> keep(loop.size(), 0);
                std::vector<std::pair<size_t, size_t>> stack;
                keep[0] = keep[far_i] = keep[loop.size() - 1] = 1;
                SimplifyMarks(loop.data(), 0, far_i, tol * tol, keep, stack);
                SimplifyMarks(loop.data(), far_i, loop.size() - 1, tol * tol, keep, stack);
                r.clear();
                for (size_t i = 0; i + 1 < loop.size(); ++i) if (keep[i]) r.push_back(loop[i]);
                if (r.size() < 3) return false;
            }
            const float a = SignedArea(r.data(), r.size());
            if (std::fabs(a) < 0.5f) return false;                          // < 0.5 m^2: a mapping error, not a feature
            if ((a > 0.0f) != outer) std::reverse(r.begin(), r.end());
            return true;
        }

        inline bool PointInTri(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c)
        {
            return Area2(a, b, p) >= 0.0f && Area2(b, c, p) >= 0.0f && Area2(c, a, p) >= 0.0f;
        }

        // Proper segment crossing (touching at shared end points does not count).
        bool SegmentsCross(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d)
        {
            if (SamePos(a, c) || SamePos(a, d) || SamePos(b, c) || SamePos(b, d)) return false;
            const float d1 = Area2(c, d, a), d2 = Area2(c, d, b), d3 = Area2(a, b, c), d4 = Area2(a, b, d);
            return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0)) && d1 != 0 && d2 != 0 && d3 != 0 && d4 != 0;
        }

        bool SegmentHitsRing(const Vec2& a, const Vec2& b, const std::vector<Vec2>& ring)
        {
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
                if (SegmentsCross(a, b, ring[j], ring[i])) return true;
            return false;
        }

        // Splices every hole into the outer ring through a "bridge" edge (Eberly's method), giving one simple polygon that ear
        // clipping can triangulate.  Holes are processed right-most first so earlier bridges never block later ones.
        void BridgeHoles(std::vector<Vec2>& poly, std::vector<std::vector<Vec2>> holes)
        {
            std::sort(holes.begin(), holes.end(), [](const std::vector<Vec2>& a, const std::vector<Vec2>& b)
            {
                float ma = -1e30f, mb = -1e30f;
                for (const Vec2& v : a) ma = (std::max)(ma, v.x);
                for (const Vec2& v : b) mb = (std::max)(mb, v.x);
                return ma > mb;
            });
            std::vector<std::pair<float, size_t>> cand;
            for (size_t h = 0; h < holes.size(); ++h)
            {
                const std::vector<Vec2>& hole = holes[h];
                size_t hm = 0;
                for (size_t i = 1; i < hole.size(); ++i) if (hole[i].x > hole[hm].x) hm = i;
                const Vec2 m = hole[hm];
                cand.clear();
                for (size_t j = 0; j < poly.size(); ++j)
                {
                    const float dx = poly[j].x - m.x, dz = poly[j].z - m.z;
                    cand.emplace_back(dx * dx + dz * dz, j);
                }
                std::sort(cand.begin(), cand.end());
                size_t pick = cand.empty() ? 0 : cand[0].second;
                for (const auto& c : cand)                              // nearest outer vertex whose bridge crosses nothing
                {
                    const Vec2 v = poly[c.second];
                    bool clear = !SegmentHitsRing(m, v, poly) && !SegmentHitsRing(m, v, hole);
                    for (size_t o = h + 1; clear && o < holes.size(); ++o) clear = !SegmentHitsRing(m, v, holes[o]);
                    if (clear) { pick = c.second; break; }
                }
                std::vector<Vec2> merged;
                merged.reserve(poly.size() + hole.size() + 2);
                merged.insert(merged.end(), poly.begin(), poly.begin() + static_cast<std::ptrdiff_t>(pick) + 1);
                for (size_t k = 0; k <= hole.size(); ++k) merged.push_back(hole[(hm + k) % hole.size()]);
                merged.push_back(poly[pick]);
                merged.insert(merged.end(), poly.begin() + static_cast<std::ptrdiff_t>(pick) + 1, poly.end());
                poly.swap(merged);
            }
        }

        // Ear clipping of a counter-clockwise simple polygon (bridged holes allowed).  Appends index triples into `poly`.
        // Degenerate input never hangs: after a full pass without an ear the least-bad vertex is cut off.
        void EarClip(const std::vector<Vec2>& poly, std::vector<uint32_t>& tris)
        {
            const int n = static_cast<int>(poly.size());
            if (n < 3) return;
            std::vector<int> prev(static_cast<size_t>(n)), next(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) { prev[static_cast<size_t>(i)] = (i + n - 1) % n; next[static_cast<size_t>(i)] = (i + 1) % n; }
            int remaining = n, cur = 0, stall = 0;
            while (remaining > 3)
            {
                const int a = prev[static_cast<size_t>(cur)], c = next[static_cast<size_t>(cur)];
                const Vec2& pa = poly[static_cast<size_t>(a)];
                const Vec2& pb = poly[static_cast<size_t>(cur)];
                const Vec2& pc = poly[static_cast<size_t>(c)];
                bool ear = Area2(pa, pb, pc) > 1e-7f;
                if (ear)
                    for (int v = next[static_cast<size_t>(c)]; v != a; v = next[static_cast<size_t>(v)])
                    {
                        const Vec2& pv = poly[static_cast<size_t>(v)];
                        if (SamePos(pv, pa) || SamePos(pv, pb) || SamePos(pv, pc)) continue;     // bridge duplicates
                        if (PointInTri(pv, pa, pb, pc)) { ear = false; break; }
                    }
                if (ear || stall > remaining)
                {
                    if (Area2(pa, pb, pc) > 0.0f)
                    {
                        tris.push_back(static_cast<uint32_t>(a));
                        tris.push_back(static_cast<uint32_t>(cur));
                        tris.push_back(static_cast<uint32_t>(c));
                    }
                    next[static_cast<size_t>(a)] = c;
                    prev[static_cast<size_t>(c)] = a;
                    --remaining;
                    cur = c;
                    stall = 0;
                    continue;
                }
                cur = next[static_cast<size_t>(cur)];
                ++stall;
            }
            const int a = prev[static_cast<size_t>(cur)], c = next[static_cast<size_t>(cur)];
            if (Area2(poly[static_cast<size_t>(a)], poly[static_cast<size_t>(cur)], poly[static_cast<size_t>(c)]) > 0.0f)
            {
                tris.push_back(static_cast<uint32_t>(a));
                tris.push_back(static_cast<uint32_t>(cur));
                tris.push_back(static_cast<uint32_t>(c));
            }
        }

        bool PointInRing(const Vec2& p, const Vec2* r, size_t n)
        {
            bool in = false;
            for (size_t i = 0, j = n - 1; i < n; j = i++)
                if (((r[i].z > p.z) != (r[j].z > p.z)) && (p.x < (r[j].x - r[i].x) * (p.z - r[i].z) / (r[j].z - r[i].z) + r[i].x)) in = !in;
            return in;
        }

        // Minimum-area bounding rectangle of a ring: one of its sides is always collinear with a ring edge, so every edge
        // direction is tried (capped at 64 directions for detailed footprints).  `angle` = radians of the LONG side from +x;
        // `len` >= `wid`.  Used for roof spans and for fitting quad roofs over nearly rectangular footprints.
        void OrientedBox(const Vec2* p, size_t n, float& angle, float& len, float& wid, Vec2* centre = nullptr)
        {
            angle = 0.0f; len = wid = 0.0f;
            if (centre) *centre = n ? p[0] : Vec2{};
            if (n < 2) return;
            float bestArea = (std::numeric_limits<float>::max)();
            const size_t stride = n > 64 ? (n + 63) / 64 : 1;
            for (size_t e = 0; e < n; e += stride)
            {
                const Vec2 a = p[e], b = p[(e + 1) % n];
                float ux = b.x - a.x, uz = b.z - a.z;
                const float ul = std::sqrt(ux * ux + uz * uz);
                if (ul < 1e-4f) continue;
                ux /= ul; uz /= ul;
                float s0 = 1e30f, s1 = -1e30f, t0 = 1e30f, t1 = -1e30f;
                for (size_t i = 0; i < n; ++i)
                {
                    const float s = p[i].x * ux + p[i].z * uz, t = -p[i].x * uz + p[i].z * ux;
                    s0 = (std::min)(s0, s); s1 = (std::max)(s1, s); t0 = (std::min)(t0, t); t1 = (std::max)(t1, t);
                }
                const float area = (s1 - s0) * (t1 - t0);
                if (area < bestArea)
                {
                    bestArea = area;
                    if (s1 - s0 >= t1 - t0) { len = s1 - s0; wid = t1 - t0; angle = std::atan2(uz, ux); }
                    else                    { len = t1 - t0; wid = s1 - s0; angle = std::atan2(ux, -uz); }   // long side = perpendicular (-uz, ux)
                    if (centre)
                    {
                        const float sm = (s0 + s1) * 0.5f, tm = (t0 + t1) * 0.5f;           // back from (u, perp) to (x, z)
                        *centre = Vec2{ ux * sm - uz * tm, uz * sm + ux * tm };
                    }
                }
            }
        }

        // Even-odd scan-line fill of a set of rings over the terrain nodes: calls fn(i, j) for every node inside.
        // Cost ~ (edge crossings) log (edge crossings) + filled nodes, whatever the polygon size.
        template <typename Fn>
        void ScanFill(const Terrain& t, const Vec2* pts, const Ring* rings, uint32_t ringCount, std::vector<std::pair<int, float>>& xs, Fn fn)
        {
            xs.clear();
            for (uint32_t r = 0; r < ringCount; ++r)
            {
                const Vec2* p = pts + rings[r].first;
                const uint32_t n = rings[r].count;
                for (uint32_t i = 0, j = n - 1; i < n; j = i++)
                {
                    const Vec2& a = p[j];
                    const Vec2& b = p[i];
                    if (a.z == b.z) continue;
                    const float z0 = (std::min)(a.z, b.z), z1 = (std::max)(a.z, b.z);
                    // Half-open rule [z0, z1): every row crosses the boundary an even number of times.
                    const int j0 = (std::max)(0, static_cast<int>(std::ceil((z0 - t.originZ) / t.cell)));
                    const int j1 = (std::min)(t.rows - 1, static_cast<int>(std::ceil((z1 - t.originZ) / t.cell)) - 1);
                    for (int row = j0; row <= j1; ++row)
                    {
                        const float z = t.originZ + static_cast<float>(row) * t.cell;
                        xs.emplace_back(row, a.x + (z - a.z) * (b.x - a.x) / (b.z - a.z));
                    }
                }
            }
            std::sort(xs.begin(), xs.end());
            for (size_t k = 0; k + 1 < xs.size(); k += 2)
            {
                if (xs[k].first != xs[k + 1].first) { --k; continue; }      // should not happen; resynchronise on the next row
                const int row = xs[k].first;
                const int i0 = (std::max)(0, static_cast<int>(std::ceil((xs[k].second - t.originX) / t.cell)));
                const int i1 = (std::min)(t.cols - 1, static_cast<int>(std::floor((xs[k + 1].second - t.originX) / t.cell)));
                for (int i = i0; i <= i1; ++i) fn(i, row);
            }
        }
    }

    // ================================================================================================================================
    //  7. CLASSIFICATION TABLES
    // ================================================================================================================================
    namespace
    {
        // Paint order: higher priority classes overwrite lower ones on the terrain grid (water always wins).
        int GroundPriority(GroundClass g)
        {
            switch (g)
            {
                case GroundClass::Default:      return 0;
                case GroundClass::Aeroway:      return 5;
                case GroundClass::Residential: case GroundClass::Commercial: case GroundClass::Industrial: case GroundClass::Retail:
                case GroundClass::Military:    case GroundClass::Railway:    case GroundClass::Construction: case GroundClass::Brownfield:
                                                return 10;
                case GroundClass::Farmland: case GroundClass::Orchard: case GroundClass::Vineyard: return 12;
                case GroundClass::Grass: case GroundClass::Heath: case GroundClass::Scrub:          return 14;
                case GroundClass::ForestBroad: case GroundClass::ForestNeedle: case GroundClass::ForestMixed: return 16;
                case GroundClass::Park: case GroundClass::Garden: case GroundClass::Cemetery:       return 18;
                case GroundClass::Sports: case GroundClass::Pitch:                                  return 20;
                case GroundClass::Parking: case GroundClass::Paved:                                 return 22;
                case GroundClass::Beach: case GroundClass::Sand: case GroundClass::Rock: case GroundClass::Scree:
                case GroundClass::Glacier: case GroundClass::Wetland:                               return 24;
                case GroundClass::Runway:                                                           return 26;
                case GroundClass::Water:                                                            return 30;
                case GroundClass::Sea:                                                              return 32;   // set by BuildSea, never by a polygon
                default:                                                                            return 1;
            }
        }

        void DefaultPalette(OSMWorld& w)
        {
            uint32_t* g = w.groundRgba;
            auto G = [&](GroundClass c, uint32_t v) { g[static_cast<int>(c)] = v; };
            G(GroundClass::Default, Rgba(176, 186, 150));      G(GroundClass::Grass, Rgba(150, 190, 110));
            G(GroundClass::Park, Rgba(132, 186, 112));         G(GroundClass::Garden, Rgba(140, 192, 120));
            G(GroundClass::ForestBroad, Rgba(78, 132, 70));    G(GroundClass::ForestNeedle, Rgba(58, 108, 66));
            G(GroundClass::ForestMixed, Rgba(68, 120, 68));    G(GroundClass::Scrub, Rgba(140, 160, 100));
            G(GroundClass::Heath, Rgba(170, 168, 120));        G(GroundClass::Farmland, Rgba(206, 196, 140));
            G(GroundClass::Orchard, Rgba(160, 196, 120));      G(GroundClass::Vineyard, Rgba(176, 190, 120));
            G(GroundClass::Residential, Rgba(200, 196, 188));  G(GroundClass::Commercial, Rgba(206, 192, 190));
            G(GroundClass::Industrial, Rgba(196, 186, 200));   G(GroundClass::Retail, Rgba(212, 190, 186));
            G(GroundClass::Railway, Rgba(182, 176, 170));      G(GroundClass::Cemetery, Rgba(160, 186, 150));
            G(GroundClass::Military, Rgba(186, 170, 160));     G(GroundClass::Construction, Rgba(196, 184, 150));
            G(GroundClass::Brownfield, Rgba(180, 170, 140));   G(GroundClass::Parking, Rgba(170, 170, 172));
            G(GroundClass::Paved, Rgba(186, 184, 180));        G(GroundClass::Pitch, Rgba(110, 176, 120));
            G(GroundClass::Sports, Rgba(150, 196, 160));       G(GroundClass::Water, Rgba(80, 136, 200));
            G(GroundClass::Wetland, Rgba(120, 160, 150));      G(GroundClass::Beach, Rgba(236, 222, 170));
            G(GroundClass::Sand, Rgba(226, 210, 160));         G(GroundClass::Rock, Rgba(150, 142, 134));
            G(GroundClass::Scree, Rgba(170, 164, 156));        G(GroundClass::Glacier, Rgba(226, 238, 246));
            G(GroundClass::Aeroway, Rgba(196, 200, 186));      G(GroundClass::Runway, Rgba(120, 120, 124));
            G(GroundClass::Sea, Rgba(196, 182, 136));          // seabed base (sand); TerrainColour darkens it with depth

            uint32_t* l = w.lineRgba;
            auto L = [&](LineClass c, uint32_t v) { l[static_cast<int>(c)] = v; };
            L(LineClass::Motorway, Rgba(226, 122, 82));   L(LineClass::Trunk, Rgba(236, 150, 90));     L(LineClass::Primary, Rgba(244, 190, 110));
            L(LineClass::Secondary, Rgba(246, 220, 130)); L(LineClass::Tertiary, Rgba(250, 246, 200)); L(LineClass::Residential, Rgba(238, 238, 238));
            L(LineClass::Service, Rgba(226, 226, 226));   L(LineClass::Track, Rgba(170, 140, 90));     L(LineClass::Path, Rgba(200, 170, 140));
            L(LineClass::Cycleway, Rgba(120, 140, 230));  L(LineClass::Footway, Rgba(230, 180, 170));  L(LineClass::Steps, Rgba(210, 150, 140));
            L(LineClass::Pedestrian, Rgba(220, 220, 230));L(LineClass::Rail, Rgba(96, 92, 90));        L(LineClass::LightRail, Rgba(110, 104, 110));
            L(LineClass::Tram, Rgba(120, 110, 120));      L(LineClass::Subway, Rgba(120, 120, 140));   L(LineClass::River, Rgba(80, 136, 200));
            L(LineClass::Stream, Rgba(96, 150, 210));     L(LineClass::Canal, Rgba(84, 140, 204));     L(LineClass::Drain, Rgba(110, 160, 214));
            L(LineClass::Runway, Rgba(110, 110, 116));    L(LineClass::Taxiway, Rgba(140, 140, 146));  L(LineClass::Wall, Rgba(170, 160, 150));
            L(LineClass::Fence, Rgba(140, 130, 120));     L(LineClass::Hedge, Rgba(80, 130, 70));      L(LineClass::CityWall, Rgba(176, 160, 140));
            L(LineClass::RetainingWall, Rgba(160, 156, 150)); L(LineClass::Coastline, Rgba(60, 110, 180)); L(LineClass::Boundary, Rgba(170, 110, 170));
            L(LineClass::Contour, Rgba(170, 140, 110));   L(LineClass::Ridge, Rgba(130, 110, 100));    L(LineClass::Cliff, Rgba(110, 100, 96));
            L(LineClass::PowerLine, Rgba(130, 130, 130)); L(LineClass::TreeRow, Rgba(70, 120, 64));    L(LineClass::AreaOutline, Rgba(120, 120, 120));
            L(LineClass::BuildingOutline, Rgba(150, 136, 126));
            L(LineClass::DepthContour, Rgba(120, 176, 226));                 // isobaths: light blue over the sea
            L(LineClass::GpsTrack, Rgba(232, 48, 120));                      // imported GPS traces: magenta, readable on every ground colour
        }

        float DefaultLineWidth(LineClass c)
        {
            switch (c)
            {
                case LineClass::Motorway: return 22.0f;   case LineClass::Trunk: return 18.0f;     case LineClass::Primary: return 14.0f;
                case LineClass::Secondary: return 11.0f;  case LineClass::Tertiary: return 9.0f;   case LineClass::Residential: return 7.0f;
                case LineClass::Service: return 4.5f;     case LineClass::Track: return 3.0f;      case LineClass::Path: return 1.5f;
                case LineClass::Cycleway: return 2.0f;    case LineClass::Footway: return 2.0f;    case LineClass::Steps: return 2.0f;
                case LineClass::Pedestrian: return 5.0f;  case LineClass::Rail: return 3.5f;       case LineClass::LightRail: return 3.0f;
                case LineClass::Tram: return 2.5f;        case LineClass::Subway: return 3.0f;     case LineClass::River: return 14.0f;
                case LineClass::Stream: return 3.0f;      case LineClass::Canal: return 10.0f;     case LineClass::Drain: return 1.5f;
                case LineClass::Runway: return 45.0f;     case LineClass::Taxiway: return 18.0f;   case LineClass::Wall: return 0.4f;
                case LineClass::Fence: return 0.12f;      case LineClass::Hedge: return 1.0f;      case LineClass::CityWall: return 3.0f;
                case LineClass::RetainingWall: return 0.6f;
                default: return 0.0f;                                       // map-only lines (coastline, boundaries, contours ...)
            }
        }

        bool IsRoad(LineClass c)    { return c <= LineClass::Pedestrian; }
        bool IsRail(LineClass c)    { return c >= LineClass::Rail && c <= LineClass::Subway; }
        bool IsWater(LineClass c)   { return c >= LineClass::River && c <= LineClass::Drain; }
        bool IsAirway(LineClass c)  { return c == LineClass::Runway || c == LineClass::Taxiway; }
        bool IsBarrier(LineClass c) { return c >= LineClass::Wall && c <= LineClass::RetainingWall; }

        float BarrierHeight(LineClass c)
        {
            switch (c)
            {
                case LineClass::Wall: return 2.0f;      case LineClass::Fence: return 1.4f;  case LineClass::Hedge: return 1.6f;
                case LineClass::CityWall: return 6.0f;  case LineClass::RetainingWall: return 1.2f;
                default: return 1.0f;
            }
        }

        // GDAL osmconf.ini z_order: the highway rank, +10 bridge, -10 tunnel, +5 railway, +10 per layer.
        int ZOrder(LineClass c, bool bridge, bool tunnel, int layer)
        {
            int z = 0;
            switch (c)
            {
                case LineClass::Motorway: z = 9; break;   case LineClass::Trunk: z = 8; break;     case LineClass::Primary: z = 7; break;
                case LineClass::Secondary: z = 6; break;  case LineClass::Tertiary: z = 4; break;  case LineClass::Residential: z = 3; break;
                case LineClass::GpsTrack: z = 40; break;                      // recorded traces draw over everything else
                default: break;
            }
            if (IsRail(c)) z += 5;
            if (bridge) z += 10;
            if (tunnel) z -= 10;
            return z + 10 * layer;
        }

        // ---- roofs ---------------------------------------------------------------------------------------------------------------
        // OSM roof:shape values (Simple 3D Buildings).  Unknown non-flat values get the generic InsetHipped form.
        RoofShape RoofFromTag(std::string_view s)
        {
            if (s == "flat")                                         return RoofShape::Flat;
            if (s == "gabled" || s == "double_saltbox")              return RoofShape::Gabled;
            if (s == "hipped" || s == "side_hipped")                 return RoofShape::Hipped;
            if (s == "half-hipped" || s == "half_hipped")            return RoofShape::HalfHipped;
            if (s == "pyramidal")                                    return RoofShape::Pyramidal;
            if (s == "skillion" || s == "lean_to" || s == "shed")    return RoofShape::Skillion;
            if (s == "gambrel")                                      return RoofShape::Gambrel;
            if (s == "mansard")                                      return RoofShape::Mansard;
            if (s == "saltbox")                                      return RoofShape::Saltbox;
            if (s == "round" || s == "barrel" || s == "arched")      return RoofShape::Round;
            if (s == "dome")                                         return RoofShape::Dome;
            if (s == "onion")                                        return RoofShape::Onion;
            if (s == "cone" || s == "conical" || s == "spire")       return RoofShape::Cone;
            return RoofShape::InsetHipped;                           // "many", "crosspitched", typos ...
        }

        // Typical roof of an untagged small building (only used when ImportSettings::inferRoofs is on).  `r` in [0, 1) varies
        // houses between gabled and hipped deterministically.
        RoofShape InferRoof(std::string_view type, float r)
        {
            if (type == "house" || type == "detached" || type == "semidetached_house" || type == "terrace" || type == "bungalow" ||
                type == "farm" || type == "cabin" || type == "residential" || type == "yes" || type == "static_caravan")
                return r < 0.62f ? RoofShape::Gabled : (r < 0.92f ? RoofShape::Hipped : RoofShape::HalfHipped);
            if (type == "barn" || type == "stable" || type == "farm_auxiliary")  return RoofShape::Gambrel;
            if (type == "church" || type == "chapel")                            return RoofShape::Gabled;
            if (type == "shed" || type == "carport")                             return RoofShape::Skillion;
            if (type == "garage" || type == "hut")                               return r < 0.5f ? RoofShape::Gabled : RoofShape::Skillion;
            if (type == "kiosk" || type == "gazebo" || type == "pavilion")       return RoofShape::Pyramidal;
            return RoofShape::Flat;
        }

        // roof:direction: degrees (0 = north, clockwise) or a compass point.  Returns -1 when missing or not understood.
        float ParseDirection(std::string_view s)
        {
            if (s.empty()) return -1.0f;
            static const char* const kPoints[16] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
            for (int i = 0; i < 16; ++i)
                if (s == kPoints[i]) return static_cast<float>(i) * 22.5f;
            size_t used = 0; bool ok = false;
            const double v = ParseNumber(s, used, ok);
            if (!ok) return -1.0f;
            float d = static_cast<float>(std::fmod(v, 360.0));
            return d < 0.0f ? d + 360.0f : d;
        }

        // roof:material -> a representative covering colour.
        bool RoofMaterialRgba(std::string_view m, uint32_t& out)
        {
            if (m.empty()) return false;
            if (m == "roof_tiles" || m == "tile" || m == "tiles" || m == "clay")      { out = Rgba(170, 86, 62);  return true; }   // terracotta
            if (m == "slate")                                                         { out = Rgba(78, 84, 96);   return true; }
            if (m == "metal" || m == "metal_sheet" || m == "tin" || m == "zinc")      { out = Rgba(150, 156, 162); return true; }
            if (m == "copper")                                                        { out = Rgba(98, 160, 140); return true; }   // patina
            if (m == "thatch" || m == "reed")                                         { out = Rgba(166, 138, 86); return true; }
            if (m == "concrete" || m == "cement")                                     { out = Rgba(170, 168, 164); return true; }
            if (m == "glass")                                                         { out = Rgba(150, 192, 212); return true; }
            if (m == "asphalt" || m == "tar_paper" || m == "bitumen" || m == "asphalt_shingle") { out = Rgba(72, 72, 76); return true; }
            if (m == "gravel")                                                        { out = Rgba(152, 148, 140); return true; }
            if (m == "wood" || m == "shingle" || m == "wood_shingle")                 { out = Rgba(128, 98, 70);  return true; }
            if (m == "stone")                                                         { out = Rgba(140, 134, 126); return true; }
            if (m == "grass" || m == "plants")                                        { out = Rgba(108, 150, 82); return true; }
            if (m == "eternit" || m == "fibre_cement")                                { out = Rgba(160, 160, 156); return true; }
            if (m == "plastic" || m == "pvc")                                         { out = Rgba(210, 210, 206); return true; }
            if (m == "gold")                                                          { out = Rgba(212, 176, 80); return true; }
            return false;
        }

        // Covering when nothing is tagged: tiles / slate on pitched roofs, patina on domes, gravel / membrane on flat roofs.
        uint32_t DefaultRoofRgba(RoofShape s, float r)
        {
            switch (s)
            {
                case RoofShape::Flat:      return r < 0.5f ? Rgba(150, 148, 146) : Rgba(124, 122, 120);
                case RoofShape::Dome:      return r < 0.5f ? Rgba(110, 156, 140) : Rgba(156, 160, 166);
                case RoofShape::Onion:     return r < 0.6f ? Rgba(96, 150, 128) : Rgba(204, 168, 82);
                case RoofShape::Cone:      return r < 0.5f ? Rgba(84, 90, 104) : Rgba(110, 150, 136);
                case RoofShape::Round:     return Rgba(150, 156, 162);                     // metal barrel vault
                case RoofShape::Gambrel:   return r < 0.5f ? Rgba(150, 64, 52) : Rgba(110, 112, 116);
                default:
                    if (r < 0.40f) return Rgba(170, 86, 62);                               // terracotta tiles
                    if (r < 0.62f) return Rgba(128, 74, 58);                               // brown tiles
                    if (r < 0.84f) return Rgba(82, 88, 100);                               // slate
                    return Rgba(118, 118, 120);                                            // grey concrete tiles
            }
        }
    }

    // ================================================================================================================================
    //  8. WORLD BUILDER
    // ================================================================================================================================
    namespace
    {
        // Interned ids of every key the classifier reads (kNoString when the file never uses the key: lookups then cost nothing).
        struct Keys
        {
            uint32_t building, buildingPart, highway, railway, waterway, natural, landuse, leisure, amenity, area, height, levels,
                     minHeight, minLevel, roofShape, roofHeight, roofLevels, buildingColour, roofColour, name, layer, bridge, tunnel,
                     width, lanes, ele, barrier, aeroway, power, manMade, type, boundary, adminLevel, place, leafType, water,
                     tourism, sport, contour, shop, historic, military, publicTransport, craft, office, geological, areaHighway, service,
                     roofMaterial, roofOrientation, roofDirection, roofAngle, depth, seamarkType, soundingDepth, gpsTrace;
        };

        // Accumulates triangles into per-tile, per-layer chunks.
        class ChunkSet
        {
        public:
            ChunkSet(std::vector<MeshChunk>& out, float tile) : m_out(out), m_tile(tile > 1.0f ? tile : 1.0f) {}

            MeshChunk& Get(MeshLayer layer, float x, float z)
            {
                const int tx = static_cast<int>(std::floor(x / m_tile)), tz = static_cast<int>(std::floor(z / m_tile));
                const uint64_t key = (static_cast<uint64_t>(layer) << 48) | (static_cast<uint64_t>(static_cast<uint32_t>(tx + 0x800000) & 0xFFFFFFu) << 24) |
                                     (static_cast<uint32_t>(tz + 0x800000) & 0xFFFFFFu);
                const auto it = m_map.find(key);
                if (it != m_map.end()) return m_out[it->second];
                m_map.emplace(key, m_out.size());
                m_out.emplace_back();
                MeshChunk& c = m_out.back();
                c.layer = layer; c.tileX = tx; c.tileZ = tz;
                return c;
            }

            // One flat-shaded triangle; the winding is flipped if needed so cross(b - a, c - a) agrees with `hint`.
            static void Tri(MeshChunk& ch, V3 a, V3 b, V3 c, const V3& hint, uint32_t rgba)
            {
                V3 n = Cross(Sub(b, a), Sub(c, a));
                const float len = std::sqrt(Dot(n, n));
                if (len < 1e-9f) return;
                if (Dot(n, hint) < 0.0f) { std::swap(b, c); n = { -n.x, -n.y, -n.z }; }
                n = { n.x / len, n.y / len, n.z / len };
                const uint32_t base = static_cast<uint32_t>(ch.verts.size());
                ch.verts.push_back({ a.x, a.y, a.z, n.x, n.y, n.z, rgba });
                ch.verts.push_back({ b.x, b.y, b.z, n.x, n.y, n.z, rgba });
                ch.verts.push_back({ c.x, c.y, c.z, n.x, n.y, n.z, rgba });
                ch.indices.push_back(base); ch.indices.push_back(base + 1); ch.indices.push_back(base + 2);
            }
            // One flat quad a-b-c-d (in order round its edge) as two triangles (0,1,2)(0,2,3): OSMRenderBridge merges that pattern back
            // into a single 4-sided face, halving the face count in the vector renderer.
            static void Quad(MeshChunk& ch, V3 a, V3 b, V3 c, V3 d, const V3& hint, uint32_t rgba)
            {
                V3 n = Cross(Sub(c, a), Sub(d, b));                       // diagonals: robust for slightly non-planar quads
                const float len = std::sqrt(Dot(n, n));
                if (len < 1e-9f) return;
                if (Dot(n, hint) < 0.0f) { std::swap(b, d); n = { -n.x, -n.y, -n.z }; }
                n = { n.x / len, n.y / len, n.z / len };
                const uint32_t base = static_cast<uint32_t>(ch.verts.size());
                ch.verts.push_back({ a.x, a.y, a.z, n.x, n.y, n.z, rgba });
                ch.verts.push_back({ b.x, b.y, b.z, n.x, n.y, n.z, rgba });
                ch.verts.push_back({ c.x, c.y, c.z, n.x, n.y, n.z, rgba });
                ch.verts.push_back({ d.x, d.y, d.z, n.x, n.y, n.z, rgba });
                const uint32_t idx[6] = { base, base + 1, base + 2, base, base + 2, base + 3 };
                ch.indices.insert(ch.indices.end(), idx, idx + 6);
            }

        private:
            std::vector<MeshChunk>&                m_out;
            float                                  m_tile;
            std::unordered_map<uint64_t, size_t>   m_map;
        };

        // An elevation constraint for the terrain (contour point, spot height, saddle, summit).
        struct EleSample { float x, z, ele; };
        // A summit that raises a mountain / hill shape around itself.
        struct Summit    { float x, z, ele; bool hill; };

        // A building waiting for the terrain (base height) before its geometry can be emitted.
        struct PendingBuilding { std::vector<std::vector<Vec2>> rings; std::vector<uint8_t> outer; Building b; };

        // Raster integration (section 16 at the end of this file: it needs CrsDef / GeoRaster, defined after this class).
        bool ApplyDemToTerrain(OSMWorld& w, const std::vector<GeoRaster>& rasters, float& lowest);
        void CompositeImagery(OSMWorld& w, const ImportSettings& s, const std::vector<GeoRaster>& rasters);
        void BakeProceduralTexture(OSMWorld& w, const ImportSettings& s, bool overlayOnly);

        class WorldBuilder
        {
        public:
            WorldBuilder(const OSMDataSet& d, const ImportSettings& s, OSMWorld& w, std::string& err) : m_d(d), m_s(s), m_w(w), m_err(err) {}
            // Rasters found in the imported files (imagery -> map texture + terrain colours, DEM -> terrain heights).
            void SetRasters(const std::vector<GeoRaster>* r) { m_rasters = r; }

            bool Run()
            {
                m_w.Clear();
                DefaultPalette(m_w);
                if (m_d.nodes.empty()) { m_err = "no data loaded"; return false; }
                InitKeys();
                // Origin: requested, or the centre of the data.
                GeoBounds gb = m_d.bounds;
                if (!gb.valid) for (const Node& n : m_d.nodes) gb.Expand(n.lat, n.lon);
                m_w.geoBounds = gb;
                if (m_s.useOrigin) m_w.projection.SetOrigin(m_s.originLat, m_s.originLon);
                else               m_w.projection.SetOrigin((gb.minLat + gb.maxLat) * 0.5, (gb.minLon + gb.maxLon) * 0.5);

                // Every node projected once; ways and relations then index this array.
                m_xy.resize(m_d.nodes.size());
                for (size_t i = 0; i < m_d.nodes.size(); ++i) m_w.projection.ToLocal(m_d.nodes[i].lat, m_d.nodes[i].lon, m_xy[i].x, m_xy[i].z);

                if (!Progress(0.05f, "classify")) return false;
                CollectBuildingOutlines();
                ClassifyNodes();
                ClassifyWays();
                if (!Progress(0.25f, "relations")) return false;
                ClassifyMultipolygons();
                ComputeExtent();
                if (!Progress(0.35f, "terrain")) return false;
                BuildTerrain();
                if (!Progress(0.55f, "ground")) return false;
                PaintGround();
                if (m_s.buildSea) BuildSea();                               // after PaintGround: the sea overrides land-use paint
                ComputeWater();                                             // lake / sea surfaces, shore distances (unscaled heights)
                FinishTerrain();
                ColourTerrain();
                if (m_s.useImagery && m_rasters && !m_rasters->empty()) CompositeImagery(m_w, m_s, *m_rasters);      // imagery -> texture + node colours
                if (m_s.buildContours)
                {
                    if (!Progress(0.6f, "contours")) return false;
                    BuildContours();                                        // traced from the final (scaled) height field
                }
                if (!Progress(0.65f, "trees")) return false;
                ScatterTrees();
                for (PendingBuilding& pb : m_pending) PlaceBuilding(pb);
                // Procedural map texture (ground + roads + footprints) when there is no imagery; optionally drawn over imagery too.
                if (m_s.bakeTexture && (m_w.texture.Empty() || m_s.overlayVectorsOnImagery)) BakeProceduralTexture(m_w, m_s, !m_w.texture.Empty());
                if (m_s.buildMeshes)
                {
                    if (!Progress(0.75f, "meshes")) return false;
                    BuildMeshes();
                }
                if (!Progress(0.95f, "index")) return false;
                BuildSnapIndex();
                Progress(1.0f, "done");
                return true;
            }

        private:
            // ---- plumbing -------------------------------------------------------------------------------------------------------
            bool Progress(float f, const char* stage)
            {
                if (m_s.progress && !m_s.progress(f, stage)) { m_err = "import cancelled"; return false; }
                return true;
            }

            void InitKeys()
            {
                auto K = [&](const char* s) { return m_d.FindString(s); };
                m_k.building = K("building"); m_k.buildingPart = K("building:part"); m_k.highway = K("highway"); m_k.railway = K("railway");
                m_k.waterway = K("waterway"); m_k.natural = K("natural"); m_k.landuse = K("landuse"); m_k.leisure = K("leisure");
                m_k.amenity = K("amenity"); m_k.area = K("area"); m_k.height = K("height"); m_k.levels = K("building:levels");
                m_k.minHeight = K("min_height"); m_k.minLevel = K("building:min_level"); m_k.roofShape = K("roof:shape");
                m_k.roofHeight = K("roof:height"); m_k.roofLevels = K("roof:levels"); m_k.buildingColour = K("building:colour");
                m_k.roofColour = K("roof:colour"); m_k.name = K("name"); m_k.layer = K("layer"); m_k.bridge = K("bridge");
                m_k.tunnel = K("tunnel"); m_k.width = K("width"); m_k.lanes = K("lanes"); m_k.ele = K("ele"); m_k.barrier = K("barrier");
                m_k.aeroway = K("aeroway"); m_k.power = K("power"); m_k.manMade = K("man_made"); m_k.type = K("type");
                m_k.boundary = K("boundary"); m_k.adminLevel = K("admin_level"); m_k.place = K("place"); m_k.leafType = K("leaf_type");
                m_k.water = K("water"); m_k.tourism = K("tourism"); m_k.sport = K("sport"); m_k.contour = K("contour"); m_k.shop = K("shop");
                m_k.historic = K("historic"); m_k.military = K("military"); m_k.publicTransport = K("public_transport"); m_k.craft = K("craft");
                m_k.office = K("office"); m_k.geological = K("geological"); m_k.areaHighway = K("area:highway"); m_k.service = K("service");
                m_k.roofMaterial = K("roof:material"); m_k.roofOrientation = K("roof:orientation"); m_k.roofDirection = K("roof:direction");
                m_k.roofAngle = K("roof:angle"); m_k.depth = K("depth"); m_k.seamarkType = K("seamark:type");
                m_k.soundingDepth = K("seamark:sounding"); m_k.gpsTrace = K("gps_trace");
            }

            struct Tags
            {
                const OSMDataSet* d; uint32_t first, count;
                std::string_view operator()(uint32_t key) const { return d->TagValue(first, count, key); }
            };

            uint32_t NameId(const Tags& t)
            {
                const std::string_view n = t(m_k.name);
                if (n.empty()) return kNoString;
                const uint32_t sid = m_d.FindString(n);
                const auto it = m_nameMap.find(sid);
                if (it != m_nameMap.end()) return it->second;
                const uint32_t id = static_cast<uint32_t>(m_w.names.size());
                m_w.names.emplace_back(n);
                m_nameMap.emplace(sid, id);
                return id;
            }

            // ---- classification -------------------------------------------------------------------------------------------------
            // osmconf.ini [general] closed_ways_are_polygons, plus the area-only waterway values GDAL leaves to users.
            bool IsAreaWay(const Tags& t) const
            {
                const std::string_view area = t(m_k.area);
                if (area == "no") return false;
                if (area == "yes") return true;
                if (!t(m_k.building).empty() || !t(m_k.buildingPart).empty()) return true;
                const std::string_view nat = t(m_k.natural);
                if (!nat.empty())
                    return !(nat == "coastline" || nat == "cliff" || nat == "ridge" || nat == "arete" || nat == "tree_row" || nat == "valley");
                const uint32_t polyKeys[] = { m_k.aeroway, m_k.amenity, m_k.boundary, m_k.craft, m_k.geological, m_k.historic, m_k.landuse,
                                              m_k.leisure, m_k.military, m_k.office, m_k.place, m_k.shop, m_k.sport, m_k.tourism, m_k.areaHighway };
                for (uint32_t k : polyKeys)
                {
                    if (k == m_k.aeroway)
                    {
                        const std::string_view a = t(k);
                        if (!a.empty() && a != "runway" && a != "taxiway") return true;     // runways are drawn as wide lines
                        continue;
                    }
                    if (!t(k).empty()) return true;
                }
                if (t(m_k.highway) == "platform" || t(m_k.publicTransport) == "platform") return true;
                const std::string_view ww = t(m_k.waterway);
                return ww == "riverbank" || ww == "dock" || ww == "boatyard";
            }

            bool GroundFromTags(const Tags& t, GroundClass& g) const
            {
                auto forest = [&]() -> GroundClass
                {
                    const std::string_view lt = t(m_k.leafType);
                    if (lt == "needleleaved") return GroundClass::ForestNeedle;
                    if (lt == "mixed")        return GroundClass::ForestMixed;
                    return GroundClass::ForestBroad;
                };
                const std::string_view nat = t(m_k.natural);
                if (!nat.empty())
                {
                    if (nat == "water" || nat == "bay" || nat == "strait")      { g = GroundClass::Water; return true; }
                    if (nat == "wetland" || nat == "mud")                       { g = GroundClass::Wetland; return true; }
                    if (nat == "wood")                                          { g = forest(); return true; }
                    if (nat == "scrub")                                         { g = GroundClass::Scrub; return true; }
                    if (nat == "heath" || nat == "fell" || nat == "tundra")     { g = GroundClass::Heath; return true; }
                    if (nat == "grassland")                                     { g = GroundClass::Grass; return true; }
                    if (nat == "beach")                                         { g = GroundClass::Beach; return true; }
                    if (nat == "sand")                                          { g = GroundClass::Sand; return true; }
                    if (nat == "bare_rock")                                     { g = GroundClass::Rock; return true; }
                    if (nat == "scree" || nat == "shingle")                     { g = GroundClass::Scree; return true; }
                    if (nat == "glacier")                                       { g = GroundClass::Glacier; return true; }
                }
                const std::string_view lu = t(m_k.landuse);
                if (!lu.empty())
                {
                    if (lu == "forest")                                                               { g = forest(); return true; }
                    if (lu == "grass" || lu == "meadow" || lu == "village_green" || lu == "recreation_ground" || lu == "greenfield") { g = GroundClass::Grass; return true; }
                    if (lu == "farmland" || lu == "farmyard" || lu == "allotments")                  { g = GroundClass::Farmland; return true; }
                    if (lu == "orchard")                                                              { g = GroundClass::Orchard; return true; }
                    if (lu == "vineyard")                                                             { g = GroundClass::Vineyard; return true; }
                    if (lu == "residential")                                                          { g = GroundClass::Residential; return true; }
                    if (lu == "commercial")                                                           { g = GroundClass::Commercial; return true; }
                    if (lu == "industrial" || lu == "port")                                           { g = GroundClass::Industrial; return true; }
                    if (lu == "retail")                                                               { g = GroundClass::Retail; return true; }
                    if (lu == "railway")                                                              { g = GroundClass::Railway; return true; }
                    if (lu == "cemetery")                                                             { g = GroundClass::Cemetery; return true; }
                    if (lu == "military")                                                             { g = GroundClass::Military; return true; }
                    if (lu == "construction")                                                         { g = GroundClass::Construction; return true; }
                    if (lu == "brownfield" || lu == "landfill")                                       { g = GroundClass::Brownfield; return true; }
                    if (lu == "quarry")                                                               { g = GroundClass::Scree; return true; }
                    if (lu == "reservoir" || lu == "basin")                                           { g = GroundClass::Water; return true; }
                    if (lu == "garages")                                                              { g = GroundClass::Paved; return true; }
                }
                const std::string_view le = t(m_k.leisure);
                if (!le.empty())
                {
                    if (le == "park" || le == "dog_park")                                             { g = GroundClass::Park; return true; }
                    if (le == "garden")                                                               { g = GroundClass::Garden; return true; }
                    if (le == "pitch")                                                                { g = GroundClass::Pitch; return true; }
                    if (le == "sports_centre" || le == "stadium" || le == "track" || le == "playground") { g = GroundClass::Sports; return true; }
                    if (le == "golf_course")                                                          { g = GroundClass::Grass; return true; }
                    if (le == "swimming_pool" || le == "marina")                                      { g = GroundClass::Water; return true; }
                }
                const std::string_view am = t(m_k.amenity);
                if (am == "parking")    { g = GroundClass::Parking; return true; }
                if (am == "grave_yard") { g = GroundClass::Cemetery; return true; }
                const std::string_view ae = t(m_k.aeroway);
                if (ae == "aerodrome")                    { g = GroundClass::Aeroway; return true; }
                if (ae == "runway" || ae == "taxiway")    { g = GroundClass::Runway; return true; }
                if (ae == "apron" || ae == "helipad")     { g = GroundClass::Paved; return true; }
                const std::string_view ww = t(m_k.waterway);
                if (ww == "riverbank" || ww == "dock" || ww == "boatyard") { g = GroundClass::Water; return true; }
                if (t(m_k.highway) == "pedestrian" || !t(m_k.areaHighway).empty() || t(m_k.place) == "square" || t(m_k.manMade) == "pier" ||
                    t(m_k.highway) == "platform" || t(m_k.publicTransport) == "platform")
                    { g = GroundClass::Paved; return true; }
                return false;
            }

            // allowFlow = false for closed areas: an area=yes highway / waterway is ground, not also a line.
            bool LineFromTags(const Tags& t, bool allowFlow, LineClass& c) const
            {
                // Recorded GPS traces / routes (GPX, NMEA, KML tracks written by the foreign loaders): map-only lines drawn on top.
                if (!t(m_k.gpsTrace).empty()) { c = LineClass::GpsTrack; return true; }
                if (allowFlow)
                {
                    const std::string_view hw = t(m_k.highway);
                    if (!hw.empty())
                    {
                        if (StartsWith(hw, "motorway"))                         { c = LineClass::Motorway; return true; }
                        if (StartsWith(hw, "trunk"))                            { c = LineClass::Trunk; return true; }
                        if (StartsWith(hw, "primary"))                          { c = LineClass::Primary; return true; }
                        if (StartsWith(hw, "secondary"))                        { c = LineClass::Secondary; return true; }
                        if (StartsWith(hw, "tertiary") || hw == "raceway")      { c = LineClass::Tertiary; return true; }
                        if (hw == "residential" || hw == "unclassified" || hw == "living_street" || hw == "road") { c = LineClass::Residential; return true; }
                        if (hw == "service" || hw == "busway")                  { c = LineClass::Service; return true; }
                        if (hw == "track")                                      { c = LineClass::Track; return true; }
                        if (hw == "path" || hw == "bridleway")                  { c = LineClass::Path; return true; }
                        if (hw == "cycleway")                                   { c = LineClass::Cycleway; return true; }
                        if (hw == "footway" || hw == "sidewalk" || hw == "crossing") { c = LineClass::Footway; return true; }
                        if (hw == "steps")                                      { c = LineClass::Steps; return true; }
                        if (hw == "pedestrian")                                 { c = LineClass::Pedestrian; return true; }
                    }
                    const std::string_view rw = t(m_k.railway);
                    if (!rw.empty())
                    {
                        if (rw == "rail" || rw == "preserved" || rw == "narrow_gauge" || rw == "funicular" || rw == "monorail") { c = LineClass::Rail; return true; }
                        if (rw == "light_rail") { c = LineClass::LightRail; return true; }
                        if (rw == "tram")       { c = LineClass::Tram; return true; }
                        if (rw == "subway")     { c = LineClass::Subway; return true; }
                    }
                    const std::string_view ww = t(m_k.waterway);
                    if (!ww.empty())
                    {
                        if (ww == "river")                      { c = LineClass::River; return true; }
                        if (ww == "stream" || ww == "brook")    { c = LineClass::Stream; return true; }
                        if (ww == "canal")                      { c = LineClass::Canal; return true; }
                        if (ww == "drain" || ww == "ditch")     { c = LineClass::Drain; return true; }
                    }
                    const std::string_view ae = t(m_k.aeroway);
                    if (ae == "runway")  { c = LineClass::Runway; return true; }
                    if (ae == "taxiway") { c = LineClass::Taxiway; return true; }
                    const std::string_view nat = t(m_k.natural);
                    if (nat == "coastline")                  { c = LineClass::Coastline; return true; }
                    if (nat == "ridge" || nat == "arete")    { c = LineClass::Ridge; return true; }
                    if (nat == "cliff")                      { c = LineClass::Cliff; return true; }
                    if (nat == "tree_row")                   { c = LineClass::TreeRow; return true; }
                    const std::string_view co = t(m_k.contour);
                    if (co == "depth")                       { c = LineClass::DepthContour; return true; }   // nautical isobath
                    if (!co.empty())                         { c = LineClass::Contour; return true; }
                }
                const std::string_view ba = t(m_k.barrier);
                if (!ba.empty())
                {
                    if (ba == "wall")                         { c = LineClass::Wall; return true; }
                    if (ba == "fence" || ba == "guard_rail")  { c = LineClass::Fence; return true; }
                    if (ba == "hedge")                        { c = LineClass::Hedge; return true; }
                    if (ba == "city_wall")                    { c = LineClass::CityWall; return true; }
                    if (ba == "retaining_wall")               { c = LineClass::RetainingWall; return true; }
                }
                const std::string_view pw = t(m_k.power);
                if (pw == "line" || pw == "minor_line")      { c = LineClass::PowerLine; return true; }
                if (t(m_k.boundary) == "administrative")
                {
                    const double lvl = ParseDouble(t(m_k.adminLevel), 99.0);
                    if (lvl <= 8.0) { c = LineClass::Boundary; return true; }
                }
                return false;
            }

            TreeKind TreeKindOf(const Tags& t) const
            {
                const std::string_view lt = t(m_k.leafType);
                return lt == "needleleaved" ? TreeKind::Needle : (lt == "palm" ? TreeKind::Palm : TreeKind::Broadleaf);
            }

            // ---- gathering ------------------------------------------------------------------------------------------------------
            // Positions of a way's nodes.  Returns false if any node is missing (clipped extract); `pts` then holds what was found.
            bool WayPoints(const Way& w, std::vector<Vec2>& pts) const
            {
                pts.clear();
                bool all = true;
                for (uint32_t i = 0; i < w.refCount; ++i)
                {
                    const int32_t ni = m_d.FindNode(m_d.wayRefs[w.refFirst + i]);
                    if (ni < 0) { all = false; continue; }
                    pts.push_back(m_xy[static_cast<size_t>(ni)]);
                }
                return all;
            }

            void Grow(const Vec2& p)
            {
                if (!m_hasExtent) { m_w.minX = m_w.maxX = p.x; m_w.minZ = m_w.maxZ = p.z; m_hasExtent = true; return; }
                m_w.minX = (std::min)(m_w.minX, p.x); m_w.maxX = (std::max)(m_w.maxX, p.x);
                m_w.minZ = (std::min)(m_w.minZ, p.z); m_w.maxZ = (std::max)(m_w.maxZ, p.z);
            }

            void CollectBuildingOutlines()
            {
                // type=building relations: their "outline" member is drawn by its parts, so the outline itself is not extruded.
                const uint32_t outlineRole = m_d.FindString("outline");
                for (const Relation& r : m_d.relations)
                {
                    const Tags t{ &m_d, r.tagFirst, r.tagCount };
                    if (t(m_k.type) != "building") continue;
                    for (uint32_t i = 0; i < r.memberCount; ++i)
                    {
                        const Member& m = m_d.members[r.memberFirst + i];
                        if (m.type == MemberType::Way && m.role == outlineRole) m_outlineWays.insert(m.ref);
                    }
                }
            }

            void ClassifyNodes()
            {
                for (size_t i = 0; i < m_d.nodes.size(); ++i)
                {
                    const Node& n = m_d.nodes[i];
                    if (!n.tagCount) continue;
                    const Tags t{ &m_d, n.tagFirst, n.tagCount };
                    const Vec2 p = m_xy[i];
                    float ele = 0.0f;
                    const bool hasEle = ParseLength(t(m_k.ele), ele);
                    const std::string_view nat = t(m_k.natural);
                    MapPoint mp;
                    mp.pos = p; mp.elevation = hasEle ? ele : 0.0f; mp.hasEle = hasEle; mp.osmId = n.id;
                    bool keep = true;
                    if (nat == "tree")
                    {
                        TreeInstance tr;
                        tr.x = p.x; tr.z = p.z; tr.kind = TreeKindOf(t);
                        float h = 0.0f;
                        tr.height = ParseLength(t(m_k.height), h) ? Clampf(h, 2.0f, 60.0f) : 9.0f + 5.0f * Hash01(static_cast<uint32_t>(n.id), 7, m_s.seed);
                        tr.radius = tr.height * (tr.kind == TreeKind::Needle ? 0.22f : 0.32f);
                        m_w.trees.push_back(tr);
                        mp.cls = PointClass::Tree;
                    }
                    else if (nat == "peak")     mp.cls = PointClass::Peak;
                    else if (nat == "volcano")  mp.cls = PointClass::Volcano;
                    else if (nat == "hill")     mp.cls = PointClass::Hill;
                    else if (nat == "saddle")   mp.cls = PointClass::Saddle;
                    else
                    {
                        const std::string_view pl = t(m_k.place);
                        if (pl == "city")                                        mp.cls = PointClass::City;
                        else if (pl == "town")                                   mp.cls = PointClass::Town;
                        else if (pl == "village")                                mp.cls = PointClass::Village;
                        else if (pl == "hamlet" || pl == "isolated_dwelling")    mp.cls = PointClass::Hamlet;
                        else if (pl == "suburb" || pl == "neighbourhood" || pl == "quarter") mp.cls = PointClass::Suburb;
                        else if (hasEle && (t(m_k.manMade) == "survey_point" || nat == "spot_height")) mp.cls = PointClass::SpotHeight;
                        else if (!t(m_k.name).empty() && (!t(m_k.amenity).empty() || !t(m_k.shop).empty() || !t(m_k.tourism).empty() || !t(m_k.historic).empty()))
                            mp.cls = PointClass::Poi;
                        else keep = false;
                    }
                    // Nautical soundings: the depth below chart datum becomes a NEGATIVE elevation sample, so the relaxation shapes
                    // the seabed between soundings (BuildSea keeps any seabed deeper than its default shelf).
                    if (!hasEle && t(m_k.seamarkType) == "sounding")
                    {
                        float dep = 0.0f;
                        if (ParseLength(t(m_k.depth), dep) || ParseLength(t(m_k.soundingDepth), dep))
                            m_samples.push_back({ p.x, p.z, -std::fabs(dep) });
                    }
                    if (hasEle)
                    {
                        if (mp.cls == PointClass::Peak || mp.cls == PointClass::Volcano || mp.cls == PointClass::Hill)
                            m_summits.push_back({ p.x, p.z, ele, mp.cls == PointClass::Hill });
                        if (mp.cls != PointClass::Tree) m_samples.push_back({ p.x, p.z, ele });
                    }
                    if (!keep) continue;
                    mp.name = NameId(t);
                    m_w.points.push_back(mp);
                    Grow(p);
                }
            }

            void AddLine(const std::vector<Vec2>& pts, LineClass cls, const Tags& t, int64_t id)
            {
                if (pts.size() < 2) return;
                MapLine l;
                l.cls = cls;
                l.first = static_cast<uint32_t>(m_w.linePoints.size());
                l.count = static_cast<uint32_t>(pts.size());
                float wv = 0.0f;
                if (ParseLength(t(m_k.width), wv) && wv > 0.05f && wv < 200.0f) l.width = wv;
                else
                {
                    l.width = DefaultLineWidth(cls);
                    const double lanes = ParseDouble(t(m_k.lanes), 0.0);
                    if (IsRoad(cls) && lanes >= 1.0 && lanes <= 12.0 && cls <= LineClass::Service) l.width = static_cast<float>(lanes) * 3.25f + 1.0f;
                }
                l.layer  = static_cast<int8_t>(Clampi(static_cast<int>(ParseDouble(t(m_k.layer), 0.0)), -5, 5));
                l.bridge = IsYes(t(m_k.bridge));
                l.tunnel = IsYes(t(m_k.tunnel)) || t(m_k.tunnel) == "culvert";
                l.zOrder = static_cast<int16_t>(ZOrder(cls, l.bridge, l.tunnel, l.layer));
                l.osmId  = id;
                l.name   = NameId(t);
                m_w.linePoints.insert(m_w.linePoints.end(), pts.begin(), pts.end());
                m_w.lines.push_back(l);
                for (const Vec2& p : pts) Grow(p);
            }

            void AddArea(std::vector<std::vector<Vec2>>& ringPts, const std::vector<uint8_t>& outer, GroundClass g, const Tags& t, int64_t id)
            {
                MapArea a;
                a.cls = g;
                a.ringFirst = static_cast<uint32_t>(m_w.rings.size());
                for (size_t r = 0; r < ringPts.size(); ++r)
                {
                    if (!PrepareRing(ringPts[r], m_s.areaSimplify, outer[r] != 0)) continue;
                    Ring ring;
                    ring.first = static_cast<uint32_t>(m_w.areaPoints.size());
                    ring.count = static_cast<uint32_t>(ringPts[r].size());
                    ring.outer = outer[r] != 0;
                    m_w.areaPoints.insert(m_w.areaPoints.end(), ringPts[r].begin(), ringPts[r].end());
                    m_w.rings.push_back(ring);
                    for (const Vec2& p : ringPts[r]) Grow(p);
                }
                a.ringCount = static_cast<uint32_t>(m_w.rings.size()) - a.ringFirst;
                if (!a.ringCount) return;
                a.osmId = id;
                a.name = NameId(t);
                m_w.areas.push_back(a);
            }

            void AddBuilding(std::vector<std::vector<Vec2>>& ringPts, const std::vector<uint8_t>& outer, const Tags& t, int64_t id)
            {
                PendingBuilding pb;
                for (size_t r = 0; r < ringPts.size(); ++r)
                {
                    if (!PrepareRing(ringPts[r], m_s.buildingSimplify, outer[r] != 0)) continue;
                    pb.rings.push_back(std::move(ringPts[r]));
                    pb.outer.push_back(outer[r]);
                }
                bool anyOuter = false;
                for (uint8_t o : pb.outer) anyOuter |= o != 0;
                if (!anyOuter) return;

                Building& b = pb.b;
                b.osmId = id;
                b.name = NameId(t);
                const std::string_view type = !t(m_k.building).empty() ? t(m_k.building) : t(m_k.buildingPart);

                // Footprint area of the outer rings: drives the default roof pitch.
                float footprint = 0.0f;
                for (size_t r = 0; r < pb.rings.size(); ++r)
                    footprint += SignedArea(pb.rings[r].data(), pb.rings[r].size());
                footprint = std::fabs(footprint);

                // Heights: explicit height > levels > a default for the building type.
                float h = 0.0f, v = 0.0f;
                const bool hasHeight = ParseLength(t(m_k.height), h) && h > 0.5f;
                if (!hasHeight)
                {
                    const double levels = ParseDouble(t(m_k.levels), -1.0);
                    if (levels > 0.0) h = static_cast<float>(levels) * m_s.levelHeight + 1.0f;
                    else if (type == "garage" || type == "garages" || type == "shed" || type == "carport" || type == "hut" || type == "kiosk") h = 3.0f;
                    else if (type == "house" || type == "detached" || type == "semidetached_house" || type == "bungalow") h = 7.0f;
                    else if (type == "apartments")                                       h = 4.0f * m_s.levelHeight + 1.0f;
                    else if (type == "church" || type == "cathedral" || type == "mosque") h = 18.0f;
                    else if (type == "industrial" || type == "warehouse")                 h = 10.0f;
                    else if (type == "commercial" || type == "office" || type == "retail") h = 15.0f;
                    else if (type == "roof")                                              h = 4.0f;
                    else                                                                  h = m_s.defaultBuildingHeight;
                }
                if (ParseLength(t(m_k.minHeight), v)) b.minHeight = v;
                else
                {
                    const double ml = ParseDouble(t(m_k.minLevel), -1.0);
                    if (ml > 0.0) b.minHeight = static_cast<float>(ml) * m_s.levelHeight;
                    else if (type == "roof") b.minHeight = 3.0f;                   // open shelters / canopies
                }

                // ---- roof -------------------------------------------------------------------------------------------------------
                // Shape: the roof:shape tag, else (inferRoofs) the typical roof of a small untagged house / barn / church / shed.
                // The mesh builder checks the footprint later and falls back (quad forms -> InsetHipped -> Flat) when it does not fit.
                const std::string_view rs = t(m_k.roofShape);
                const uint32_t idKey = static_cast<uint32_t>(id) ^ static_cast<uint32_t>(id >> 32);
                b.roof = RoofShape::Flat;
                if (m_s.realisticRoofs)
                {
                    if (!rs.empty())                                               b.roof = RoofFromTag(rs);
                    // Inference only for whole, low, small buildings: building:part pieces and raised / tall blocks belong to
                    // modelled 3D buildings whose mapper chose flat tops deliberately.
                    else if (m_s.inferRoofs && !t(m_k.building).empty() && b.minHeight <= 0.0f && h <= 14.0f && footprint <= m_s.inferMaxFootprint)
                        b.roof = InferRoof(type, Hash01(idKey, 41, m_s.seed));
                }
                if (b.roof != RoofShape::Flat)
                {
                    // Span of the footprint: the pitch acts over half the short side of its minimum-area box (ridged roofs).
                    size_t mainRing = 0;
                    for (size_t r = 0; r < pb.outer.size(); ++r) if (pb.outer[r]) { mainRing = r; break; }
                    float boxAngle = 0.0f, boxLen = 0.0f, boxWid = 0.0f;
                    OrientedBox(pb.rings[mainRing].data(), pb.rings[mainRing].size(), boxAngle, boxLen, boxWid);
                    boxWid = (std::max)(boxWid, 1.0f);

                    float pitch = m_s.roofPitchDeg;
                    if (type == "church" || type == "chapel" || type == "cathedral")         pitch = 52.0f;   // steep church roofs
                    else if (b.roof == RoofShape::Skillion)                                   pitch = 14.0f;   // lean-to
                    else if (b.roof == RoofShape::Gambrel || b.roof == RoofShape::Mansard)   pitch = 50.0f;   // average of the two slopes
                    float ang = 0.0f;
                    if (ParseLength(t(m_k.roofAngle), ang) && ang > 1.0f && ang < 89.0f) pitch = ang;
                    const float tanP = std::tan(pitch * kPiF / 180.0f);

                    // Roof height: roof:height > roof:levels > the pitch over the span (curved forms: proportional to the span).
                    float rh = 0.0f;
                    if (!(ParseLength(t(m_k.roofHeight), rh) && rh > 0.0f))
                    {
                        const double rl = ParseDouble(t(m_k.roofLevels), -1.0);
                        if (rl > 0.0) rh = static_cast<float>(rl) * m_s.levelHeight;
                        else
                            switch (b.roof)
                            {
                                case RoofShape::Skillion:    rh = tanP * boxWid; break;
                                case RoofShape::Dome:        rh = 0.5f * boxWid; break;           // hemisphere
                                case RoofShape::Onion:       rh = 0.95f * boxWid; break;          // bulb + spire tip
                                case RoofShape::Cone:        rh = 1.1f * boxWid; break;           // turret / spire
                                case RoofShape::Round:       rh = 0.32f * boxWid; break;          // barrel vault
                                case RoofShape::InsetHipped: rh = tanP * (std::min)(0.4f * boxWid, 6.0f); break;
                                default:                     rh = tanP * 0.5f * boxWid; break;
                            }
                    }
                    b.roofHeight = Clampf(rh, 0.3f, 60.0f);
                    // OSM "height" includes the roof: the walls stop below it.
                    if (hasHeight) h = (std::max)(b.minHeight + 1.0f, h - b.roofHeight);

                    b.roofDirectionDeg = ParseDirection(t(m_k.roofDirection));
                    b.roofAcross       = t(m_k.roofOrientation) == "across";
                    // Eaves overhang only on planar pitched forms (curved roofs and spires sit on the wall line).
                    const bool eaves = b.roof != RoofShape::Dome && b.roof != RoofShape::Onion && b.roof != RoofShape::Cone && b.roof != RoofShape::Round;
                    b.overhang = eaves ? (std::min)(m_s.eavesOverhang, 0.1f * boxWid) : 0.0f;
                }
                b.height = (std::max)(h, b.minHeight + 0.5f);

                // Colours.
                uint32_t c = 0;
                if (ParseColour(t(m_k.buildingColour), c)) b.wallRgba = c;
                else if (type == "house" || type == "detached" || type == "residential" || type == "apartments" || type == "terrace") b.wallRgba = Rgba(214, 196, 170);
                else if (type == "commercial" || type == "office" || type == "retail")  b.wallRgba = Rgba(182, 188, 198);
                else if (type == "industrial" || type == "warehouse")                   b.wallRgba = Rgba(172, 166, 156);
                else if (type == "church" || type == "cathedral")                       b.wallRgba = Rgba(206, 196, 180);
                else                                                                    b.wallRgba = Rgba(200, 190, 178);
                // Roof: roof:colour > roof:material > a typical covering for the shape, varied per building so streets of
                // identical houses do not read as one flat colour.
                if (ParseColour(t(m_k.roofColour), c))          b.roofRgba = c;
                else
                {
                    if (!RoofMaterialRgba(t(m_k.roofMaterial), c)) c = DefaultRoofRgba(b.roof, Hash01(idKey, 47, m_s.seed));
                    b.roofRgba = ShadeRgba(c, 0.92f + 0.16f * Hash01(idKey, 43, m_s.seed));
                }

                for (const std::vector<Vec2>& r : pb.rings) for (const Vec2& p : r) Grow(p);
                m_pending.push_back(std::move(pb));
            }

            void ClassifyWays()
            {
                std::vector<Vec2> pts;
                std::vector<std::vector<Vec2>> ringPts(1);
                const std::vector<uint8_t> outerOnly(1, 1);
                for (const Way& w : m_d.ways)
                {
                    if (!w.tagCount || w.refCount < 2) continue;
                    const Tags t{ &m_d, w.tagFirst, w.tagCount };
                    const bool complete = WayPoints(w, pts);
                    const bool closed = w.refCount >= 4 && m_d.wayRefs[w.refFirst] == m_d.wayRefs[w.refFirst + w.refCount - 1];
                    const bool area = closed && complete && IsAreaWay(t);
                    if (area)
                    {
                        const bool isBuilding = (IsYes(t(m_k.building)) || IsYes(t(m_k.buildingPart)));
                        if (isBuilding)
                        {
                            if (!m_outlineWays.count(w.id)) { ringPts[0] = pts; AddBuilding(ringPts, outerOnly, t, w.id); }
                            // Map outline (closed polyline) for 2D views.
                            std::vector<Vec2> outline(pts);
                            AddLine(outline, LineClass::BuildingOutline, t, w.id);
                            continue;
                        }
                        GroundClass g;
                        if (GroundFromTags(t, g)) { ringPts[0] = pts; AddArea(ringPts, outerOnly, g, t, w.id); }
                    }
                    LineClass lc;
                    if (!LineFromTags(t, !area, lc)) continue;
                    // Mapped contours / isobaths are elevation constraints.  Isobaths carry a depth (or a negative ele).
                    float level = 0.0f;
                    bool  hasLevel = false;
                    if (lc == LineClass::Contour)
                        hasLevel = ParseLength(t(m_k.ele), level);
                    else if (lc == LineClass::DepthContour)
                    {
                        if (ParseLength(t(m_k.depth), level))     { level = -std::fabs(level); hasLevel = true; }
                        else if (ParseLength(t(m_k.ele), level))  { level = -std::fabs(level); hasLevel = true; }
                    }
                    if (hasLevel) SampleLine(pts, level);
                    if (lc == LineClass::Coastline) m_hasCoast = true;
                    if (lc == LineClass::TreeRow) PlantRow(pts, t);
                    const size_t linesBefore = m_w.lines.size();
                    AddLine(pts, lc, t, w.id);
                    if (hasLevel && m_w.lines.size() > linesBefore) m_w.lines.back().value = level;   // AddLine drops < 2 points
                }
            }

            // Contour lines become elevation constraints every half terrain cell (the cell size is not known yet: use the setting).
            void SampleLine(const std::vector<Vec2>& pts, float ele)
            {
                const float step = (std::max)(1.0f, m_s.terrainCell * 0.5f);
                for (size_t i = 0; i + 1 < pts.size(); ++i)
                {
                    const float dx = pts[i + 1].x - pts[i].x, dz = pts[i + 1].z - pts[i].z;
                    const int n = (std::max)(1, static_cast<int>(std::sqrt(dx * dx + dz * dz) / step));
                    for (int k = 0; k < n; ++k)
                    {
                        const float u = static_cast<float>(k) / static_cast<float>(n);
                        m_samples.push_back({ pts[i].x + dx * u, pts[i].z + dz * u, ele });
                    }
                }
                if (!pts.empty()) m_samples.push_back({ pts.back().x, pts.back().z, ele });
            }

            void PlantRow(const std::vector<Vec2>& pts, const Tags& t)
            {
                const TreeKind kind = TreeKindOf(t);
                float carry = 0.0f;
                for (size_t i = 0; i + 1 < pts.size(); ++i)
                {
                    const float dx = pts[i + 1].x - pts[i].x, dz = pts[i + 1].z - pts[i].z;
                    const float len = std::sqrt(dx * dx + dz * dz);
                    for (float d = carry; d < len; d += 8.0f)
                    {
                        TreeInstance tr;
                        tr.x = pts[i].x + dx * d / len; tr.z = pts[i].z + dz * d / len; tr.kind = kind;
                        tr.height = 8.0f + 4.0f * Hash01(static_cast<uint32_t>(m_w.trees.size()), 3, m_s.seed);
                        tr.radius = tr.height * 0.3f;
                        m_w.trees.push_back(tr);
                        carry = d + 8.0f - len;
                    }
                }
            }

            // Joins member ways end to end into closed rings (multipolygon assembly, as GDAL's OSM driver does).
            void AssembleRings(const std::vector<int32_t>& wayIdx, std::vector<std::vector<Vec2>>& out) const
            {
                std::vector<uint8_t> used(wayIdx.size(), 0);
                std::vector<int64_t> chain;
                for (size_t s = 0; s < wayIdx.size(); ++s)
                {
                    if (used[s]) continue;
                    used[s] = 1;
                    const Way& w0 = m_d.ways[static_cast<size_t>(wayIdx[s])];
                    chain.assign(m_d.wayRefs.begin() + w0.refFirst, m_d.wayRefs.begin() + w0.refFirst + w0.refCount);
                    while (chain.size() >= 2 && chain.front() != chain.back())
                    {
                        bool extended = false;
                        for (size_t j = 0; j < wayIdx.size() && !extended; ++j)
                        {
                            if (used[j]) continue;
                            const Way& w = m_d.ways[static_cast<size_t>(wayIdx[j])];
                            if (w.refCount < 2) { used[j] = 1; continue; }
                            const int64_t* r = &m_d.wayRefs[w.refFirst];
                            if (r[0] == chain.back())                       { chain.insert(chain.end(), r + 1, r + w.refCount); extended = true; }
                            else if (r[w.refCount - 1] == chain.back())     { for (int64_t k = static_cast<int64_t>(w.refCount) - 2; k >= 0; --k) chain.push_back(r[k]); extended = true; }
                            if (extended) used[j] = 1;
                        }
                        if (!extended) break;                               // open ring: the extract cut it, drop it
                    }
                    if (chain.size() < 4 || chain.front() != chain.back()) continue;
                    std::vector<Vec2> ring;
                    ring.reserve(chain.size());
                    bool complete = true;
                    for (int64_t id : chain)
                    {
                        const int32_t ni = m_d.FindNode(id);
                        if (ni < 0) { complete = false; break; }
                        ring.push_back(m_xy[static_cast<size_t>(ni)]);
                    }
                    if (complete) out.push_back(std::move(ring));
                }
            }

            void ClassifyMultipolygons()
            {
                const uint32_t innerRole = m_d.FindString("inner");
                std::vector<int32_t> outerWays, innerWays;
                std::vector<std::vector<Vec2>> outerRings, innerRings, all;
                std::vector<uint8_t> flags;
                for (const Relation& r : m_d.relations)
                {
                    const Tags rt{ &m_d, r.tagFirst, r.tagCount };
                    const std::string_view type = rt(m_k.type);
                    if (type != "multipolygon") continue;
                    outerWays.clear(); innerWays.clear();
                    for (uint32_t i = 0; i < r.memberCount; ++i)
                    {
                        const Member& m = m_d.members[r.memberFirst + i];
                        if (m.type != MemberType::Way) continue;
                        const int32_t wi = m_d.FindWay(m.ref);
                        if (wi < 0) continue;
                        (m.role == innerRole ? innerWays : outerWays).push_back(wi);
                    }
                    if (outerWays.empty()) continue;
                    // Old-style multipolygons keep their tags on the outer way; the relation then carries only "type".
                    Tags t = rt;
                    if (r.tagCount <= 1)
                    {
                        const Way& ow = m_d.ways[static_cast<size_t>(outerWays[0])];
                        t = Tags{ &m_d, ow.tagFirst, ow.tagCount };
                    }
                    const bool isBuilding = IsYes(t(m_k.building)) || IsYes(t(m_k.buildingPart));
                    GroundClass g = GroundClass::Default;
                    if (!isBuilding && !GroundFromTags(t, g)) continue;
                    outerRings.clear(); innerRings.clear();
                    AssembleRings(outerWays, outerRings);
                    AssembleRings(innerWays, innerRings);
                    if (outerRings.empty()) continue;
                    all.clear(); flags.clear();
                    for (auto& ring : outerRings) { all.push_back(std::move(ring)); flags.push_back(1); }
                    for (auto& ring : innerRings) { all.push_back(std::move(ring)); flags.push_back(0); }
                    if (isBuilding) AddBuilding(all, flags, t, r.id);
                    else            AddArea(all, flags, g, t, r.id);
                }
            }

            void ComputeExtent()
            {
                if (!m_hasExtent)                                           // only untagged data: use the bounds
                {
                    float x0, z0, x1, z1;
                    m_w.projection.ToLocal(m_w.geoBounds.minLat, m_w.geoBounds.minLon, x0, z0);
                    m_w.projection.ToLocal(m_w.geoBounds.maxLat, m_w.geoBounds.maxLon, x1, z1);
                    m_w.minX = x0; m_w.minZ = z0; m_w.maxX = x1; m_w.maxZ = z1;
                    m_hasExtent = true;
                }
            }

            // ---- terrain ---------------------------------------------------------------------------------------------------------
            void BuildTerrain()
            {
                Terrain& T = m_w.terrain;
                const float margin = (std::max)(0.0f, m_s.terrainMargin);
                const float x0 = m_w.minX - margin, z0 = m_w.minZ - margin;
                const float wx = (m_w.maxX - m_w.minX) + 2.0f * margin, wz = (m_w.maxZ - m_w.minZ) + 2.0f * margin;
                const int maxNodes = (std::max)(17, m_s.maxTerrainNodes);
                float cell = (std::max)(1.0f, m_s.terrainCell);
                cell = (std::max)({ cell, wx / static_cast<float>(maxNodes - 1), wz / static_cast<float>(maxNodes - 1) });
                T.cell = cell;
                T.originX = x0; T.originZ = z0;
                T.cols = (std::max)(2, static_cast<int>(std::ceil(wx / cell)) + 1);
                T.rows = (std::max)(2, static_cast<int>(std::ceil(wz / cell)) + 1);
                const size_t n = static_cast<size_t>(T.cols) * static_cast<size_t>(T.rows);

                // Base elevation: requested, or the lowest non-summit sample, or below the lowest summit.
                float base = m_s.baseElevation;
                if (m_s.autoBaseElevation)
                {
                    float lowSample = (std::numeric_limits<float>::max)(), lowSummit = (std::numeric_limits<float>::max)();
                    for (const Summit& s : m_summits) lowSummit = (std::min)(lowSummit, s.ele);
                    bool anyPlain = false;
                    for (const EleSample& s : m_samples)
                    {
                        bool isSummit = false;
                        for (const Summit& su : m_summits) if (su.x == s.x && su.z == s.z) { isSummit = true; break; }
                        if (!isSummit) { lowSample = (std::min)(lowSample, s.ele); anyPlain = true; }
                        if (m_summits.size() > 64) break;                   // avoid O(n*m) on huge summit sets: first plain sample is enough of a hint
                    }
                    if (anyPlain)               base = lowSample;
                    else if (!m_summits.empty()) base = lowSummit - (std::max)(100.0f, 0.3f * lowSummit);
                    else                        base = 0.0f;
                    if (anyPlain && !m_summits.empty()) base = (std::min)(base, lowSummit);
                    // A coastline pins the map to sea level: land starts at 0 m and soundings (negative samples) shape the seabed.
                    if (m_hasCoast && m_s.buildSea) base = 0.0f;
                }
                m_base = base;
                T.height.assign(n, base);

                // 1. Mountains / hills: OSM only records summits, so each becomes a smooth peaked shape with ridged noise; the highest
                //    shape wins where they overlap (a range merges into one massif).
                for (size_t si = 0; si < m_summits.size(); ++si)
                {
                    const Summit& s = m_summits[si];
                    const float prom = s.ele - base;
                    if (prom <= 0.5f) continue;
                    const float r = Clampf(prom * (s.hill ? m_s.hillFootRatio : m_s.mountainFootRatio), m_s.mountainMinRadius, m_s.mountainMaxRadius);
                    const int i0 = (std::max)(0, static_cast<int>((s.x - r - x0) / cell)), i1 = (std::min)(T.cols - 1, static_cast<int>((s.x + r - x0) / cell) + 1);
                    const int j0 = (std::max)(0, static_cast<int>((s.z - r - z0) / cell)), j1 = (std::min)(T.rows - 1, static_cast<int>((s.z + r - z0) / cell) + 1);
                    const uint32_t nseed = m_s.seed + static_cast<uint32_t>(si) * 131u;
                    for (int j = j0; j <= j1; ++j)
                        for (int i = i0; i <= i1; ++i)
                        {
                            const float px = x0 + static_cast<float>(i) * cell, pz = z0 + static_cast<float>(j) * cell;
                            const float d = std::sqrt((px - s.x) * (px - s.x) + (pz - s.z) * (pz - s.z));
                            if (d >= r) continue;
                            const float t = d / r;
                            float f = std::pow(1.0f - t, s.hill ? 1.3f : 1.7f);
                            // Ridges: zero at the summit and the foot, strongest on the flanks.
                            f *= 1.0f + m_s.reliefNoise * 4.0f * t * (1.0f - t) * Fbm(px, pz, (std::max)(60.0f, r * 0.35f), nseed) * 2.0f;
                            const float h = base + prom * (std::max)(0.0f, f);
                            float& dst = T.height[static_cast<size_t>(j) * T.cols + i];
                            if (h > dst) dst = h;
                        }
                }

                // 2. Elevation samples (contours, spot heights, summits): spread the DIFFERENCE between each sample and the shape above
                //    as a harmonic (Laplace) field, solved coarse-to-fine.  The summit shapes survive where there is no data, and dense
                //    contour data takes over completely where it exists.
                // A DEM (GeoTIFF / .asc / .hgt from QGIS) is authoritative: it replaces the summit shapes and the contour relaxation.
                bool demApplied = false;
                if (m_s.useDem && m_rasters && !m_rasters->empty())
                {
                    float low = 0.0f;
                    demApplied = ApplyDemToTerrain(m_w, *m_rasters, low);
                    if (demApplied && m_s.autoBaseElevation && !(m_hasCoast && m_s.buildSea)) m_base = low;
                }
                if (!demApplied && !m_samples.empty()) RelaxResiduals();
            }

            void RelaxResiduals()
            {
                Terrain& T = m_w.terrain;
                // Residual of every sample against the current surface.
                struct Res { float fx, fz, v; };                            // position in level-0 grid units
                std::vector<Res> res;
                res.reserve(m_samples.size());
                for (const EleSample& s : m_samples)
                {
                    const float fx = (s.x - T.originX) / T.cell, fz = (s.z - T.originZ) / T.cell;
                    if (fx < 0.0f || fz < 0.0f || fx > static_cast<float>(T.cols - 1) || fz > static_cast<float>(T.rows - 1)) continue;
                    res.push_back({ fx, fz, s.ele - T.HeightAt(s.x, s.z) });
                }
                if (res.empty()) return;

                // Level sizes: halve until the grid is small.
                std::vector<std::pair<int, int>> dims;
                int c = T.cols, r = T.rows, scale = 1;
                std::vector<int> scales;
                for (;;)
                {
                    dims.emplace_back(c, r);
                    scales.push_back(scale);
                    if (c <= 33 && r <= 33) break;
                    c = (c + 1) / 2 + 1; r = (r + 1) / 2 + 1; scale *= 2;
                }
                double mean = 0.0;
                for (const Res& x : res) mean += x.v;
                mean /= static_cast<double>(res.size());

                std::vector<float> cur, prevLevel, sum;
                std::vector<uint16_t> cnt;
                int pc = 0, pr = 0;
                for (int L = static_cast<int>(dims.size()) - 1; L >= 0; --L)
                {
                    const int lc = dims[static_cast<size_t>(L)].first, lr = dims[static_cast<size_t>(L)].second;
                    const float inv = 1.0f / static_cast<float>(scales[static_cast<size_t>(L)]);
                    const size_t ln = static_cast<size_t>(lc) * static_cast<size_t>(lr);
                    // Initial guess: the coarser level's solution, bilinearly up-sampled (the coarsest starts at the mean residual).
                    cur.assign(ln, static_cast<float>(mean));
                    if (!prevLevel.empty())
                        for (int j = 0; j < lr; ++j)
                            for (int i = 0; i < lc; ++i)
                            {
                                const float fx = Clampf(static_cast<float>(i) * 0.5f, 0.0f, static_cast<float>(pc - 1) - 1e-3f);
                                const float fz = Clampf(static_cast<float>(j) * 0.5f, 0.0f, static_cast<float>(pr - 1) - 1e-3f);
                                const int ii = static_cast<int>(fx), jj = static_cast<int>(fz);
                                const float tx = fx - static_cast<float>(ii), tz = fz - static_cast<float>(jj);
                                const float* r0 = &prevLevel[static_cast<size_t>(jj) * pc + ii];
                                const float* r1 = r0 + pc;
                                const float a = r0[0] + (r0[1] - r0[0]) * tx, b = r1[0] + (r1[1] - r1[0]) * tx;
                                cur[static_cast<size_t>(j) * lc + i] = a + (b - a) * tz;
                            }
                    // Fixed nodes: average of the samples nearest to each node at this level.
                    sum.assign(ln, 0.0f);
                    cnt.assign(ln, 0);
                    for (const Res& x : res)
                    {
                        const int i = Clampi(static_cast<int>(std::lround(x.fx * inv)), 0, lc - 1);
                        const int j = Clampi(static_cast<int>(std::lround(x.fz * inv)), 0, lr - 1);
                        const size_t k = static_cast<size_t>(j) * lc + i;
                        sum[k] += x.v;
                        if (cnt[k] < 65535) ++cnt[k];
                    }
                    for (size_t k = 0; k < ln; ++k) if (cnt[k]) cur[k] = sum[k] / static_cast<float>(cnt[k]);
                    // Gauss-Seidel sweeps: free nodes take the mean of their neighbours (edges: Neumann, use what exists).
                    const int iters = (std::max)(4, m_s.relaxIterations);
                    for (int it = 0; it < iters; ++it)
                        for (int j = 0; j < lr; ++j)
                            for (int i = 0; i < lc; ++i)
                            {
                                const size_t k = static_cast<size_t>(j) * lc + i;
                                if (cnt[k]) continue;
                                float s = 0.0f; int m = 0;
                                if (i > 0)      { s += cur[k - 1]; ++m; }
                                if (i < lc - 1) { s += cur[k + 1]; ++m; }
                                if (j > 0)      { s += cur[k - static_cast<size_t>(lc)]; ++m; }
                                if (j < lr - 1) { s += cur[k + static_cast<size_t>(lc)]; ++m; }
                                cur[k] = s / static_cast<float>(m);
                            }
                    prevLevel.swap(cur);
                    pc = lc; pr = lr;
                }
                // prevLevel now holds the finest level (= the terrain grid): add it to the surface.
                for (size_t k = 0; k < T.height.size() && k < prevLevel.size(); ++k) T.height[k] += prevLevel[k];
            }

            void PaintGround()
            {
                Terrain& T = m_w.terrain;
                T.ground.assign(T.height.size(), GroundClass::Default);
                std::vector<uint32_t> order(m_w.areas.size());
                for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
                std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b)
                    { return GroundPriority(m_w.areas[a].cls) < GroundPriority(m_w.areas[b].cls); });
                std::vector<std::pair<int, float>> xs;
                for (uint32_t ai : order)
                {
                    const MapArea& a = m_w.areas[ai];
                    ScanFill(T, m_w.areaPoints.data(), &m_w.rings[a.ringFirst], a.ringCount, xs,
                             [&](int i, int j) { T.ground[static_cast<size_t>(j) * T.cols + i] = a.cls; });
                }
                // Water bodies are flat: every node inside sits at the lowest height found inside (minus a little for the banks).
                for (const MapArea& a : m_w.areas)
                {
                    if (a.cls != GroundClass::Water) continue;
                    float level = (std::numeric_limits<float>::max)();
                    ScanFill(T, m_w.areaPoints.data(), &m_w.rings[a.ringFirst], a.ringCount, xs,
                             [&](int i, int j) { level = (std::min)(level, T.height[static_cast<size_t>(j) * T.cols + i]); });
                    if (level == (std::numeric_limits<float>::max)()) continue;
                    ScanFill(T, m_w.areaPoints.data(), &m_w.rings[a.ringFirst], a.ringCount, xs,
                             [&](int i, int j) { T.height[static_cast<size_t>(j) * T.cols + i] = level - 0.4f; });
                }
            }

            // Two-pass chamfer distance transform (orthogonal step = cell, diagonal = cell * sqrt 2; within ~8 % of Euclidean).
            // out = 0 on source nodes, metres to the nearest source elsewhere (a large value when there is no source).
            static void ChamferDistance(const std::vector<uint8_t>& src, int cols, int rows, float cell, std::vector<float>& out)
            {
                const float a = cell, b = cell * 1.41421356f, inf = 1e30f;
                out.resize(src.size());
                for (size_t k = 0; k < src.size(); ++k) out[k] = src[k] ? 0.0f : inf;
                for (int j = 0; j < rows; ++j)                              // forward: W, NW, N, NE (already final)
                    for (int i = 0; i < cols; ++i)
                    {
                        const size_t k = static_cast<size_t>(j) * cols + i;
                        float d = out[k];
                        if (d == 0.0f) continue;
                        if (i > 0) d = (std::min)(d, out[k - 1] + a);
                        if (j > 0)
                        {
                            const size_t u = k - static_cast<size_t>(cols);
                            d = (std::min)(d, out[u] + a);
                            if (i > 0)        d = (std::min)(d, out[u - 1] + b);
                            if (i < cols - 1) d = (std::min)(d, out[u + 1] + b);
                        }
                        out[k] = d;
                    }
                for (int j = rows - 1; j >= 0; --j)                         // backward: E, SE, S, SW
                    for (int i = cols - 1; i >= 0; --i)
                    {
                        const size_t k = static_cast<size_t>(j) * cols + i;
                        float d = out[k];
                        if (d == 0.0f) continue;
                        if (i < cols - 1) d = (std::min)(d, out[k + 1] + a);
                        if (j < rows - 1)
                        {
                            const size_t u = k + static_cast<size_t>(cols);
                            d = (std::min)(d, out[u] + a);
                            if (i > 0)        d = (std::min)(d, out[u - 1] + b);
                            if (i < cols - 1) d = (std::min)(d, out[u + 1] + b);
                        }
                        out[k] = d;
                    }
            }

            // ---- sea ---------------------------------------------------------------------------------------------------------------
            // OSM maps the sea only through natural=coastline ways (land on the LEFT, sea on the RIGHT).  The coastlines are drawn
            // into the grid as an 8-connected wall, open ends (cut by the extract) are extended straight out of the grid, and every
            // 4-connected region between the walls becomes sea or land by a vote of seeds dropped either side of each segment.
            // The seabed then falls with distance from land (continental-shelf slope) and the land rises gently from the shore.
            void BuildSea()
            {
                Terrain& T = m_w.terrain;
                m_seaMask.clear();
                if (!m_hasCoast) return;
                const int C = T.cols, R = T.rows;
                const size_t n = static_cast<size_t>(C) * static_cast<size_t>(R);

                // All coastline segments, plus straight extensions of open ends far enough to leave the grid.
                std::vector<std::pair<Vec2, Vec2>> segs;
                const float ext = static_cast<float>(C + R) * T.cell;
                for (const MapLine& l : m_w.lines)
                {
                    if (l.cls != LineClass::Coastline || l.count < 2) continue;
                    const Vec2* p = &m_w.linePoints[l.first];
                    for (uint32_t i = 0; i + 1 < l.count; ++i) segs.emplace_back(p[i], p[i + 1]);
                    if (SamePos(p[0], p[l.count - 1])) continue;                // closed: an island or a whole lake shore
                    auto extend = [&](const Vec2& endPt, const Vec2& inner, bool atStart)
                    {
                        float dx = endPt.x - inner.x, dz = endPt.z - inner.z;
                        const float len = std::sqrt(dx * dx + dz * dz);
                        if (len < 1e-4f) return;
                        const Vec2 farPt{ endPt.x + dx / len * ext, endPt.z + dz / len * ext };
                        // Keep the way's direction so the left / right seed rule still holds on the extension.
                        if (atStart) segs.emplace_back(farPt, endPt); else segs.emplace_back(endPt, farPt);
                    };
                    extend(p[0], p[1], true);
                    extend(p[l.count - 1], p[l.count - 2], false);
                }
                if (segs.empty()) return;

                auto nodeOf = [&](float x, float z, size_t& k)
                {
                    const long i = std::lround((x - T.originX) / T.cell), j = std::lround((z - T.originZ) / T.cell);
                    if (i < 0 || j < 0 || i >= C || j >= R) return false;
                    k = static_cast<size_t>(j) * static_cast<size_t>(C) + static_cast<size_t>(i);
                    return true;
                };
                // 1. Wall: nearest node every half cell => consecutive nodes differ by at most one step (8-connected curve),
                //    which a 4-connected flood fill cannot cross.
                std::vector<uint8_t> wall(n, 0);
                for (const auto& s : segs)
                {
                    const float dx = s.second.x - s.first.x, dz = s.second.z - s.first.z;
                    const float len = std::sqrt(dx * dx + dz * dz);
                    // Extensions are clipped to the grid diagonal: no point walking far outside it.
                    const int steps = (std::max)(1, static_cast<int>(std::ceil((std::min)(len, ext) / (0.5f * T.cell))));
                    for (int k = 0; k <= steps; ++k)
                    {
                        const float u = static_cast<float>(k) / static_cast<float>(steps);
                        size_t node;
                        if (nodeOf(s.first.x + dx * u, s.first.z + dz * u, node)) wall[node] = 1;
                    }
                }
                // 2. Seeds: +1 (sea) on the right of each segment, -1 (land) on the left, at 1.5 and 3 cells.
                std::vector<int32_t> vote(n, 0);
                for (const auto& s : segs)
                {
                    const float dx = s.second.x - s.first.x, dz = s.second.z - s.first.z;
                    const float len = std::sqrt(dx * dx + dz * dz);
                    if (len < 1e-4f) continue;
                    const float rx = dz / len, rz = -dx / len;              // right-hand perpendicular (x east, z north)
                    // Long segments (extensions, straight shores) get a seed pair every 8 cells rather than one at the middle.
                    const int pairs = (std::max)(1, (std::min)(64, static_cast<int>(len / (8.0f * T.cell))));
                    for (int q = 0; q < pairs; ++q)
                    {
                        const float u = (static_cast<float>(q) + 0.5f) / static_cast<float>(pairs);
                        const float mx = s.first.x + dx * u, mz = s.first.z + dz * u;
                        for (float off : { 1.5f, 3.0f })
                        {
                            size_t node;
                            if (nodeOf(mx + rx * off * T.cell, mz + rz * off * T.cell, node) && !wall[node]) ++vote[node];
                            if (nodeOf(mx - rx * off * T.cell, mz - rz * off * T.cell, node) && !wall[node]) --vote[node];
                        }
                    }
                }
                // 3. Regions: 4-connected flood fill over non-wall nodes; a region is sea when its seed votes are positive.
                m_seaMask.assign(n, 0);
                std::vector<int32_t> region(n, -1);
                std::vector<size_t> stack, members;
                bool anySea = false;
                int32_t regionId = 0;
                for (size_t s0 = 0; s0 < n; ++s0)
                {
                    if (wall[s0] || region[s0] >= 0) continue;
                    long long sum = 0;
                    members.clear();
                    stack.clear();
                    stack.push_back(s0);
                    region[s0] = regionId;
                    while (!stack.empty())
                    {
                        const size_t k = stack.back();
                        stack.pop_back();
                        members.push_back(k);
                        sum += vote[k];
                        const int i = static_cast<int>(k % static_cast<size_t>(C)), j = static_cast<int>(k / static_cast<size_t>(C));
                        const size_t nb[4] = { k - 1, k + 1, k - static_cast<size_t>(C), k + static_cast<size_t>(C) };
                        const bool ok[4] = { i > 0, i < C - 1, j > 0, j < R - 1 };
                        for (int q = 0; q < 4; ++q)
                            if (ok[q] && !wall[nb[q]] && region[nb[q]] < 0) { region[nb[q]] = regionId; stack.push_back(nb[q]); }
                    }
                    if (sum > 0) { for (size_t k : members) m_seaMask[k] = 1; anySea = true; }
                    ++regionId;
                }
                if (!anySea) { m_seaMask.clear(); return; }
                // 4. Wall nodes follow the majority of their non-wall neighbours (ties stay land: the shore line itself).
                for (size_t k = 0; k < n; ++k)
                {
                    if (!wall[k]) continue;
                    const int i = static_cast<int>(k % static_cast<size_t>(C)), j = static_cast<int>(k / static_cast<size_t>(C));
                    int seaN = 0, landN = 0;
                    for (int dj = -1; dj <= 1; ++dj)
                        for (int di = -1; di <= 1; ++di)
                        {
                            const int ii = i + di, jj = j + dj;
                            if ((di == 0 && dj == 0) || ii < 0 || jj < 0 || ii >= C || jj >= R) continue;
                            const size_t q = static_cast<size_t>(jj) * C + ii;
                            if (wall[q]) continue;
                            if (m_seaMask[q]) ++seaN; else ++landN;
                        }
                    if (seaN > landN) m_seaMask[k] = 2;                     // 2 = provisional (so it does not feed its neighbours)
                }
                for (uint8_t& m : m_seaMask) if (m) m = 1;

                // 5. Shape: seabed falls with the distance from land, land rises with the distance from the sea.
                std::vector<uint8_t> landSrc(n);
                for (size_t k = 0; k < n; ++k) landSrc[k] = m_seaMask[k] ? 0 : 1;
                std::vector<float> dSea, dLand;
                ChamferDistance(landSrc, C, R, T.cell, dSea);               // sea nodes: metres to the nearest land
                for (uint8_t& v : landSrc) v = v ? 0 : 1;
                ChamferDistance(landSrc, C, R, T.cell, dLand);              // land nodes: metres to the nearest sea
                const float shelf = (std::max)(0.0f, m_s.seaShelfSlope), maxDepth = (std::max)(1.0f, m_s.maxSeaDepth);
                for (size_t k = 0; k < n; ++k)
                {
                    float& h = T.height[k];
                    if (m_seaMask[k])
                    {
                        // Default shelf; a deeper surface (from soundings / isobaths) is kept.
                        const float target = -(std::max)(0.5f, (std::min)(maxDepth, shelf * dSea[k]));
                        h = (std::min)(h, target);
                        T.ground[k] = GroundClass::Sea;
                    }
                    else if (T.ground[k] != GroundClass::Water)                // lakes keep their flattened bed
                        h = (std::max)(h, 0.3f + (std::min)(3.0f, m_s.shoreRamp * dLand[k]));
                }
                T.hasSea = true;
            }

            // Water surfaces for the animated water layer: open sea (BuildSea) and inland water (flattened lakes / reservoirs /
            // riverbanks).  Runs on UNSCALED heights; FinishTerrain scales the levels with the terrain.
            void ComputeWater()
            {
                Terrain& T = m_w.terrain;
                const int C = T.cols, R = T.rows;
                const size_t n = T.height.size();
                T.surfaceKind.assign(n, 0);
                T.waterLevel.assign(n, 0.0f);
                T.shoreDist.assign(n, 0.0f);
                T.seaLevel = 0.0f;
                bool any = false;
                for (size_t k = 0; k < n; ++k)
                {
                    if (!m_seaMask.empty() && m_seaMask[k]) { T.surfaceKind[k] = 2; T.waterLevel[k] = 0.0f; any = true; }
                    else if (T.ground[k] == GroundClass::Water)
                    {
                        T.surfaceKind[k] = 1;
                        T.waterLevel[k] = T.height[k] + 0.4f;                   // PaintGround sank the bed 0.4 m under the level
                        any = true;
                    }
                }
                if (!any) return;
                // Distance to the shore (0 on dry nodes): drives the surf band and the shallow-water wave damping.
                std::vector<uint8_t> dry(n);
                for (size_t k = 0; k < n; ++k) dry[k] = T.surfaceKind[k] ? 0 : 1;
                ChamferDistance(dry, C, R, T.cell, T.shoreDist);
                // Dry nodes next to water take its kind and level (shoreDist stays 0), so water triangles reach the bank and meet
                // the land under it.  Sea wins over a lake when both touch.
                for (int j = 0; j < R; ++j)
                    for (int i = 0; i < C; ++i)
                    {
                        const size_t k = static_cast<size_t>(j) * C + i;
                        if (!dry[k]) continue;
                        uint8_t kind = 0;
                        float level = 0.0f;
                        for (int dj = -1; dj <= 1 && kind != 2; ++dj)
                            for (int di = -1; di <= 1; ++di)
                            {
                                const int ii = i + di, jj = j + dj;
                                if (ii < 0 || jj < 0 || ii >= C || jj >= R) continue;
                                const size_t q = static_cast<size_t>(jj) * C + ii;
                                if (dry[q]) continue;
                                if (T.surfaceKind[q] == 2) { kind = 2; level = T.waterLevel[q]; break; }
                                if (!kind)                 { kind = 1; level = T.waterLevel[q]; }
                            }
                        if (kind) { T.surfaceKind[k] = kind; T.waterLevel[k] = level; }
                    }
            }

            void FinishTerrain()
            {
                Terrain& T = m_w.terrain;
                const float vs = m_s.verticalScale > 0.0f ? m_s.verticalScale : 1.0f;
                T.verticalScale = vs;
                T.minHeight = (std::numeric_limits<float>::max)();
                T.maxHeight = -(std::numeric_limits<float>::max)();
                for (float& h : T.height)
                {
                    h *= vs;
                    T.minHeight = (std::min)(T.minHeight, h);
                    T.maxHeight = (std::max)(T.maxHeight, h);
                }
                for (float& w : T.waterLevel) w *= vs;                     // water surfaces scale with the land they sit in
                T.seaLevel *= vs;
            }

            // ---- contours -----------------------------------------------------------------------------------------------------
            // "Nice" contour interval: 1, 2, 2.5 or 5 x 10^n, at least `raw`.
            static float NiceInterval(float raw)
            {
                raw = (std::max)(raw, 0.5f);
                const float p = std::pow(10.0f, std::floor(std::log10(raw)));
                const float m = raw / p;
                return p * (m <= 1.0f ? 1.0f : m <= 2.0f ? 2.0f : m <= 2.5f ? 2.5f : m <= 5.0f ? 5.0f : 10.0f);
            }

            // Isolines of the final height field by marching squares.  Each cell only visits the levels inside its own height
            // range; ambiguous saddles are resolved by the cell-centre average; segments are joined into polylines through the
            // grid edges they share (sorted edge keys, no hash map), then Douglas-Peucker simplified.  Land contours run above
            // sea level; isobaths (DepthContour) are traced only through open-sea cells.
            void BuildContours()
            {
                Terrain& T = m_w.terrain;
                const int C = T.cols, R = T.rows;
                if (C < 2 || R < 2) return;
                const float vs = T.verticalScale > 0.0f ? T.verticalScale : 1.0f;

                // Mapped contours / isobaths are replaced by the traced ones (the terrain already honours them through the
                // relaxation).  Their points stay unused in linePoints: cheaper than compacting the array.
                m_w.lines.erase(std::remove_if(m_w.lines.begin(), m_w.lines.end(), [](const MapLine& l)
                                { return l.cls == LineClass::Contour || l.cls == LineClass::DepthContour; }), m_w.lines.end());

                const bool sea = T.hasSea && m_seaMask.size() == T.height.size();
                float lmin = 1e30f, lmax = -1e30f, smin = 1e30f, smax = -1e30f;
                for (size_t k = 0; k < T.height.size(); ++k)
                {
                    const float e = T.height[k] / vs;
                    if (sea && m_seaMask[k]) { smin = (std::min)(smin, e); smax = (std::max)(smax, e); }
                    else                     { lmin = (std::min)(lmin, e); lmax = (std::max)(lmax, e); }
                }
                auto interval = [](float setting, float range, float lines)
                {
                    float iv = setting > 0.0f ? setting : WorldBuilder::NiceInterval(range / lines);
                    if (range / iv > 400.0f) iv = WorldBuilder::NiceInterval(range / 400.0f);  // a tiny manual interval cannot explode the mesh
                    return iv;
                };
                const float ivLand  = lmax > lmin ? interval(m_s.contourInterval, lmax - lmin, 25.0f) : 0.0f;
                const float ivDepth = (sea && smax > smin) ? interval(m_s.depthInterval, smax - smin, 15.0f) : 0.0f;
                if (ivLand <= 0.0f && ivDepth <= 0.0f) return;

                // Segment = two grid-edge ids (edge id = 2 * node + (0 horizontal to node + 1, 1 vertical to node + cols)).
                struct Seg { int32_t level; uint8_t depth; uint32_t e[2]; };
                std::vector<Seg> segs;
                auto above = [](float v, float L) { return v >= L; };
                for (int j = 0; j + 1 < R; ++j)
                    for (int i = 0; i + 1 < C; ++i)
                    {
                        const size_t k0 = static_cast<size_t>(j) * C + i, k1 = k0 + 1, k3 = k0 + static_cast<size_t>(C), k2 = k3 + 1;
                        const float v[4] = { T.height[k0] / vs, T.height[k1] / vs, T.height[k2] / vs, T.height[k3] / vs };
                        const float cmin = (std::min)((std::min)(v[0], v[1]), (std::min)(v[2], v[3]));
                        const float cmax = (std::max)((std::max)(v[0], v[1]), (std::max)(v[2], v[3]));
                        const uint32_t E[4] = { static_cast<uint32_t>(2 * k0), static_cast<uint32_t>(2 * k1 + 1),
                                                static_cast<uint32_t>(2 * k3), static_cast<uint32_t>(2 * k0 + 1) };   // bottom, right, top, left
                        const bool allSea = sea && m_seaMask[k0] && m_seaMask[k1] && m_seaMask[k2] && m_seaMask[k3];
                        for (int pass = 0; pass < 2; ++pass)
                        {
                            const bool depth = pass == 1;
                            const float iv = depth ? ivDepth : ivLand;
                            if (iv <= 0.0f || (depth && !allSea)) continue;
                            int lo = static_cast<int>(std::ceil(cmin / iv)), hi = static_cast<int>(std::floor(cmax / iv));
                            if (depth)    hi = (std::min)(hi, -1);              // isobaths: below sea level only
                            else if (sea) lo = (std::max)(lo, 1);               // land contours: above sea level (0 m is the coastline)
                            for (int lv = lo; lv <= hi; ++lv)
                            {
                                const float L = static_cast<float>(lv) * iv;
                                const int bits = (above(v[0], L) ? 1 : 0) | (above(v[1], L) ? 2 : 0) | (above(v[2], L) ? 4 : 0) | (above(v[3], L) ? 8 : 0);
                                if (bits == 0 || bits == 15) continue;
                                if (bits == 5 || bits == 10)
                                {
                                    // Saddle: the centre decides which pair of opposite corners is connected.
                                    const bool centreUp = (v[0] + v[1] + v[2] + v[3]) * 0.25f >= L;
                                    const bool cutV1V3 = (bits == 5) == centreUp;  // isolate corners 1 and 3, else 0 and 2
                                    if (cutV1V3) { segs.push_back({ lv, static_cast<uint8_t>(depth), { E[0], E[1] } }); segs.push_back({ lv, static_cast<uint8_t>(depth), { E[2], E[3] } }); }
                                    else         { segs.push_back({ lv, static_cast<uint8_t>(depth), { E[3], E[0] } }); segs.push_back({ lv, static_cast<uint8_t>(depth), { E[1], E[2] } }); }
                                    continue;
                                }
                                const bool a0 = (bits & 1) != 0, a1 = (bits & 2) != 0, a2 = (bits & 4) != 0, a3 = (bits & 8) != 0;
                                uint32_t ends[2]; int m = 0;
                                if (a0 != a1) ends[m++] = E[0];
                                if (a1 != a2) ends[m++] = E[1];
                                if (a3 != a2 && m < 2) ends[m++] = E[2];
                                if (a0 != a3 && m < 2) ends[m++] = E[3];
                                if (m == 2) segs.push_back({ lv, static_cast<uint8_t>(depth), { ends[0], ends[1] } });
                            }
                        }
                    }
                if (segs.empty()) return;

                // Join: every segment end keyed by (level, depth, edge); equal neighbours in the sorted list share an edge.
                struct End { uint64_t key; uint32_t ref; };                 // ref = segment * 2 + end
                std::vector<End> ends(segs.size() * 2);
                for (size_t s = 0; s < segs.size(); ++s)
                    for (int e = 0; e < 2; ++e)
                    {
                        const uint64_t lvKey = static_cast<uint64_t>(static_cast<uint32_t>(segs[s].level + (1 << 20))) << 33;
                        ends[s * 2 + e] = { lvKey | (static_cast<uint64_t>(segs[s].depth) << 32) | segs[s].e[e], static_cast<uint32_t>(s * 2 + e) };
                    }
                std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.key < b.key; });
                std::vector<int64_t> link(segs.size() * 2, -1);             // segment end -> the touching end of the next segment
                for (size_t q = 0; q + 1 < ends.size(); ++q)
                    if (ends[q].key == ends[q + 1].key) { link[ends[q].ref] = ends[q + 1].ref; link[ends[q + 1].ref] = ends[q].ref; ++q; }

                auto edgePoint = [&](uint32_t edge, float L) -> Vec2
                {
                    const size_t k = edge >> 1;
                    const bool vertical = (edge & 1u) != 0;
                    const size_t k2 = vertical ? k + static_cast<size_t>(C) : k + 1;
                    const float v0 = T.height[k] / vs, v1 = T.height[k2] / vs;
                    const float t = (std::fabs(v1 - v0) > 1e-9f) ? Clampf((L - v0) / (v1 - v0), 0.0f, 1.0f) : 0.5f;
                    const float fi = static_cast<float>(k % static_cast<size_t>(C)) + (vertical ? 0.0f : t);
                    const float fj = static_cast<float>(k / static_cast<size_t>(C)) + (vertical ? t : 0.0f);
                    return Vec2{ T.originX + fi * T.cell, T.originZ + fj * T.cell };
                };

                std::vector<uint8_t> used(segs.size(), 0);
                std::vector<uint32_t> fwd, back;                            // edge ids along the chain
                std::vector<Vec2> pts, out;
                std::vector<uint8_t> keep;
                std::vector<std::pair<size_t, size_t>> stack;
                const float tol = 0.3f * T.cell;
                for (size_t s0 = 0; s0 < segs.size(); ++s0)
                {
                    if (used[s0]) continue;
                    used[s0] = 1;
                    fwd.assign({ segs[s0].e[0], segs[s0].e[1] });
                    back.clear();
                    bool closed = false;
                    // Walk forward out of end 1, then backward out of end 0.
                    for (int dir = 0; dir < 2 && !closed; ++dir)
                    {
                        uint32_t outRef = static_cast<uint32_t>(s0 * 2 + (dir == 0 ? 1 : 0));
                        for (;;)
                        {
                            const int64_t nx = link[outRef];
                            if (nx < 0) break;
                            const size_t s = static_cast<size_t>(nx) >> 1;
                            if (s == s0) { closed = true; break; }
                            if (used[s]) break;
                            used[s] = 1;
                            const uint32_t otherEnd = static_cast<uint32_t>(nx) ^ 1u;
                            (dir == 0 ? fwd : back).push_back(segs[s].e[otherEnd & 1u]);
                            outRef = otherEnd;
                        }
                    }
                    const float L = static_cast<float>(segs[s0].level) * (segs[s0].depth ? ivDepth : ivLand);
                    pts.clear();
                    for (size_t q = back.size(); q-- > 0;) pts.push_back(edgePoint(back[q], L));
                    for (uint32_t e : fwd)                pts.push_back(edgePoint(e, L));
                    // Tiny loops / stubs (single-node bumps) are noise on a map.
                    float len = 0.0f;
                    for (size_t q = 1; q < pts.size(); ++q) len += std::sqrt((pts[q].x - pts[q - 1].x) * (pts[q].x - pts[q - 1].x) + (pts[q].z - pts[q - 1].z) * (pts[q].z - pts[q - 1].z));
                    if (len < 1.5f * T.cell) continue;
                    keep.assign(pts.size(), 0);
                    keep.front() = keep.back() = 1;
                    SimplifyMarks(pts.data(), 0, pts.size() - 1, tol * tol, keep, stack);
                    out.clear();
                    for (size_t q = 0; q < pts.size(); ++q) if (keep[q]) out.push_back(pts[q]);
                    if (closed && out.size() < 4) continue;

                    MapLine l;
                    l.cls   = segs[s0].depth ? LineClass::DepthContour : LineClass::Contour;
                    l.first = static_cast<uint32_t>(m_w.linePoints.size());
                    l.count = static_cast<uint32_t>(out.size());
                    l.value = L;
                    l.major = m_s.majorEvery > 0 && (segs[s0].level % m_s.majorEvery) == 0;
                    l.width = l.major ? m_s.majorContourWidth : m_s.contourWidth;
                    m_w.linePoints.insert(m_w.linePoints.end(), out.begin(), out.end());
                    m_w.lines.push_back(l);
                }
            }

            // ---- trees -----------------------------------------------------------------------------------------------------------
            void ScatterTrees()
            {
                Terrain& T = m_w.terrain;
                auto isForest = [](GroundClass g) { return g == GroundClass::ForestBroad || g == GroundClass::ForestNeedle || g == GroundClass::ForestMixed || g == GroundClass::Orchard; };
                size_t forestNodes = 0;
                for (GroundClass g : T.ground) forestNodes += isForest(g) ? 1 : 0;
                const float spacing = (std::max)(2.0f, m_s.forestSpacing);
                float density = (T.cell * T.cell) / (spacing * spacing);        // expected trees per grid node
                const size_t room = static_cast<size_t>((std::max)(0, m_s.maxTrees)) > m_w.trees.size() ? static_cast<size_t>(m_s.maxTrees) - m_w.trees.size() : 0;
                if (forestNodes && static_cast<double>(forestNodes) * density > static_cast<double>(room))
                    density = static_cast<float>(static_cast<double>(room) / static_cast<double>(forestNodes));
                if (forestNodes && density > 0.0f)
                    for (int j = 0; j < T.rows; ++j)
                        for (int i = 0; i < T.cols; ++i)
                        {
                            const GroundClass g = T.ground[static_cast<size_t>(j) * T.cols + i];
                            if (!isForest(g)) continue;
                            const uint32_t key = static_cast<uint32_t>(j) * 73856093u ^ static_cast<uint32_t>(i) * 19349663u;
                            int count = static_cast<int>(density);
                            if (Hash01(key, 1, m_s.seed) < density - static_cast<float>(count)) ++count;
                            for (int k = 0; k < count && m_w.trees.size() < static_cast<size_t>(m_s.maxTrees); ++k)
                            {
                                TreeInstance tr;
                                tr.x = T.originX + (static_cast<float>(i) + Hash01(key, 10 + k, m_s.seed) - 0.5f) * T.cell;
                                tr.z = T.originZ + (static_cast<float>(j) + Hash01(key, 20 + k, m_s.seed) - 0.5f) * T.cell;
                                const float r = Hash01(key, 30 + k, m_s.seed);
                                if (g == GroundClass::Orchard)    { tr.kind = TreeKind::Broadleaf; tr.height = 4.0f + 2.0f * r; tr.radius = 2.0f; }
                                else if (g == GroundClass::ForestNeedle || (g == GroundClass::ForestMixed && r < 0.5f))
                                                                  { tr.kind = TreeKind::Needle; tr.height = 15.0f + 13.0f * r; tr.radius = tr.height * 0.22f; }
                                else                              { tr.kind = TreeKind::Broadleaf; tr.height = 12.0f + 10.0f * r; tr.radius = tr.height * 0.32f; }
                                m_w.trees.push_back(tr);
                            }
                        }
                for (TreeInstance& tr : m_w.trees) { tr.y = T.HeightAt(tr.x, tr.z); Grow({ tr.x, tr.z }); }
            }

            void PlaceBuilding(PendingBuilding& pb)
            {
                // A building on a slope stands on its LOWEST corner so no wall floats; the uphill side sinks into the ground.
                float base = (std::numeric_limits<float>::max)();
                for (size_t r = 0; r < pb.rings.size(); ++r)
                    if (pb.outer[r]) for (const Vec2& p : pb.rings[r]) base = (std::min)(base, m_w.terrain.HeightAt(p.x, p.z));
                pb.b.baseY = base == (std::numeric_limits<float>::max)() ? 0.0f : base;
                pb.b.ringFirst = static_cast<uint32_t>(m_w.rings.size());
                for (size_t r = 0; r < pb.rings.size(); ++r)
                {
                    Ring ring;
                    ring.first = static_cast<uint32_t>(m_w.areaPoints.size());
                    ring.count = static_cast<uint32_t>(pb.rings[r].size());
                    ring.outer = pb.outer[r] != 0;
                    m_w.areaPoints.insert(m_w.areaPoints.end(), pb.rings[r].begin(), pb.rings[r].end());
                    m_w.rings.push_back(ring);
                }
                pb.b.ringCount = static_cast<uint32_t>(pb.rings.size());
                m_w.buildings.push_back(pb.b);
            }

            // ---- meshes ----------------------------------------------------------------------------------------------------------
            uint32_t TerrainColour(int i, int j) const
            {
                const Terrain& T = m_w.terrain;
                const size_t k = static_cast<size_t>(j) * T.cols + i;
                const GroundClass g = T.ground[k];
                uint32_t c = m_w.groundRgba[static_cast<int>(g)];
                if (g == GroundClass::Sea)
                {
                    // Seabed: sand in the shallows darkening to deep blue-grey (seen in 2D maps and through shallow water).
                    const float depth = (T.seaLevel - T.height[k]) / (T.verticalScale > 0.0f ? T.verticalScale : 1.0f);
                    c = MixRgba(c, Rgba(38, 58, 84), Clampf(depth / 60.0f, 0.0f, 1.0f));
                }
                else if (g != GroundClass::Water)
                {
                    const float px = T.originX + static_cast<float>(i) * T.cell, pz = T.originZ + static_cast<float>(j) * T.cell;
                    float nx, ny, nz;
                    T.NormalAt(px, pz, nx, ny, nz);
                    const float slopeDeg = std::acos(Clampf(ny, -1.0f, 1.0f)) * 180.0f / kPiF;
                    if (slopeDeg > m_s.rockSlopeDeg) c = MixRgba(c, m_w.groundRgba[static_cast<int>(GroundClass::Rock)], Clampf((slopeDeg - m_s.rockSlopeDeg) / 10.0f, 0.0f, 1.0f));
                    const float vs = m_s.verticalScale > 0.0f ? m_s.verticalScale : 1.0f;
                    const float ele = T.height[k] / vs;
                    if (ele > m_s.snowLine && slopeDeg < 50.0f) c = MixRgba(c, Rgba(240, 244, 248), Clampf((ele - m_s.snowLine) / 150.0f, 0.0f, 1.0f));
                    c = ShadeRgba(c, 0.95f + 0.1f * Hash01(static_cast<uint32_t>(i), static_cast<uint32_t>(j), m_s.seed));   // faint texture
                }
                return c;
            }

            // Final per-node display colour, computed once and shared by the terrain mesh, the vector bridge and 2D maps.
            void ColourTerrain()
            {
                Terrain& T = m_w.terrain;
                T.rgba.resize(T.height.size());
                for (int j = 0; j < T.rows; ++j)
                    for (int i = 0; i < T.cols; ++i) T.rgba[static_cast<size_t>(j) * T.cols + i] = TerrainColour(i, j);
            }

            void BuildTerrainMesh(ChunkSet& cs)
            {
                const Terrain& T = m_w.terrain;
                const int cpt = (std::max)(1, static_cast<int>(std::lround(m_s.tileSize / T.cell)));       // cells per tile side
                for (int tj = 0; tj < T.rows - 1; tj += cpt)
                    for (int ti = 0; ti < T.cols - 1; ti += cpt)
                    {
                        const int i1 = (std::min)(ti + cpt, T.cols - 1), j1 = (std::min)(tj + cpt, T.rows - 1);
                        const float cx = T.originX + (static_cast<float>(ti + i1) * 0.5f) * T.cell;
                        const float cz = T.originZ + (static_cast<float>(tj + j1) * 0.5f) * T.cell;
                        MeshChunk& ch = cs.Get(MeshLayer::Terrain, cx, cz);
                        const uint32_t base = static_cast<uint32_t>(ch.verts.size());
                        const int w = i1 - ti + 1;
                        for (int j = tj; j <= j1; ++j)
                            for (int i = ti; i <= i1; ++i)
                            {
                                const float px = T.originX + static_cast<float>(i) * T.cell, pz = T.originZ + static_cast<float>(j) * T.cell;
                                MeshVertex v;
                                v.x = px; v.y = T.height[static_cast<size_t>(j) * T.cols + i]; v.z = pz;
                                T.NormalAt(px, pz, v.nx, v.ny, v.nz);          // smooth normals: terrain is the one curved surface
                                v.rgba = T.rgba[static_cast<size_t>(j) * T.cols + i];
                                ch.verts.push_back(v);
                            }
                        for (int j = 0; j < j1 - tj; ++j)
                            for (int i = 0; i < i1 - ti; ++i)
                            {
                                const uint32_t v00 = base + static_cast<uint32_t>(j * w + i), v10 = v00 + 1;
                                const uint32_t v01 = v00 + static_cast<uint32_t>(w), v11 = v01 + 1;
                                // (v00, v01, v10) and (v10, v01, v11): cross(b - a, c - a) points up (+y).
                                const uint32_t idx[6] = { v00, v01, v10, v10, v01, v11 };
                                ch.indices.insert(ch.indices.end(), idx, idx + 6);
                            }
                    }
            }

            // Animated water surface (MeshLayer::Water): one indexed grid per terrain tile covering every cell that touches water.
            // Vertices are shared (smooth normals) and remember their terrain node in nodeIndex, so OSMWorld::AnimateWaterChunk can
            // move them each frame without any search.  Positions / normals / colours are filled by the animation.
            void BuildWaterMesh(ChunkSet& cs)
            {
                const Terrain& T = m_w.terrain;
                if (T.surfaceKind.size() != T.height.size()) return;
                auto wet = [&](size_t k) { return T.surfaceKind[k] != 0 && T.shoreDist[k] > 0.0f; };
                const int cpt = (std::max)(1, static_cast<int>(std::lround(m_s.tileSize / T.cell)));
                std::vector<uint32_t> local;                                // tile node -> chunk vertex (+1; 0 = not emitted yet)
                for (int tj = 0; tj < T.rows - 1; tj += cpt)
                    for (int ti = 0; ti < T.cols - 1; ti += cpt)
                    {
                        const int i1 = (std::min)(ti + cpt, T.cols - 1), j1 = (std::min)(tj + cpt, T.rows - 1);
                        const int w = i1 - ti + 1;
                        local.assign(static_cast<size_t>(w) * static_cast<size_t>(j1 - tj + 1), 0);
                        MeshChunk* ch = nullptr;                            // created on the first wet cell only
                        auto vert = [&](int i, int j) -> uint32_t
                        {
                            uint32_t& slot = local[static_cast<size_t>(j - tj) * w + (i - ti)];
                            if (!slot)
                            {
                                const size_t k = static_cast<size_t>(j) * T.cols + i;
                                MeshVertex v{};
                                v.x = T.originX + static_cast<float>(i) * T.cell; v.z = T.originZ + static_cast<float>(j) * T.cell;
                                v.y = T.waterLevel[k]; v.ny = 1.0f; v.rgba = 0xFFFFFFFFu;
                                ch->verts.push_back(v);
                                ch->nodeIndex.push_back(static_cast<uint32_t>(k));
                                slot = static_cast<uint32_t>(ch->verts.size());
                            }
                            return slot - 1;
                        };
                        for (int j = tj; j < j1; ++j)
                            for (int i = ti; i < i1; ++i)
                            {
                                const size_t k00 = static_cast<size_t>(j) * T.cols + i, k10 = k00 + 1;
                                const size_t k01 = k00 + static_cast<size_t>(T.cols), k11 = k01 + 1;
                                if (!wet(k00) && !wet(k10) && !wet(k01) && !wet(k11)) continue;
                                // A cell touching water has all four corners wet or bank nodes (ComputeWater's 8-neighbour rule).
                                if (!T.surfaceKind[k00] || !T.surfaceKind[k10] || !T.surfaceKind[k01] || !T.surfaceKind[k11]) continue;
                                if (!ch)
                                {
                                    const float cx = T.originX + (static_cast<float>(ti + i1) * 0.5f) * T.cell;
                                    const float cz = T.originZ + (static_cast<float>(tj + j1) * 0.5f) * T.cell;
                                    ch = &cs.Get(MeshLayer::Water, cx, cz);
                                }
                                const uint32_t v00 = vert(i, j), v10 = vert(i + 1, j), v01 = vert(i, j + 1), v11 = vert(i + 1, j + 1);
                                const uint32_t idx[6] = { v00, v01, v10, v10, v01, v11 };     // same winding as the terrain (up)
                                ch->indices.insert(ch->indices.end(), idx, idx + 6);
                            }
                    }
            }

            // Draped ribbon along a line: resampled at the terrain spacing so it follows hills; bridges span straight with a hump.
            // rgbaOverride != 0 replaces the class colour (index contours); onWater lays the ribbon flat at sea level + lift (isobaths).
            void BuildRibbon(ChunkSet& cs, const MapLine& l, MeshLayer layer, float lift, std::vector<Vec2>& rs, std::vector<float>& dist,
                             uint32_t rgbaOverride = 0, bool onWater = false)
            {
                const Terrain& T = m_w.terrain;
                const Vec2* p = &m_w.linePoints[l.first];
                rs.clear(); dist.clear();
                const float step = (std::max)(2.0f, T.cell);
                float acc = 0.0f;
                for (uint32_t i = 0; i + 1 < l.count; ++i)
                {
                    const float dx = p[i + 1].x - p[i].x, dz = p[i + 1].z - p[i].z;
                    const float len = std::sqrt(dx * dx + dz * dz);
                    const int n = l.bridge ? 1 : (std::max)(1, static_cast<int>(std::ceil(len / step)));
                    for (int k = 0; k < n; ++k)
                    {
                        const float u = static_cast<float>(k) / static_cast<float>(n);
                        rs.push_back({ p[i].x + dx * u, p[i].z + dz * u });
                        dist.push_back(acc + len * u);
                    }
                    acc += len;
                }
                rs.push_back(p[l.count - 1]);
                dist.push_back(acc);
                if (rs.size() < 2 || acc < 0.01f) return;

                const float hw = l.width * 0.5f;
                const uint32_t rgba = rgbaOverride ? rgbaOverride : m_w.lineRgba[static_cast<int>(l.cls)];
                const float y0 = T.HeightAt(rs.front().x, rs.front().z), y1 = T.HeightAt(rs.back().x, rs.back().z);
                const float zl = lift + 0.002f * static_cast<float>(l.zOrder < 0 ? 0 : l.zOrder);      // higher z_order sits a hair above

                auto heightAt = [&](size_t i)
                {
                    if (onWater) return T.seaLevel + zl;
                    const float g = T.HeightAt(rs[i].x, rs[i].z) + zl;
                    if (!l.bridge) return g;
                    // Bridge deck: straight between the abutments, raised by its layer in the middle with short ramps at the ends.
                    const float u = dist[i] / acc;
                    const float hump = Clampf((std::min)(u, 1.0f - u) * 6.0f, 0.0f, 1.0f) * m_s.bridgeClearance * static_cast<float>((std::max)(1, static_cast<int>(l.layer)));
                    return (std::max)(g, y0 + (y1 - y0) * u + zl + hump);
                };

                // Offsets: averaged tangent per point, mitred (clamped) so the ribbon keeps its width round bends.
                V3 prevL{}, prevR{};
                for (size_t i = 0; i < rs.size(); ++i)
                {
                    const Vec2 a = rs[i > 0 ? i - 1 : 0], b = rs[i + 1 < rs.size() ? i + 1 : i];
                    float tx = b.x - a.x, tz = b.z - a.z;
                    const float tl = std::sqrt(tx * tx + tz * tz);
                    if (tl < 1e-6f) continue;
                    tx /= tl; tz /= tl;
                    float miter = 1.0f;
                    if (i > 0 && i + 1 < rs.size())
                    {
                        float sx = rs[i].x - rs[i - 1].x, sz = rs[i].z - rs[i - 1].z;
                        const float sl = std::sqrt(sx * sx + sz * sz);
                        if (sl > 1e-6f) { sx /= sl; sz /= sl; miter = 1.0f / Clampf(sx * tx + sz * tz, 0.5f, 1.0f); }
                    }
                    const float rx = tz * hw * miter, rz = -tx * hw * miter;       // right-hand perpendicular
                    const float y = heightAt(i);
                    const V3 L{ rs[i].x - rx, y, rs[i].z - rz }, R{ rs[i].x + rx, y, rs[i].z + rz };
                    if (i > 0)
                    {
                        MeshChunk& ch = cs.Get(layer, rs[i].x, rs[i].z);
                        ChunkSet::Quad(ch, prevL, prevR, R, L, V3{ 0.0f, 1.0f, 0.0f }, rgba);
                    }
                    prevL = L; prevR = R;
                }
            }

            // Barriers: thin vertical walls, both faces emitted so they show from either side.
            void BuildBarrier(ChunkSet& cs, const MapLine& l)
            {
                const Terrain& T = m_w.terrain;
                const Vec2* p = &m_w.linePoints[l.first];
                const float h = BarrierHeight(l.cls);
                const uint32_t rgba = m_w.lineRgba[static_cast<int>(l.cls)];
                for (uint32_t i = 0; i + 1 < l.count; ++i)
                {
                    const Vec2 a = p[i], b = p[i + 1];
                    const float dx = b.x - a.x, dz = b.z - a.z;
                    if (dx * dx + dz * dz < 1e-6f) continue;
                    const float ya = T.HeightAt(a.x, a.z), yb = T.HeightAt(b.x, b.z);
                    const V3 A0{ a.x, ya, a.z }, B0{ b.x, yb, b.z }, B1{ b.x, yb + h, b.z }, A1{ a.x, ya + h, a.z };
                    MeshChunk& ch = cs.Get(MeshLayer::Barriers, (a.x + b.x) * 0.5f, (a.z + b.z) * 0.5f);
                    ChunkSet::Quad(ch, A0, B0, B1, A1, V3{ dz, 0.0f, -dx }, rgba);
                    ChunkSet::Quad(ch, A0, A1, B1, B0, V3{ -dz, 0.0f, dx }, ShadeRgba(rgba, 0.92f));
                }
            }

            // ---- buildings and roofs -------------------------------------------------------------------------------------------
            // Walls are one quad per footprint edge.  Roofs follow OSM Simple 3D Buildings:
            //   * quad forms (gabled, hipped, half-hipped, skillion, gambrel, mansard, saltbox, round) are laid out in a bilinear
            //     (s, t) frame over the footprint's four corners (or its minimum box when the footprint is nearly rectangular):
            //     s runs along the ridge, t across it; every vertex is (s, t, profile) with profile 0 at the eaves, 1 at the top;
            //   * radial forms (pyramidal, cone, dome, onion) are surfaces of revolution scaled to any star-shaped footprint;
            //   * InsetHipped is a sloped band round any simple footprint with a flat top (the fallback for awkward outlines);
            //   * flat roofs get a parapet and rooftop plant when ImportSettings::roofDetails is on.
            // Pitched roofs overhang the walls (eaves continue the slope down and out); gable ends are walls in the wall colour.
            void BuildBuildingMesh(ChunkSet& cs, const Building& b, std::vector<Vec2>& poly, std::vector<uint32_t>& tris)
            {
                // Tile by the centroid of the first outer ring.
                const Ring& r0 = m_w.rings[b.ringFirst];
                float cx = 0.0f, cz = 0.0f;
                for (uint32_t i = 0; i < r0.count; ++i) { cx += m_w.areaPoints[r0.first + i].x; cz += m_w.areaPoints[r0.first + i].z; }
                cx /= static_cast<float>(r0.count); cz /= static_cast<float>(r0.count);
                const float yb = b.baseY + b.minHeight, yt = b.baseY + b.height;

                // Both chunks are created BEFORE references are taken: a Get that creates a chunk may reallocate the chunk vector.
                cs.Get(MeshLayer::Buildings, cx, cz);
                cs.Get(MeshLayer::Roofs, cx, cz);
                MeshChunk& wall = cs.Get(MeshLayer::Buildings, cx, cz);
                MeshChunk& roof = cs.Get(MeshLayer::Roofs, cx, cz);

                // Walls: one quad per edge.  Outer rings are CCW and holes CW, so (dz, 0, -dx) always faces out of the solid.
                uint32_t outerRings = 0;
                for (uint32_t r = 0; r < b.ringCount; ++r)
                {
                    const Ring& ring = m_w.rings[b.ringFirst + r];
                    outerRings += ring.outer ? 1u : 0u;
                    const Vec2* p = &m_w.areaPoints[ring.first];
                    for (uint32_t i = 0; i < ring.count; ++i)
                    {
                        const Vec2 a = p[i], c = p[(i + 1) % ring.count];
                        const float dx = c.x - a.x, dz = c.z - a.z;
                        ChunkSet::Quad(wall, V3{ a.x, yb, a.z }, V3{ c.x, yb, c.z }, V3{ c.x, yt, c.z }, V3{ a.x, yt, a.z }, V3{ dz, 0.0f, -dx }, b.wallRgba);
                    }
                }
                // Shaped roofs need one simple outline (no courtyards, no multi-part outlines); everything else is flat.
                if (b.roof != RoofShape::Flat && b.roofHeight > 0.05f && b.ringCount == 1 && outerRings == 1 && r0.count >= 3 &&
                    BuildShapedRoof(wall, roof, b, yt))
                    return;
                BuildFlatRoof(wall, roof, b, yt, poly, tris);
            }

            // Area centroid of a simple ring (falls back to the vertex mean for degenerate rings).
            static Vec2 RingCentroid(const Vec2* p, size_t n)
            {
                double a = 0.0, x = 0.0, z = 0.0;
                for (size_t i = 0, j = n - 1; i < n; j = i++)
                {
                    const double cr = static_cast<double>(p[j].x) * p[i].z - static_cast<double>(p[i].x) * p[j].z;
                    a += cr; x += (p[j].x + p[i].x) * cr; z += (p[j].z + p[i].z) * cr;
                }
                if (std::fabs(a) < 1e-9)
                {
                    Vec2 m{};
                    for (size_t i = 0; i < n; ++i) { m.x += p[i].x; m.z += p[i].z; }
                    return Vec2{ m.x / static_cast<float>(n), m.z / static_cast<float>(n) };
                }
                return Vec2{ static_cast<float>(x / (3.0 * a)), static_cast<float>(z / (3.0 * a)) };
            }

            // Four CCW corners for a quad roof: the footprint itself when it is a convex quadrilateral, else its minimum box when
            // the footprint fills at least 82 % of it (L-shapes, courtyards and round towers do not fit).
            static bool FitQuad(const Vec2* p, size_t n, Vec2 q[4])
            {
                if (n == 4)
                {
                    bool convex = true;
                    for (size_t i = 0; i < 4 && convex; ++i) convex = Area2(p[i], p[(i + 1) % 4], p[(i + 2) % 4]) > 1e-4f;
                    if (convex) { for (int i = 0; i < 4; ++i) q[i] = p[i]; return true; }
                }
                float ang = 0.0f, len = 0.0f, wid = 0.0f;
                Vec2 c{};
                OrientedBox(p, n, ang, len, wid, &c);
                if (wid < 1.0f || std::fabs(SignedArea(p, n)) < 0.82f * len * wid) return false;
                const float ux = std::cos(ang), uz = std::sin(ang), vx = -uz, vz = ux;     // v = left of u: q0..q3 is CCW
                const float hl = 0.5f * len, hw = 0.5f * wid;
                q[0] = Vec2{ c.x - ux * hl - vx * hw, c.z - uz * hl - vz * hw };
                q[1] = Vec2{ c.x + ux * hl - vx * hw, c.z + uz * hl - vz * hw };
                q[2] = Vec2{ c.x + ux * hl + vx * hw, c.z + uz * hl + vz * hw };
                q[3] = Vec2{ c.x - ux * hl + vx * hw, c.z - uz * hl + vz * hw };
                return true;
            }

            // A small box (chimney, rooftop plant, stair tower): four sides + a top.  (ux, uz) is a unit axis of the box.
            static void Box(MeshChunk& ch, const Vec2& c, float ux, float uz, float hu, float hv, float y0, float y1, uint32_t side, uint32_t top)
            {
                const float vx = -uz, vz = ux;
                const Vec2 k[4] = { { c.x - ux * hu - vx * hv, c.z - uz * hu - vz * hv }, { c.x + ux * hu - vx * hv, c.z + uz * hu - vz * hv },
                                    { c.x + ux * hu + vx * hv, c.z + uz * hu + vz * hv }, { c.x - ux * hu + vx * hv, c.z - uz * hu + vz * hv } };
                for (int i = 0; i < 4; ++i)
                {
                    const Vec2 a = k[i], b = k[(i + 1) % 4];
                    ChunkSet::Quad(ch, V3{ a.x, y0, a.z }, V3{ b.x, y0, b.z }, V3{ b.x, y1, b.z }, V3{ a.x, y1, a.z }, V3{ b.z - a.z, 0.0f, a.x - b.x },
                                   ShadeRgba(side, (i & 1) ? 0.9f : 1.0f));
                }
                ChunkSet::Quad(ch, V3{ k[0].x, y1, k[0].z }, V3{ k[1].x, y1, k[1].z }, V3{ k[2].x, y1, k[2].z }, V3{ k[3].x, y1, k[3].z }, V3{ 0.0f, 1.0f, 0.0f }, top);
            }

            // Builds b.roof (with fallbacks) over the single outline of `b`.  Returns false when only a flat roof fits.
            bool BuildShapedRoof(MeshChunk& wall, MeshChunk& roof, const Building& b, float yt)
            {
                const Ring& r0 = m_w.rings[b.ringFirst];
                const Vec2* p = &m_w.areaPoints[r0.first];
                const size_t n = r0.count;
                RoofShape shape = b.roof;
                switch (shape)
                {
                    case RoofShape::Gabled: case RoofShape::Hipped: case RoofShape::HalfHipped: case RoofShape::Skillion:
                    case RoofShape::Gambrel: case RoofShape::Mansard: case RoofShape::Saltbox: case RoofShape::Round:
                    {
                        Vec2 q[4];
                        if (FitQuad(p, n, q)) { QuadRoof(wall, roof, b, shape, q, yt); return true; }
                        shape = RoofShape::InsetHipped;
                        break;
                    }
                    case RoofShape::Pyramidal: case RoofShape::Cone: case RoofShape::Dome: case RoofShape::Onion:
                    {
                        // Radial forms need every footprint corner visible from the centroid (star-shaped), and a sane corner count.
                        const Vec2 c = RingCentroid(p, n);
                        bool star = n <= 96;
                        for (size_t i = 0; i < n && star; ++i) star = Area2(c, p[i], p[(i + 1) % n]) > 1e-4f;
                        if (star) { RadialRoof(roof, b, shape, p, n, c, yt); return true; }
                        shape = RoofShape::InsetHipped;
                        break;
                    }
                    default: break;
                }
                return InsetRoof(roof, b, p, n, yt);
            }

            // Quad roof forms in the bilinear (s, t) frame.  See BuildBuildingMesh for the conventions.
            void QuadRoof(MeshChunk& wall, MeshChunk& roof, const Building& b, RoofShape shape, const Vec2 qIn[4], float yt)
            {
                Vec2 Q[4] = { qIn[0], qIn[1], qIn[2], qIn[3] };
                auto rotate = [&](int k) { Vec2 t[4]; for (int i = 0; i < 4; ++i) t[i] = Q[(i + k) % 4]; for (int i = 0; i < 4; ++i) Q[i] = t[i]; };
                auto dist = [](const Vec2& a, const Vec2& c) { return std::sqrt((c.x - a.x) * (c.x - a.x) + (c.z - a.z) * (c.z - a.z)); };
                const uint32_t idKey = static_cast<uint32_t>(b.osmId) ^ static_cast<uint32_t>(b.osmId >> 32);
                const bool hasDir = b.roofDirectionDeg >= 0.0f;
                const float ddx = hasDir ? std::sin(b.roofDirectionDeg * kPiF / 180.0f) : 0.0f;    // downslope direction (x east)
                const float ddz = hasDir ? std::cos(b.roofDirectionDeg * kPiF / 180.0f) : 0.0f;    //                     (z north)

                // Ridge axis = Q0 -> Q1.  roof:direction gives the slope, so the ridge is the side most perpendicular to it;
                // otherwise the ridge follows the long side (roof:orientation=across turns it).
                bool along01;
                if (hasDir)
                {
                    const float l01 = (std::max)(1e-4f, dist(Q[0], Q[1])), l12 = (std::max)(1e-4f, dist(Q[1], Q[2]));
                    const float a01 = std::fabs(((Q[1].x - Q[0].x) * ddx + (Q[1].z - Q[0].z) * ddz) / l01);
                    const float a12 = std::fabs(((Q[2].x - Q[1].x) * ddx + (Q[2].z - Q[1].z) * ddz) / l12);
                    along01 = a01 <= a12;
                }
                else
                {
                    along01 = dist(Q[0], Q[1]) + dist(Q[3], Q[2]) >= dist(Q[1], Q[2]) + dist(Q[0], Q[3]);
                    if (b.roofAcross) along01 = !along01;
                }
                if (!along01) rotate(1);
                // One-sided forms: the low eave (t = 1) faces roof:direction (or a side picked per building).
                if (shape == RoofShape::Skillion || shape == RoofShape::Saltbox)
                {
                    const bool flip = hasDir ? ((Q[3].x - Q[0].x) * ddx + (Q[3].z - Q[0].z) * ddz) < 0.0f
                                             : Hash01(idKey, 53, m_s.seed) < 0.5f;
                    if (flip) rotate(2);
                }

                const float len = 0.5f * (dist(Q[0], Q[1]) + dist(Q[3], Q[2]));
                const float wid = 0.5f * (dist(Q[0], Q[3]) + dist(Q[1], Q[2]));
                if (len < 0.5f || wid < 0.5f) return;
                const float rh = b.roofHeight, ov = b.overhang;
                const float os = ov / len, ot = ov / wid;
                const float slope = rh / ((shape == RoofShape::Skillion ? 1.0f : 0.5f) * wid);   // rise per metre across the slope
                const uint32_t rc = b.roofRgba;
                const V3 up{ 0.0f, 1.0f, 0.0f };

                auto at = [&](float s, float t, float& x, float& z)          // bilinear frame (extrapolates for the eaves)
                {
                    x = (1 - s) * (1 - t) * Q[0].x + s * (1 - t) * Q[1].x + s * t * Q[2].x + (1 - s) * t * Q[3].x;
                    z = (1 - s) * (1 - t) * Q[0].z + s * (1 - t) * Q[1].z + s * t * Q[2].z + (1 - s) * t * Q[3].z;
                };
                // Roof vertex: boundary vertices move out by the overhang; eave vertices (profile 0) also drop with the slope.
                auto P = [&](float s, float t, float prof) -> V3
                {
                    float se = s, te = t, y = yt + rh * prof;
                    if (ov > 0.0f)
                    {
                        if (s <= 0.0f) se = -os; else if (s >= 1.0f) se = 1.0f + os;
                        if (t <= 0.0f) te = -ot; else if (t >= 1.0f) te = 1.0f + ot;
                        if (prof <= 0.0f && (se != s || te != t)) y -= ov * slope;
                    }
                    V3 v{ 0.0f, y, 0.0f };
                    at(se, te, v.x, v.z);
                    return v;
                };
                // Wall vertex (gable ends): on the wall line, no overhang.
                auto W = [&](float s, float t, float prof) -> V3 { V3 v{ 0.0f, yt + rh * prof, 0.0f }; at(s, t, v.x, v.z); return v; };
                auto quad = [&](const V3& a, const V3& c, const V3& d, const V3& e) { ChunkSet::Quad(roof, a, c, d, e, up, rc); };
                auto tri  = [&](const V3& a, const V3& c, const V3& d) { ChunkSet::Tri(roof, a, c, d, up, rc); };
                const V3 outS0{ Q[0].x - Q[1].x, 0.0f, Q[0].z - Q[1].z }, outS1{ Q[1].x - Q[0].x, 0.0f, Q[1].z - Q[0].z };   // gable-end normals
                const V3 outT0{ Q[0].x - Q[3].x, 0.0f, Q[0].z - Q[3].z };
                // Convex gable-end wall polygon at s (fan from the first vertex).
                auto gable = [&](float s, const float* ts, const float* profs, int count)
                {
                    const V3 hint = s <= 0.0f ? outS0 : outS1;
                    const V3 a = W(s, ts[0], profs[0]);
                    for (int i = 1; i + 1 < count; ++i) ChunkSet::Tri(wall, a, W(s, ts[i], profs[i]), W(s, ts[i + 1], profs[i + 1]), hint, b.wallRgba);
                };
                // Profile across the roof (t -> height fraction) as knots; used by the extruded forms (gabled, saltbox, gambrel, round).
                auto extrude = [&](const float* ts, const float* profs, int count)
                {
                    for (int i = 0; i + 1 < count; ++i) quad(P(0, ts[i], profs[i]), P(1, ts[i], profs[i]), P(1, ts[i + 1], profs[i + 1]), P(0, ts[i + 1], profs[i + 1]));
                    gable(0.0f, ts, profs, count);
                    gable(1.0f, ts, profs, count);
                };

                float ridgeT = 0.5f;                                        // for the chimney
                switch (shape)
                {
                    case RoofShape::Gabled:
                    case RoofShape::Saltbox:
                    {
                        // Saltbox: ridge nearer the front, long rear slope.
                        ridgeT = shape == RoofShape::Saltbox ? 0.35f : 0.5f;
                        const float ts[3] = { 0.0f, ridgeT, 1.0f }, pf[3] = { 0.0f, 1.0f, 0.0f };
                        extrude(ts, pf, 3);
                        break;
                    }
                    case RoofShape::Gambrel:
                    {
                        // Barn roof: steep lower slopes, shallow upper slopes.
                        const float ts[5] = { 0.0f, 0.2f, 0.5f, 0.8f, 1.0f }, pf[5] = { 0.0f, 0.62f, 1.0f, 0.62f, 0.0f };
                        extrude(ts, pf, 5);
                        break;
                    }
                    case RoofShape::Round:
                    {
                        // Barrel vault: half-sine profile in 8 strips, arched end walls.
                        float ts[9], pf[9];
                        for (int i = 0; i <= 8; ++i) { ts[i] = static_cast<float>(i) / 8.0f; pf[i] = std::sin(ts[i] * kPiF); }
                        extrude(ts, pf, 9);
                        break;
                    }
                    case RoofShape::Skillion:
                    {
                        // Single plane falling from t = 0 to t = 1; the high side and the two ends are walls.
                        quad(P(0, 0, 1), P(1, 0, 1), P(1, 1, 0), P(0, 1, 0));
                        ChunkSet::Quad(wall, W(0, 0, 0), W(1, 0, 0), W(1, 0, 1), W(0, 0, 1), outT0, b.wallRgba);
                        const float ts[3] = { 0.0f, 1.0f, 0.0f }, pf[3] = { 0.0f, 0.0f, 1.0f };
                        gable(0.0f, ts, pf, 3);
                        gable(1.0f, ts, pf, 3);
                        ridgeT = -1.0f;
                        break;
                    }
                    case RoofShape::Hipped:
                    {
                        // Hips at the same pitch as the main slopes: the ridge stops (wid / 2) short of each end.
                        const float a = (std::min)(0.5f, 0.5f * wid / len);
                        if (a >= 0.499f)                                    // square plan: a pyramid
                        {
                            const V3 apex = P(0.5f, 0.5f, 1.0f);
                            tri(P(0, 0, 0), P(1, 0, 0), apex); tri(P(1, 0, 0), P(1, 1, 0), apex);
                            tri(P(1, 1, 0), P(0, 1, 0), apex); tri(P(0, 1, 0), P(0, 0, 0), apex);
                            ridgeT = -1.0f;
                            break;
                        }
                        quad(P(0, 0, 0), P(1, 0, 0), P(1 - a, 0.5f, 1), P(a, 0.5f, 1));
                        quad(P(1, 1, 0), P(0, 1, 0), P(a, 0.5f, 1), P(1 - a, 0.5f, 1));
                        tri(P(0, 1, 0), P(0, 0, 0), P(a, 0.5f, 1));
                        tri(P(1, 0, 0), P(1, 1, 0), P(1 - a, 0.5f, 1));
                        break;
                    }
                    case RoofShape::HalfHipped:
                    {
                        // Gable walls up to 60 % of the roof height, small hips above them.
                        const float tf = 0.3f, hc = 0.6f, a = (std::min)(0.45f, (0.5f - tf) * wid / len);
                        const V3 f[6] = { P(0, 0, 0), P(1, 0, 0), P(1, tf, hc), P(1 - a, 0.5f, 1), P(a, 0.5f, 1), P(0, tf, hc) };
                        const V3 k[6] = { P(1, 1, 0), P(0, 1, 0), P(0, 1 - tf, hc), P(a, 0.5f, 1), P(1 - a, 0.5f, 1), P(1, 1 - tf, hc) };
                        for (int i = 1; i + 1 < 6; ++i) { tri(f[0], f[i], f[i + 1]); tri(k[0], k[i], k[i + 1]); }
                        tri(P(0, 1 - tf, hc), P(0, tf, hc), P(a, 0.5f, 1));
                        tri(P(1, tf, hc), P(1, 1 - tf, hc), P(1 - a, 0.5f, 1));
                        const float ts[4] = { 0.0f, tf, 1.0f - tf, 1.0f }, pf[4] = { 0.0f, hc, hc, 0.0f };
                        gable(0.0f, ts, pf, 4);
                        gable(1.0f, ts, pf, 4);
                        break;
                    }
                    case RoofShape::Mansard:
                    {
                        // Steep lower band on all four sides up to 75 %, then a shallow hipped cap.
                        const float m = 0.18f, ms = (std::min)(0.4f, m * wid / len), hc = 0.75f;
                        const V3 O[4] = { P(0, 0, 0), P(1, 0, 0), P(1, 1, 0), P(0, 1, 0) };
                        const V3 I[4] = { P(ms, m, hc), P(1 - ms, m, hc), P(1 - ms, 1 - m, hc), P(ms, 1 - m, hc) };
                        for (int i = 0; i < 4; ++i) quad(O[i], O[(i + 1) % 4], I[(i + 1) % 4], I[i]);
                        const float aU = (std::min)(0.5f, ms + (0.5f - m) * wid / len);
                        const V3 R0 = P(aU, 0.5f, 1), R1 = P(1 - aU, 0.5f, 1);
                        quad(I[0], I[1], R1, R0);
                        quad(I[2], I[3], R0, R1);
                        tri(I[3], I[0], R0);
                        tri(I[1], I[2], R1);
                        ridgeT = -1.0f;
                        break;
                    }
                    default: break;
                }

                // Chimney on smaller ridged houses: brick stack through the front slope, rising a little above it.
                if (m_s.roofDetails && ridgeT > 0.0f && len * wid < 400.0f && Hash01(idKey, 59, m_s.seed) < 0.8f)
                {
                    const float s = Hash01(idKey, 61, m_s.seed) < 0.5f ? 0.25f : 0.75f, t = ridgeT * 0.62f;
                    const float prof = t / ridgeT;                          // front slope rises linearly to the ridge
                    float x, z;
                    at(s, t, x, z);
                    const float ux = (Q[1].x - Q[0].x) / (std::max)(1e-4f, dist(Q[0], Q[1])), uz = (Q[1].z - Q[0].z) / (std::max)(1e-4f, dist(Q[0], Q[1]));
                    const float y0 = yt + rh * prof - 0.4f, y1 = yt + rh * prof + 0.9f + 0.25f * rh;
                    Box(wall, Vec2{ x, z }, ux, uz, 0.35f, 0.35f, y0, y1, Rgba(150, 84, 64), Rgba(70, 60, 56));
                }
            }

            // Pyramidal / cone / dome / onion over a star-shaped footprint: rings of the outline scaled towards the centroid.
            void RadialRoof(MeshChunk& roof, const Building& b, RoofShape shape, const Vec2* p, size_t n, const Vec2& c, float yt)
            {
                const float rh = b.roofHeight;
                const uint32_t rc = b.roofRgba;
                // Profile knots: scale of the outline (1 = walls, 0 = apex) and height fraction.
                static const float kDomeS[7]  = { 1.0f, 0.966f, 0.866f, 0.707f, 0.5f, 0.259f, 0.0f };          // cos(15 deg steps)
                static const float kDomeY[7]  = { 0.0f, 0.259f, 0.5f, 0.707f, 0.866f, 0.966f, 1.0f };          // sin(15 deg steps)
                static const float kOnionS[9] = { 1.0f, 1.16f, 1.2f, 1.08f, 0.82f, 0.5f, 0.22f, 0.08f, 0.0f };   // bulb, then spire
                static const float kOnionY[9] = { 0.0f, 0.12f, 0.25f, 0.38f, 0.5f, 0.62f, 0.74f, 0.86f, 1.0f };
                static const float kConeS[2]  = { 1.0f, 0.0f };
                static const float kConeY[2]  = { 0.0f, 1.0f };
                const float* S = kConeS; const float* Y = kConeY; int K = 2;
                if (shape == RoofShape::Dome)       { S = kDomeS;  Y = kDomeY;  K = 7; }
                else if (shape == RoofShape::Onion) { S = kOnionS; Y = kOnionY; K = 9; }

                // Pyramidal roofs overhang: the eave ring moves out radially and drops with the slope.
                float eaveOut = 0.0f, eaveDrop = 0.0f;
                if (shape == RoofShape::Pyramidal && b.overhang > 0.0f)
                {
                    float rmean = 0.0f;
                    for (size_t i = 0; i < n; ++i) rmean += std::sqrt((p[i].x - c.x) * (p[i].x - c.x) + (p[i].z - c.z) * (p[i].z - c.z));
                    rmean /= static_cast<float>(n);
                    if (rmean > 0.5f) { eaveOut = b.overhang; eaveDrop = b.overhang * rh / rmean; }
                }
                auto ringPt = [&](size_t i, int k) -> V3
                {
                    float dx = p[i % n].x - c.x, dz = p[i % n].z - c.z;
                    float y = yt + rh * Y[k];
                    if (k == 0 && eaveOut > 0.0f)
                    {
                        const float l = (std::max)(1e-4f, std::sqrt(dx * dx + dz * dz));
                        dx += dx / l * eaveOut; dz += dz / l * eaveOut; y -= eaveDrop;
                    }
                    return V3{ c.x + dx * S[k], y, c.z + dz * S[k] };
                };
                for (int k = 0; k + 1 < K; ++k)
                    for (size_t i = 0; i < n; ++i)
                    {
                        // Outward hint: right for every face of a surface of revolution, including the under-side of an onion bulb.
                        const V3 hint{ (p[i].x + p[(i + 1) % n].x) * 0.5f - c.x, 0.0f, (p[i].z + p[(i + 1) % n].z) * 0.5f - c.z };
                        const V3 a = ringPt(i, k), d = ringPt(i + 1, k), e = ringPt(i + 1, k + 1), f = ringPt(i, k + 1);
                        if (S[k + 1] <= 0.0f) ChunkSet::Tri(roof, a, d, e, hint, rc);              // apex row
                        else                  ChunkSet::Quad(roof, a, d, e, f, hint, rc);
                    }
            }

            // Generic hipped roof for any simple outline: the outline is inset (mitred) and raised; the band between them is the
            // sloped roof and the inset ring is a flat top.  Tries smaller insets before giving up (narrow wings, sharp corners).
            bool InsetRoof(MeshChunk& roof, const Building& b, const Vec2* p, size_t n, float yt)
            {
                if (n < 3 || n > 2000) return false;
                float ang = 0.0f, len = 0.0f, wid = 0.0f;
                OrientedBox(p, n, ang, len, wid);
                const float d0 = (std::min)(0.4f * wid, 6.0f);
                if (d0 < 0.3f) return false;
                const float slope = b.roofHeight / d0;
                std::vector<Vec2> in(n), outer(n), top;
                std::vector<uint32_t> tris;
                // Inward unit miter direction (scaled so the offset is `d` from both edges) at every corner.
                std::vector<Vec2> miter(n);
                for (size_t i = 0; i < n; ++i)
                {
                    const Vec2 a = p[(i + n - 1) % n], c = p[i], e = p[(i + 1) % n];
                    float e1x = c.x - a.x, e1z = c.z - a.z, e2x = e.x - c.x, e2z = e.z - c.z;
                    const float l1 = (std::max)(1e-6f, std::sqrt(e1x * e1x + e1z * e1z)), l2 = (std::max)(1e-6f, std::sqrt(e2x * e2x + e2z * e2z));
                    e1x /= l1; e1z /= l1; e2x /= l2; e2z /= l2;
                    const float n1x = -e1z, n1z = e1x, n2x = -e2z, n2z = e2x;   // left normals = inward for a CCW outline
                    const float k = 1.0f + n1x * n2x + n1z * n2z;
                    if (k < 0.15f) return false;                            // hairpin corner: no sensible inset
                    miter[i] = Vec2{ (n1x + n2x) / k, (n1z + n2z) / k };
                }
                for (float f : { 1.0f, 0.6f, 0.35f })
                {
                    const float d = d0 * f;
                    for (size_t i = 0; i < n; ++i) in[i] = Vec2{ p[i].x + miter[i].x * d, p[i].z + miter[i].z * d };
                    // Valid when no inset edge reversed (that would mean the inset swept past a narrow part).
                    bool ok = SignedArea(in.data(), n) > 0.5f;
                    for (size_t i = 0; i < n && ok; ++i)
                    {
                        const size_t j = (i + 1) % n;
                        ok = (in[j].x - in[i].x) * (p[j].x - p[i].x) + (in[j].z - in[i].z) * (p[j].z - p[i].z) > 0.0f;
                    }
                    if (!ok) continue;
                    const float ytop = yt + slope * d;
                    const float ov = b.overhang;
                    for (size_t i = 0; i < n; ++i) outer[i] = Vec2{ p[i].x - miter[i].x * ov, p[i].z - miter[i].z * ov };
                    const float yeave = yt - slope * ov;
                    const V3 up{ 0.0f, 1.0f, 0.0f };
                    for (size_t i = 0; i < n; ++i)
                    {
                        const size_t j = (i + 1) % n;
                        ChunkSet::Quad(roof, V3{ outer[i].x, yeave, outer[i].z }, V3{ outer[j].x, yeave, outer[j].z },
                                       V3{ in[j].x, ytop, in[j].z }, V3{ in[i].x, ytop, in[i].z }, up, b.roofRgba);
                    }
                    top = in;
                    tris.clear();
                    EarClip(top, tris);
                    const uint32_t flat = ShadeRgba(b.roofRgba, 0.94f);
                    for (size_t t = 0; t + 2 < tris.size(); t += 3)
                        ChunkSet::Tri(roof, V3{ top[tris[t]].x, ytop, top[tris[t]].z }, V3{ top[tris[t + 1]].x, ytop, top[tris[t + 1]].z },
                                      V3{ top[tris[t + 2]].x, ytop, top[tris[t + 2]].z }, up, flat);
                    return true;
                }
                return false;
            }

            // Flat roof: each outer ring with the holes inside it, bridged and ear-clipped; parapets and rooftop plant on top.
            void BuildFlatRoof(MeshChunk& wall, MeshChunk& roof, const Building& b, float yt, std::vector<Vec2>& poly, std::vector<uint32_t>& tris)
            {
                const V3 up{ 0.0f, 1.0f, 0.0f };
                const uint32_t idKey = static_cast<uint32_t>(b.osmId) ^ static_cast<uint32_t>(b.osmId >> 32);
                float area = 0.0f;
                for (uint32_t r = 0; r < b.ringCount; ++r)
                {
                    const Ring& outer = m_w.rings[b.ringFirst + r];
                    area += SignedArea(&m_w.areaPoints[outer.first], outer.count);
                    if (!outer.outer || outer.count > 4000) continue;           // pathological footprints: walls only
                    poly.assign(m_w.areaPoints.begin() + outer.first, m_w.areaPoints.begin() + outer.first + outer.count);
                    std::vector<std::vector<Vec2>> holes;
                    for (uint32_t h = 0; h < b.ringCount; ++h)
                    {
                        const Ring& hole = m_w.rings[b.ringFirst + h];
                        if (hole.outer) continue;
                        if (!PointInRing(m_w.areaPoints[hole.first], &m_w.areaPoints[outer.first], outer.count)) continue;
                        holes.emplace_back(m_w.areaPoints.begin() + hole.first, m_w.areaPoints.begin() + hole.first + hole.count);
                    }
                    if (!holes.empty()) BridgeHoles(poly, holes);
                    tris.clear();
                    EarClip(poly, tris);
                    for (size_t t = 0; t + 2 < tris.size(); t += 3)
                    {
                        const Vec2 a = poly[tris[t]], c = poly[tris[t + 1]], d = poly[tris[t + 2]];
                        ChunkSet::Tri(roof, V3{ a.x, yt, a.z }, V3{ c.x, yt, c.z }, V3{ d.x, yt, d.z }, up, b.roofRgba);
                    }
                }
                if (!m_s.roofDetails || b.height - b.minHeight < 4.0f || area < 60.0f) return;

                // Parapet: a low wall round every ring (outer face in the wall colour, inner face in a darker roof colour).
                const float ph = area > 600.0f ? 1.0f : 0.6f;
                const uint32_t innerRgba = ShadeRgba(b.roofRgba, 0.8f);
                for (uint32_t r = 0; r < b.ringCount; ++r)
                {
                    const Ring& ring = m_w.rings[b.ringFirst + r];
                    if (ring.count > 64) continue;                          // detailed outlines: skip (face budget)
                    const Vec2* p = &m_w.areaPoints[ring.first];
                    for (uint32_t i = 0; i < ring.count; ++i)
                    {
                        const Vec2 a = p[i], c = p[(i + 1) % ring.count];
                        const float dx = c.x - a.x, dz = c.z - a.z;
                        const V3 A0{ a.x, yt, a.z }, C0{ c.x, yt, c.z }, C1{ c.x, yt + ph, c.z }, A1{ a.x, yt + ph, a.z };
                        ChunkSet::Quad(wall, A0, C0, C1, A1, V3{ dz, 0.0f, -dx }, ShadeRgba(b.wallRgba, 0.95f));
                        ChunkSet::Quad(roof, A0, A1, C1, C0, V3{ -dz, 0.0f, dx }, innerRgba);
                    }
                }
                // Rooftop plant (air handlers) on big roofs, plus a stair / lift housing on tall ones.  Boxes are placed at
                // hashed spots inside the main outline and dropped when any corner would fall outside it or into a courtyard.
                if (area < 350.0f) return;
                const Ring& r0 = m_w.rings[b.ringFirst];
                const Vec2* p0 = &m_w.areaPoints[r0.first];
                float ang = 0.0f, len = 0.0f, wid = 0.0f;
                Vec2 c{};
                OrientedBox(p0, r0.count, ang, len, wid, &c);
                const float ux = std::cos(ang), uz = std::sin(ang);
                auto inside = [&](const Vec2& q)
                {
                    if (!PointInRing(q, p0, r0.count)) return false;
                    for (uint32_t h = 1; h < b.ringCount; ++h)
                    {
                        const Ring& hole = m_w.rings[b.ringFirst + h];
                        if (!hole.outer && PointInRing(q, &m_w.areaPoints[hole.first], hole.count)) return false;
                    }
                    return true;
                };
                const int units = 1 + (area > 1500.0f ? 1 : 0) + (area > 4000.0f ? 1 : 0) + ((area > 800.0f && b.height > 12.0f) ? 1 : 0);
                for (int u = 0; u < units; ++u)
                {
                    const bool stairs = u == 3 || (u == units - 1 && area > 800.0f && b.height > 12.0f);
                    const float hu = stairs ? 2.2f : 1.2f + 1.3f * Hash01(idKey, 70 + u, m_s.seed);
                    const float hv = stairs ? 1.8f : 1.0f + 0.9f * Hash01(idKey, 80 + u, m_s.seed);
                    const float hgt = stairs ? 3.0f : 1.3f + 1.2f * Hash01(idKey, 90 + u, m_s.seed);
                    const float su = (Hash01(idKey, 100 + u, m_s.seed) - 0.5f) * 0.6f * len, sv = (Hash01(idKey, 110 + u, m_s.seed) - 0.5f) * 0.6f * wid;
                    const Vec2 m{ c.x + ux * su - uz * sv, c.z + uz * su + ux * sv };
                    bool fits = true;
                    for (int k = 0; k < 4 && fits; ++k)
                    {
                        const float a = (k & 1) ? hu : -hu, e = (k & 2) ? hv : -hv;
                        fits = inside(Vec2{ m.x + ux * a - uz * e, m.z + uz * a + ux * e });
                    }
                    if (!fits) continue;
                    if (stairs) Box(wall, m, ux, uz, hu, hv, yt, yt + hgt, b.wallRgba, ShadeRgba(b.roofRgba, 0.85f));
                    else        Box(roof, m, ux, uz, hu, hv, yt, yt + hgt, Rgba(184, 186, 188), Rgba(150, 152, 156));
                }
            }

            void BuildMeshes()
            {
                ChunkSet cs(m_w.chunks, m_s.tileSize);
                BuildTerrainMesh(cs);
                BuildWaterMesh(cs);
                if (!Progress(0.82f, "roads")) return;
                std::vector<Vec2> rs;
                std::vector<float> dist;
                // Lines in z_order so overlapping ribbons sit in the right order within a chunk.
                std::vector<uint32_t> order(m_w.lines.size());
                for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
                std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return m_w.lines[a].zOrder < m_w.lines[b].zOrder; });
                for (uint32_t li : order)
                {
                    const MapLine& l = m_w.lines[li];
                    if (l.tunnel && !m_s.includeTunnels) continue;
                    if (IsBarrier(l.cls)) { BuildBarrier(cs, l); continue; }
                    if (l.width <= 0.0f) continue;
                    if (IsWater(l.cls))                     BuildRibbon(cs, l, MeshLayer::Waterways, m_s.roadLift * 0.25f, rs, dist);
                    else if (IsRail(l.cls))                 BuildRibbon(cs, l, MeshLayer::Railways, m_s.roadLift * 0.75f, rs, dist);
                    else if (IsRoad(l.cls) || IsAirway(l.cls)) BuildRibbon(cs, l, MeshLayer::Roads, m_s.roadLift, rs, dist);
                    else if (l.cls == LineClass::Contour)
                    {
                        // Draped isolines: lifted a little more than roads so their flat cross-section clears slopes.
                        const uint32_t c = m_w.lineRgba[static_cast<int>(LineClass::Contour)];
                        BuildRibbon(cs, l, MeshLayer::Contours, m_s.roadLift + 0.25f, rs, dist, l.major ? ShadeRgba(c, 0.72f) : c);
                    }
                    else if (l.cls == LineClass::DepthContour)
                    {
                        // Isobaths are drawn ON the water surface, like a nautical chart, so they stay visible over opaque water.
                        const uint32_t c = m_w.lineRgba[static_cast<int>(LineClass::DepthContour)];
                        BuildRibbon(cs, l, MeshLayer::DepthContours, 0.12f, rs, dist, l.major ? ShadeRgba(c, 1.18f) : c, true);
                    }
                }
                if (!Progress(0.88f, "buildings")) return;
                std::vector<Vec2> poly;
                std::vector<uint32_t> tris;
                for (const Building& b : m_w.buildings) BuildBuildingMesh(cs, b, poly, tris);

                if (m_s.bakeTreeMeshes && !m_w.trees.empty())
                {
                    std::vector<MeshVertex> model[3];
                    std::vector<uint32_t>   modelIdx[3];
                    for (int k = 0; k < 3; ++k)
                        OSMImporter::BuildTreeModel(static_cast<TreeKind>(k), m_w.groundRgba[static_cast<int>(k == 1 ? GroundClass::ForestNeedle : GroundClass::ForestBroad)],
                                                    Rgba(110, 82, 60), model[k], modelIdx[k]);
                    for (const TreeInstance& tr : m_w.trees)
                    {
                        const int k = static_cast<int>(tr.kind);
                        MeshChunk& ch = cs.Get(MeshLayer::Trees, tr.x, tr.z);
                        const uint32_t base = static_cast<uint32_t>(ch.verts.size());
                        for (MeshVertex v : model[k])
                        {
                            v.x = tr.x + v.x * tr.radius; v.y = tr.y + v.y * tr.height; v.z = tr.z + v.z * tr.radius;
                            // Non-uniform scale: renormalise (scale normals by the inverse scale).
                            float nx = v.nx / tr.radius, ny = v.ny / tr.height, nz = v.nz / tr.radius;
                            const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                            v.nx = nx / nl; v.ny = ny / nl; v.nz = nz / nl;
                            ch.verts.push_back(v);
                        }
                        for (uint32_t i : modelIdx[k]) ch.indices.push_back(base + i);
                    }
                }

                // Water starts at time 0 (positions, normals and colours are all filled by the animation).
                const WaterAnimation still;
                for (MeshChunk& c : m_w.chunks) if (c.layer == MeshLayer::Water) m_w.AnimateWaterChunk(c, still);

                // Bounding boxes.
                for (MeshChunk& c : m_w.chunks)
                {
                    if (c.verts.empty()) continue;
                    c.minX = c.maxX = c.verts[0].x; c.minY = c.maxY = c.verts[0].y; c.minZ = c.maxZ = c.verts[0].z;
                    for (const MeshVertex& v : c.verts)
                    {
                        c.minX = (std::min)(c.minX, v.x); c.maxX = (std::max)(c.maxX, v.x);
                        c.minY = (std::min)(c.minY, v.y); c.maxY = (std::max)(c.maxY, v.y);
                        c.minZ = (std::min)(c.minZ, v.z); c.maxZ = (std::max)(c.maxZ, v.z);
                    }
                    if (c.layer == MeshLayer::Water) { c.minY -= 3.0f; c.maxY += 3.0f; }   // room for the waves (culling stays safe)
                }
                m_w.chunks.erase(std::remove_if(m_w.chunks.begin(), m_w.chunks.end(), [](const MeshChunk& c) { return c.indices.empty(); }), m_w.chunks.end());
            }

            // ---- snapping index -------------------------------------------------------------------------------------------------
            void BuildSnapIndex()
            {
                OSMWorld& w = m_w;
                w.snapCell = 64.0f;
                const float x0 = w.terrain.originX, z0 = w.terrain.originZ;
                w.snapCols = (std::max)(1, static_cast<int>(std::ceil((static_cast<float>(w.terrain.cols - 1) * w.terrain.cell) / w.snapCell)) + 1);
                w.snapRows = (std::max)(1, static_cast<int>(std::ceil((static_cast<float>(w.terrain.rows - 1) * w.terrain.cell) / w.snapCell)) + 1);
                const size_t cells = static_cast<size_t>(w.snapCols) * static_cast<size_t>(w.snapRows);
                std::vector<uint32_t> counts(cells + 1, 0);
                // Two passes (count, then fill) give one compact array instead of a vector per cell.
                for (int pass = 0; pass < 2; ++pass)
                {
                    if (pass == 1)
                    {
                        w.snapCellStart.assign(cells + 1, 0);
                        for (size_t c = 0; c < cells; ++c) w.snapCellStart[c + 1] = w.snapCellStart[c] + counts[c];
                        w.snapEntries.assign(w.snapCellStart[cells], 0);
                        std::fill(counts.begin(), counts.end(), 0);
                    }
                    for (uint32_t li = 0; li < w.lines.size(); ++li)
                    {
                        const MapLine& l = w.lines[li];
                        if (l.cls >= LineClass::Coastline) continue;            // map-only classes are never snap targets
                        const Vec2* p = &w.linePoints[l.first];
                        for (uint32_t s = 0; s + 1 < l.count; ++s)
                        {
                            const int ci0 = Clampi(static_cast<int>(((std::min)(p[s].x, p[s + 1].x) - x0) / w.snapCell), 0, w.snapCols - 1);
                            const int ci1 = Clampi(static_cast<int>(((std::max)(p[s].x, p[s + 1].x) - x0) / w.snapCell), 0, w.snapCols - 1);
                            const int cj0 = Clampi(static_cast<int>(((std::min)(p[s].z, p[s + 1].z) - z0) / w.snapCell), 0, w.snapRows - 1);
                            const int cj1 = Clampi(static_cast<int>(((std::max)(p[s].z, p[s + 1].z) - z0) / w.snapCell), 0, w.snapRows - 1);
                            for (int cj = cj0; cj <= cj1; ++cj)
                                for (int ci = ci0; ci <= ci1; ++ci)
                                {
                                    const size_t c = static_cast<size_t>(cj) * w.snapCols + ci;
                                    if (pass == 1) w.snapEntries[w.snapCellStart[c] + counts[c]] = (static_cast<uint64_t>(li) << 32) | s;
                                    ++counts[c];
                                }
                        }
                    }
                }
            }

            const OSMDataSet&     m_d;
            const ImportSettings& m_s;
            OSMWorld&             m_w;
            std::string&          m_err;
            Keys                  m_k{};
            std::vector<Vec2>     m_xy;
            std::vector<EleSample> m_samples;
            std::vector<Summit>   m_summits;
            std::vector<PendingBuilding> m_pending;
            std::unordered_set<int64_t>  m_outlineWays;
            std::unordered_map<uint32_t, uint32_t> m_nameMap;
            bool                  m_hasExtent = false;
            bool                  m_hasCoast = false;                   // any natural=coastline way (enables BuildSea)
            float                 m_base = 0.0f;
            const std::vector<GeoRaster>* m_rasters = nullptr;          // imported imagery / DEM (owned by the importer)
            std::vector<uint8_t>  m_seaMask;                            // per terrain node: 1 = open sea (BuildSea)
        };
    }

    bool OSMImporter::BuildWorld(const ImportSettings& settings, OSMWorld& out) const
    {
        m_error.clear();
        // A raster-only import (a GeoTIFF straight from QGIS, no vector data): two untagged corner nodes give the builder its extent.
        const OSMDataSet* data = &m_data;
        OSMDataSet rasterOnly;
        if (m_data.nodes.empty() && !m_rasters.empty())
        {
            GeoBounds gb;
            for (const GeoRaster& r : m_rasters)
            {
                double a, b, c, d;
                r.Bounds(a, b, c, d);
                if (a <= c && b <= d) { gb.Expand(a, b); gb.Expand(c, d); }
            }
            if (gb.valid)
            {
                Node sw; sw.id = 1; sw.lat = gb.minLat; sw.lon = gb.minLon;
                Node ne; ne.id = 2; ne.lat = gb.maxLat; ne.lon = gb.maxLon;
                rasterOnly.nodes.push_back(sw); rasterOnly.nodes.push_back(ne);
                rasterOnly.FinalizeIndex();
                data = &rasterOnly;
            }
        }
        WorldBuilder builder(*data, settings, out, m_error);
        builder.SetRasters(&m_rasters);
        return builder.Run();
    }

    void OSMImporter::BuildTreeModel(TreeKind kind, uint32_t crownRgba, uint32_t trunkRgba, std::vector<MeshVertex>& verts, std::vector<uint32_t>& indices)
    {
        // Unit model: base at the origin, height 1, crown radius 1 (scale x / z by TreeInstance::radius, y by height).
        MeshChunk tmp;
        constexpr int kSides = 6;
        V3 ring[kSides];
        auto makeRing = [&](float r, float y)
        {
            for (int i = 0; i < kSides; ++i)
            {
                const float a = static_cast<float>(i) * (2.0f * kPiF / kSides);
                ring[i] = { std::cos(a) * r, y, std::sin(a) * r };
            }
        };
        const uint32_t dark = ShadeRgba(crownRgba, 0.85f);
        // Trunk: a triangular prism (three quads) - narrow, so three sides are plenty.
        const float tr = kind == TreeKind::Palm ? 0.06f : 0.1f, th = kind == TreeKind::Palm ? 0.85f : (kind == TreeKind::Needle ? 0.3f : 0.45f);
        for (int i = 0; i < 3; ++i)
        {
            const float a0 = static_cast<float>(i) * (2.0f * kPiF / 3.0f), a1 = static_cast<float>(i + 1) * (2.0f * kPiF / 3.0f);
            const V3 p0{ std::cos(a0) * tr, 0.0f, std::sin(a0) * tr }, p1{ std::cos(a1) * tr, 0.0f, std::sin(a1) * tr };
            const V3 out{ (p0.x + p1.x), 0.0f, (p0.z + p1.z) };
            ChunkSet::Quad(tmp, p0, p1, V3{ p1.x, th, p1.z }, V3{ p0.x, th, p0.z }, out, trunkRgba);
        }
        if (kind == TreeKind::Needle)
        {
            makeRing(1.0f, 0.25f);                                          // cone
            const V3 top{ 0.0f, 1.0f, 0.0f };
            for (int i = 0; i < kSides; ++i)
            {
                const V3 a = ring[i], b = ring[(i + 1) % kSides];
                ChunkSet::Tri(tmp, a, b, top, V3{ a.x + b.x, 0.5f, a.z + b.z }, (i & 1) ? dark : crownRgba);
                ChunkSet::Tri(tmp, a, b, V3{ 0.0f, 0.25f, 0.0f }, V3{ 0.0f, -1.0f, 0.0f }, dark);
            }
        }
        else if (kind == TreeKind::Palm)
        {
            makeRing(1.0f, 0.78f);                                          // drooping umbrella of fronds
            const V3 top{ 0.0f, 1.0f, 0.0f };
            for (int i = 0; i < kSides; ++i)
            {
                const V3 a = ring[i], b = ring[(i + 1) % kSides];
                ChunkSet::Tri(tmp, a, b, top, V3{ a.x + b.x, 1.0f, a.z + b.z }, (i & 1) ? dark : crownRgba);
                ChunkSet::Tri(tmp, a, b, top, V3{ -(a.x + b.x), -1.0f, -(a.z + b.z) }, dark);
            }
        }
        else
        {
            makeRing(1.0f, 0.62f);                                          // broadleaf: a faceted bi-cone blob
            const V3 top{ 0.0f, 1.0f, 0.0f }, bottom{ 0.0f, 0.3f, 0.0f };
            for (int i = 0; i < kSides; ++i)
            {
                const V3 a = ring[i], b = ring[(i + 1) % kSides];
                ChunkSet::Tri(tmp, a, b, top, V3{ a.x + b.x, 0.6f, a.z + b.z }, (i & 1) ? dark : crownRgba);
                ChunkSet::Tri(tmp, a, b, bottom, V3{ a.x + b.x, -0.6f, a.z + b.z }, dark);
            }
        }
        const uint32_t base = static_cast<uint32_t>(verts.size());
        verts.insert(verts.end(), tmp.verts.begin(), tmp.verts.end());
        for (uint32_t i : tmp.indices) indices.push_back(base + i);
    }

    // ================================================================================================================================
    //  9. WORLD QUERIES
    // ================================================================================================================================
    void OSMWorld::Clear()
    {
        *this = OSMWorld();
    }

    const std::string& OSMWorld::Name(uint32_t id) const
    {
        static const std::string kEmpty;
        return id < names.size() ? names[id] : kEmpty;
    }

    uint64_t OSMWorld::RoadClassMask()
    {
        return (1ull << (static_cast<int>(LineClass::Pedestrian) + 1)) - 1ull;          // Motorway .. Pedestrian
    }

    bool OSMWorld::SnapToLine(float x, float z, float maxDistance, SnapResult& out, uint64_t classMask) const
    {
        out = SnapResult();
        if (snapCellStart.empty() || maxDistance <= 0.0f) return false;
        const float x0 = terrain.originX, z0 = terrain.originZ;
        const int ci0 = Clampi(static_cast<int>((x - maxDistance - x0) / snapCell), 0, snapCols - 1);
        const int ci1 = Clampi(static_cast<int>((x + maxDistance - x0) / snapCell), 0, snapCols - 1);
        const int cj0 = Clampi(static_cast<int>((z - maxDistance - z0) / snapCell), 0, snapRows - 1);
        const int cj1 = Clampi(static_cast<int>((z + maxDistance - z0) / snapCell), 0, snapRows - 1);
        float best = maxDistance * maxDistance;
        for (int cj = cj0; cj <= cj1; ++cj)
            for (int ci = ci0; ci <= ci1; ++ci)
            {
                const size_t c = static_cast<size_t>(cj) * snapCols + ci;
                for (uint32_t e = snapCellStart[c]; e < snapCellStart[c + 1]; ++e)
                {
                    const uint32_t li = static_cast<uint32_t>(snapEntries[e] >> 32), s = static_cast<uint32_t>(snapEntries[e] & 0xFFFFFFFFu);
                    const MapLine& l = lines[li];
                    if (!(classMask & (1ull << static_cast<int>(l.cls)))) continue;
                    const Vec2 a = linePoints[l.first + s], b = linePoints[l.first + s + 1];
                    const float dx = b.x - a.x, dz = b.z - a.z, len2 = dx * dx + dz * dz;
                    const float t = len2 > 1e-9f ? Clampf(((x - a.x) * dx + (z - a.z) * dz) / len2, 0.0f, 1.0f) : 0.0f;
                    const float px = a.x + dx * t, pz = a.z + dz * t;
                    const float d2 = (px - x) * (px - x) + (pz - z) * (pz - z);
                    if (d2 < best)
                    {
                        best = d2;
                        out.hit = true; out.line = li; out.segment = s; out.t = t; out.x = px; out.z = pz;
                        float hd = std::atan2(dx, dz) * 180.0f / kPiF;
                        if (hd < 0.0f) hd += 360.0f;
                        out.headingDeg = hd;
                    }
                }
            }
        if (out.hit) out.distance = std::sqrt(best);
        return out.hit;
    }

    // ================================================================================================================================
    //  10. ANIMATED WATER
    // ================================================================================================================================
    // Waves are a sum of three directional swells (main swell, plus two shorter ones 28 deg and -41 deg off the wind) with the
    // deep-water dispersion relation w = sqrt(g k), damped in shallow water and pinned to zero on the bank nodes.  Colour mixes
    // shallow -> deep by depth, adds surf lines rolling in towards the shore, whitecaps on the crests and a facet sparkle.
    // Everything is a pure function of (node, animation), so any thread / renderer can evaluate it and results never drift.
    namespace
    {
        struct WaveSet
        {
            float dx[3], dz[3], k[3], phase0[3], amp[3];                    // per swell: direction, wave number, phase at time t
            float total = 0.0f;                                             // sum of amplitudes (normalises the whitecap test)
        };

        // Per-frame constants: the trig of the directions and the time phase are computed once, not per vertex.
        void MakeWaveSet(const WaterAnimation& a, bool sea, WaveSet& w)
        {
            static const float kAmp[3] = { 0.55f, 0.30f, 0.15f }, kLen[3] = { 1.0f, 0.61f, 0.37f };
            static const float kDir[3] = { 0.0f, 28.0f, -41.0f }, kPhase[3] = { 0.0f, 1.7f, 4.1f };
            const float amp = sea ? a.seaAmplitude : a.lakeAmplitude;
            const float lambda = sea ? (std::max)(1.0f, a.seaWavelength) : 6.0f;           // lakes: short wind ripples
            const float time = a.time * a.speed;
            w.total = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float th = (a.windDirDeg + kDir[i] + (sea ? 0.0f : 70.0f * static_cast<float>(i))) * kPiF / 180.0f;
                w.dx[i] = std::sin(th);                                     // 0 deg = travelling north (+z), 90 = east (+x)
                w.dz[i] = std::cos(th);
                w.k[i] = 2.0f * kPiF / (lambda * kLen[i]);
                w.phase0[i] = kPhase[i] - std::sqrt(9.81f * w.k[i]) * time;   // crest moves along +direction as time grows
                w.amp[i] = amp * kAmp[i];
                w.total += w.amp[i];
            }
        }

        bool SampleWaterAt(const Terrain& T, uint32_t node, const WaterAnimation& a, const WaveSet& seaW, const WaveSet& lakeW,
                           float& y, float& nx, float& ny, float& nz, uint32_t& rgba)
        {
            if (node >= T.surfaceKind.size() || T.waterLevel.size() != T.surfaceKind.size() || T.height.size() != T.surfaceKind.size()) return false;
            const uint8_t kind = T.surfaceKind[node];
            if (!kind || T.cols <= 0) return false;
            const bool sea = kind == 2;
            const WaveSet& w = sea ? seaW : lakeW;
            const float x = T.originX + static_cast<float>(node % static_cast<uint32_t>(T.cols)) * T.cell;
            const float z = T.originZ + static_cast<float>(node / static_cast<uint32_t>(T.cols)) * T.cell;
            const float vs = T.verticalScale > 0.0f ? T.verticalScale : 1.0f;
            const float level = T.waterLevel[node];
            const float depth = (std::max)(0.0f, (level - T.height[node]) / vs);            // metres of water (0 on bank nodes)
            const float shore = T.shoreDist.size() == T.surfaceKind.size() ? T.shoreDist[node] : 0.0f;
            const float time = a.time * a.speed;

            // Shallow water calms the waves; bank nodes (shoreDist 0) stay pinned so the surface meets the land cleanly.
            const float damp = Clampf(depth / (sea ? 4.0f : 0.6f), 0.0f, 1.0f) * (shore > 0.0f ? 1.0f : 0.0f);
            float h = 0.0f, dhx = 0.0f, dhz = 0.0f;
            if (damp > 0.0f)
                for (int i = 0; i < 3; ++i)
                {
                    const float ph = w.k[i] * (w.dx[i] * x + w.dz[i] * z) + w.phase0[i];
                    const float A = w.amp[i] * damp;
                    h += A * std::sin(ph);
                    const float slope = A * w.k[i] * std::cos(ph);          // analytic derivative of the swell
                    dhx += slope * w.dx[i];
                    dhz += slope * w.dz[i];
                }
            y = level + h;
            const float inv = 1.0f / std::sqrt(dhx * dhx + 1.0f + dhz * dhz);
            nx = -dhx * inv; ny = inv; nz = -dhz * inv;

            // Colour: depth tint, surf band, whitecaps, sparkle.
            uint32_t c;
            if (sea) c = MixRgba(a.shallowRgba, a.deepRgba, Clampf(depth / (std::max)(1.0f, a.deepAt), 0.0f, 1.0f));
            else     c = MixRgba(ShadeRgba(a.lakeRgba, 1.1f), a.lakeRgba, Clampf(shore / 30.0f, 0.0f, 1.0f));   // lighter at the banks
            float foam = 0.0f;
            if (sea && a.foamStrength > 0.0f && a.foamWidth > 0.0f)
            {
                const float band = 1.0f - Clampf(shore / a.foamWidth, 0.0f, 1.0f);
                // Lines of surf ~14 m apart; the phase rises with time, so each line moves towards the shore.
                const float s = (std::max)(0.0f, std::sin(shore * 0.45f + time * 1.6f));
                foam = band * (0.35f * band + 0.65f * s * s * s) * a.foamStrength;
            }
            if (damp > 0.0f && w.total > 0.0f) foam += Clampf((h / (w.total * damp) - 0.55f) / 0.45f, 0.0f, 1.0f) * (sea ? 0.45f : 0.15f);
            c = MixRgba(c, a.foamRgba, Clampf(foam, 0.0f, 1.0f));
            if (a.sparkle > 0.0f)
            {
                const float tilt = Clampf((nx * 0.6f + nz * 0.8f) * 6.0f, -1.0f, 1.0f);    // facets turned to a low north-east sun
                c = ShadeRgba(c, 1.0f + a.sparkle * tilt);
            }
            rgba = c;
            return true;
        }
    }

    bool OSMWorld::SampleWater(uint32_t node, const WaterAnimation& a, float& y, float& nx, float& ny, float& nz, uint32_t& rgba) const
    {
        WaveSet seaW, lakeW;
        MakeWaveSet(a, true, seaW);
        MakeWaveSet(a, false, lakeW);
        return SampleWaterAt(terrain, node, a, seaW, lakeW, y, nx, ny, nz, rgba);
    }

    void OSMWorld::SampleWaterNodes(const uint32_t* nodes, size_t count, const WaterAnimation& a, float* y, float* normals, uint32_t* rgba) const
    {
        WaveSet seaW, lakeW;
        MakeWaveSet(a, true, seaW);
        MakeWaveSet(a, false, lakeW);
        for (size_t i = 0; i < count; ++i)
        {
            float* n = normals + i * 3;
            if (SampleWaterAt(terrain, nodes[i], a, seaW, lakeW, y[i], n[0], n[1], n[2], rgba[i])) continue;
            y[i] = nodes[i] < terrain.height.size() ? terrain.height[nodes[i]] : 0.0f;
            n[0] = 0.0f; n[1] = 1.0f; n[2] = 0.0f;
            rgba[i] = 0;
        }
    }

    void OSMWorld::AnimateWaterChunk(MeshChunk& chunk, const WaterAnimation& a) const
    {
        WaveSet seaW, lakeW;                                                // once per chunk, not per vertex
        MakeWaveSet(a, true, seaW);
        MakeWaveSet(a, false, lakeW);
        const size_t n = (std::min)(chunk.verts.size(), chunk.nodeIndex.size());
        for (size_t i = 0; i < n; ++i)
        {
            MeshVertex& v = chunk.verts[i];
            SampleWaterAt(terrain, chunk.nodeIndex[i], a, seaW, lakeW, v.y, v.nx, v.ny, v.nz, v.rgba);
        }
    }

    // ================================================================================================================================
    //  11. CONTAINERS: ZIP READER, BZIP2, JSON
    //      JOSM exports .osm.bz2 / .osm.zip / .joz sessions; QGIS exports .qgz projects, .kmz, zipped shapefiles and GeoJSON.
    // ================================================================================================================================
    namespace
    {
        inline uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
        inline uint32_t Le32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
        inline uint32_t Be32(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3]; }
        inline uint16_t Be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
        inline double   LeF64(const uint8_t* p) { double d; std::memcpy(&d, p, 8); return d; }         // host is little-endian on every supported target
        inline double   BeF64(const uint8_t* p) { uint8_t b[8]; for (int i = 0; i < 8; ++i) b[i] = p[7 - i]; double d; std::memcpy(&d, b, 8); return d; }
        inline float    LeF32(const uint8_t* p) { float f; std::memcpy(&f, p, 4); return f; }

        std::string LowerAscii(std::string_view s)
        {
            std::string r(s);
            for (char& c : r) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            return r;
        }
        bool EndsWithNoCase(const std::string& s, const char* suffix)
        {
            const size_t n = std::strlen(suffix);
            if (s.size() < n) return false;
            for (size_t i = 0; i < n; ++i)
            {
                char a = s[s.size() - n + i];
                if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
                if (a != suffix[i]) return false;
            }
            return true;
        }
        // "dir/name.ext" -> "name" ; Extension (lower case, with the dot) ; directory with trailing slash.
        std::string BaseName(const std::string& path)
        {
            size_t s = path.find_last_of("/\\");
            std::string n = s == std::string::npos ? path : path.substr(s + 1);
            const size_t d = n.find_last_of('.');
            return d == std::string::npos || d == 0 ? n : n.substr(0, d);
        }
        std::string Extension(const std::string& path)
        {
            const size_t s = path.find_last_of("/\\");
            const std::string n = s == std::string::npos ? path : path.substr(s + 1);
            const size_t d = n.find_last_of('.');
            return d == std::string::npos ? std::string() : LowerAscii(n.substr(d));
        }
        std::string DirOf(const std::string& path)
        {
            const size_t s = path.find_last_of("/\\");
            return s == std::string::npos ? std::string() : path.substr(0, s + 1);
        }
        bool ReadWholeFile(const std::string& path, std::vector<uint8_t>& out)
        {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f) return false;
            const std::streamoff len = f.tellg();
            if (len < 0) return false;
            out.resize(static_cast<size_t>(len));
            f.seekg(0);
            return len == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), len));
        }
        // "k=v;k=v" -> pairs
        void ParseTagList(const std::string& text, std::vector<std::pair<std::string, std::string>>& out)
        {
            size_t i = 0;
            while (i < text.size())
            {
                size_t e = text.find(';', i);
                if (e == std::string::npos) e = text.size();
                const size_t eq = text.find('=', i);
                if (eq != std::string::npos && eq < e) out.emplace_back(text.substr(i, eq - i), text.substr(eq + 1, e - eq - 1));
                i = e + 1;
            }
        }

        // ---- ZIP (stored + deflate; no zip64, no encryption) -----------------------------------------------------------------------
        struct ZipEntry { std::string name; uint16_t method = 0; uint32_t compSize = 0, size = 0, localOffset = 0; };

        bool ZipList(const uint8_t* d, size_t n, std::vector<ZipEntry>& out)
        {
            out.clear();
            if (n < 22) return false;
            size_t eocd = std::string::npos;
            const size_t lowest = n > 22 + 65535 ? n - 22 - 65535 : 0;
            for (size_t i = n - 22 + 1; i-- > lowest;)
                if (Le32(d + i) == 0x06054B50u) { eocd = i; break; }
            if (eocd == std::string::npos) return false;
            const uint32_t count = Le16(d + eocd + 10), cdOff = Le32(d + eocd + 16);
            size_t p = cdOff;
            for (uint32_t i = 0; i < count; ++i)
            {
                if (p + 46 > n || Le32(d + p) != 0x02014B50u) return !out.empty();
                ZipEntry e;
                e.method = Le16(d + p + 10); e.compSize = Le32(d + p + 20); e.size = Le32(d + p + 24); e.localOffset = Le32(d + p + 42);
                const size_t nl = Le16(d + p + 28), xl = Le16(d + p + 30), cl = Le16(d + p + 32);
                if (p + 46 + nl > n) break;
                e.name.assign(reinterpret_cast<const char*>(d + p + 46), nl);
                out.push_back(std::move(e));
                p += 46 + nl + xl + cl;
            }
            return !out.empty();
        }
        bool ZipRead(const uint8_t* d, size_t n, const ZipEntry& e, std::vector<uint8_t>& out)
        {
            const size_t p = e.localOffset;
            if (p + 30 > n || Le32(d + p) != 0x04034B50u) return false;
            const size_t start = p + 30 + Le16(d + p + 26) + Le16(d + p + 28);
            if (start > n || e.compSize > n - start) return false;
            if (e.method == 0) { out.assign(d + start, d + start + e.compSize); return true; }
            if (e.method != 8) return false;
            return OSMImporter::Inflate(d + start, e.compSize, out, e.size, false);
        }
        const ZipEntry* ZipFind(const std::vector<ZipEntry>& list, const std::string& name)
        {
            for (const ZipEntry& e : list) if (e.name == name) return &e;
            const std::string low = LowerAscii(name);
            for (const ZipEntry& e : list) if (LowerAscii(e.name) == low) return &e;
            return nullptr;
        }

        // ---- JSON (small DOM; the feature / element arrays of a big file are streamed, never stored) ----------------------------------
        struct JVal
        {
            enum class T : uint8_t { Null, Bool, Num, Str, Arr, Obj };
            T t = T::Null;
            double n = 0.0;
            bool b = false;
            std::string s;
            std::vector<JVal> a;
            std::vector<std::pair<std::string, JVal>> o;
            const JVal* Get(const char* key) const
            {
                if (t != T::Obj) return nullptr;
                for (const auto& kv : o) if (kv.first == key) return &kv.second;
                return nullptr;
            }
            bool IsNum() const { return t == T::Num; }
            bool IsStr() const { return t == T::Str; }
            bool IsArr() const { return t == T::Arr; }
            bool IsObj() const { return t == T::Obj; }
        };

        class JsonParser
        {
        public:
            JsonParser(const char* p, const char* e) : m_p(p), m_e(e) {}
            // Parses one value.  When `sink` is set, the top-level object's "features" / "elements" array is streamed: each element
            // is parsed, passed to sink (return false to stop) and dropped.
            bool Parse(JVal& out, const std::function<bool(JVal&, const JVal&)>* sink = nullptr)
            {
                m_sink = sink;
                Skip();
                if (!Value(out, 0)) return false;
                return true;
            }
            const std::string& Error() const { return m_err; }
        private:
            void Skip() { while (m_p < m_e && (*m_p == ' ' || *m_p == '\n' || *m_p == '\r' || *m_p == '\t' || *m_p == '\xEF' || *m_p == '\xBB' || *m_p == '\xBF')) ++m_p; }
            bool Fail(const char* m) { if (m_err.empty()) m_err = m; return false; }
            bool Lit(const char* w, size_t n) { if (static_cast<size_t>(m_e - m_p) >= n && std::memcmp(m_p, w, n) == 0) { m_p += n; return true; } return false; }
            static void Utf8(std::string& s, uint32_t cp)
            {
                if (cp < 0x80) s += static_cast<char>(cp);
                else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
                else if (cp < 0x10000) { s += static_cast<char>(0xE0 | (cp >> 12)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
                else { s += static_cast<char>(0xF0 | (cp >> 18)); s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
            }
            bool Str(std::string& out)
            {
                if (m_p >= m_e || *m_p != '"') return Fail("JSON: string expected");
                ++m_p;
                out.clear();
                while (m_p < m_e && *m_p != '"')
                {
                    if (*m_p != '\\') { out += *m_p++; continue; }
                    if (++m_p >= m_e) break;
                    const char c = *m_p++;
                    switch (c)
                    {
                        case 'n': out += '\n'; break;  case 't': out += '\t'; break;  case 'r': out += '\r'; break;
                        case 'b': out += '\b'; break;  case 'f': out += '\f'; break;
                        case 'u':
                        {
                            auto hex4 = [&](uint32_t& v) -> bool
                            {
                                if (m_e - m_p < 4) return false;
                                v = 0;
                                for (int i = 0; i < 4; ++i)
                                {
                                    const char h = m_p[i];
                                    v <<= 4;
                                    if (h >= '0' && h <= '9') v |= static_cast<uint32_t>(h - '0');
                                    else if (h >= 'a' && h <= 'f') v |= static_cast<uint32_t>(h - 'a' + 10);
                                    else if (h >= 'A' && h <= 'F') v |= static_cast<uint32_t>(h - 'A' + 10);
                                    else return false;
                                }
                                m_p += 4;
                                return true;
                            };
                            uint32_t cp;
                            if (!hex4(cp)) return Fail("JSON: bad \\u escape");
                            if (cp >= 0xD800 && cp < 0xDC00 && m_e - m_p >= 6 && m_p[0] == '\\' && m_p[1] == 'u')
                            {
                                m_p += 2;
                                uint32_t lo;
                                if (hex4(lo) && lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                            Utf8(out, cp);
                            break;
                        }
                        default: out += c; break;                       // \" \\ \/
                    }
                }
                if (m_p >= m_e) return Fail("JSON: unterminated string");
                ++m_p;
                return true;
            }
            bool Value(JVal& v, int depth)
            {
                if (depth > 96) return Fail("JSON: nested too deeply");
                Skip();
                if (m_p >= m_e) return Fail("JSON: unexpected end");
                const char c = *m_p;
                if (c == '{')
                {
                    ++m_p; v.t = JVal::T::Obj; Skip();
                    if (m_p < m_e && *m_p == '}') { ++m_p; return true; }
                    for (;;)
                    {
                        Skip();
                        std::string key;
                        if (!Str(key)) return false;
                        Skip();
                        if (m_p >= m_e || *m_p != ':') return Fail("JSON: ':' expected");
                        ++m_p; Skip();
                        if (m_sink && depth == 0 && m_p < m_e && *m_p == '[' && (key == "features" || key == "elements"))
                        {
                            if (!StreamArray(depth + 1, v)) return false;
                        }
                        else
                        {
                            v.o.emplace_back(std::move(key), JVal());
                            if (!Value(v.o.back().second, depth + 1)) return false;
                        }
                        Skip();
                        if (m_p < m_e && *m_p == ',') { ++m_p; continue; }
                        if (m_p < m_e && *m_p == '}') { ++m_p; return true; }
                        return Fail("JSON: ',' or '}' expected");
                    }
                }
                if (c == '[')
                {
                    ++m_p; v.t = JVal::T::Arr; Skip();
                    if (m_p < m_e && *m_p == ']') { ++m_p; return true; }
                    for (;;)
                    {
                        v.a.emplace_back();
                        if (!Value(v.a.back(), depth + 1)) return false;
                        Skip();
                        if (m_p < m_e && *m_p == ',') { ++m_p; continue; }
                        if (m_p < m_e && *m_p == ']') { ++m_p; return true; }
                        return Fail("JSON: ',' or ']' expected");
                    }
                }
                if (c == '"') { v.t = JVal::T::Str; return Str(v.s); }
                if (Lit("true", 4))  { v.t = JVal::T::Bool; v.b = true; return true; }
                if (Lit("false", 5)) { v.t = JVal::T::Bool; v.b = false; return true; }
                if (Lit("null", 4))  { v.t = JVal::T::Null; return true; }
                if (Lit("NaN", 3) || Lit("Infinity", 8)) { v.t = JVal::T::Num; v.n = 0.0; return true; }
                // Only the JSON number characters are handed to ParseNumber (it accepts ',' as a decimal point, which would eat the
                // separator in "[1,2]").
                const char* q = m_p;
                while (q < m_e && ((*q >= '0' && *q <= '9') || *q == '-' || *q == '+' || *q == '.' || *q == 'e' || *q == 'E')) ++q;
                if (q == m_p) return Fail("JSON: value expected");
                size_t used = 0; bool ok = false;
                v.n = ParseNumber(std::string_view(m_p, static_cast<size_t>(q - m_p)), used, ok);
                if (!ok) return Fail("JSON: bad number");
                v.t = JVal::T::Num;
                m_p = q;
                return true;
            }
            bool StreamArray(int depth, const JVal& top)
            {
                ++m_p; Skip();                                          // '['
                if (m_p < m_e && *m_p == ']') { ++m_p; return true; }
                for (;;)
                {
                    JVal el;
                    if (!Value(el, depth + 1)) return false;
                    if (!(*m_sink)(el, top)) { m_stopped = true; }      // `top` holds the keys read so far (crs, name ...)
                    Skip();
                    if (m_p < m_e && *m_p == ',') { ++m_p; continue; }
                    if (m_p < m_e && *m_p == ']') { ++m_p; return true; }
                    return Fail("JSON: ',' or ']' expected");
                }
            }
            const char* m_p; const char* m_e;
            const std::function<bool(JVal&, const JVal&)>* m_sink = nullptr;
            bool m_stopped = false;
            std::string m_err;
        };
        double JNum(const JVal* v, double dflt = 0.0)
        {
            if (!v) return dflt;
            if (v->t == JVal::T::Num) return v->n;
            if (v->t == JVal::T::Str) return ParseDouble(v->s, dflt);
            return dflt;
        }
        std::string JText(const JVal* v)                                // scalar -> text (numbers without a trailing ".0")
        {
            if (!v) return {};
            if (v->t == JVal::T::Str) return v->s;
            if (v->t == JVal::T::Bool) return v->b ? "yes" : "no";
            if (v->t == JVal::T::Num)
            {
                char buf[48];
                if (v->n == std::floor(v->n) && std::fabs(v->n) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", v->n);
                else std::snprintf(buf, sizeof buf, "%.10g", v->n);
                return buf;
            }
            return {};
        }

        // ---- BZIP2 ---------------------------------------------------------------------------------------------------------------
        class BitReaderMsb
        {
        public:
            BitReaderMsb(const uint8_t* p, size_t n) : m_p(p), m_n(n) {}
            bool Eof() const { return m_pos >= m_n && m_cnt == 0; }
            uint32_t Bits(int n)                                        // n <= 24
            {
                while (m_cnt < n)
                {
                    uint32_t b = 0;
                    if (m_pos < m_n) b = m_p[m_pos++]; else m_over = true;
                    m_buf = (m_buf << 8) | b;
                    m_cnt += 8;
                }
                const uint32_t v = static_cast<uint32_t>((m_buf >> (m_cnt - n)) & ((1ull << n) - 1));
                m_cnt -= n;
                return v;
            }
            bool Over() const { return m_over; }
            void AlignByte() { m_cnt -= m_cnt % 8; }
        private:
            const uint8_t* m_p; size_t m_n, m_pos = 0;
            uint64_t m_buf = 0; int m_cnt = 0; bool m_over = false;
        };
    }

    bool OSMImporter::Bunzip2(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, std::string* error)
    {
        auto fail = [&](const char* m) { if (error) *error = std::string("bzip2: ") + m; return false; };
        out.clear();
        size_t consumed = 0;
        BitReaderMsb br(src, srcSize);
        // Concatenated streams (pbzip2 / JOSM multi-part) are decoded back to back.
        while (br.Bits(8) == 'B')
        {
            if (br.Bits(8) != 'Z' || br.Bits(8) != 'h') return fail("bad header");
            const uint32_t level = br.Bits(8);
            if (level < '1' || level > '9') return fail("bad block size");
            const uint32_t blockMax = (level - '0') * 100000u;
            std::vector<uint32_t> tt(blockMax);
            for (;;)
            {
                const uint32_t m1 = br.Bits(24), m2 = br.Bits(24);
                if (br.Over()) return fail("truncated");
                if (m1 == 0x177245u && m2 == 0x385090u) { br.Bits(24); br.Bits(8); br.AlignByte(); break; }         // end of stream + combined CRC
                if (m1 != 0x314159u || m2 != 0x265359u) return fail("bad block magic");
                br.Bits(24); br.Bits(8);                                    // block CRC (not verified)
                if (br.Bits(1)) return fail("randomised blocks are not supported");
                const uint32_t origPtr = br.Bits(24);
                // Symbol map.
                const uint32_t used16 = br.Bits(16);
                uint8_t seqToUnseq[256]; int nInUse = 0;
                for (int i = 0; i < 16; ++i)
                    if (used16 & (0x8000u >> i))
                    {
                        const uint32_t bits = br.Bits(16);
                        for (int j = 0; j < 16; ++j) if (bits & (0x8000u >> j)) seqToUnseq[nInUse++] = static_cast<uint8_t>(i * 16 + j);
                    }
                if (!nInUse) return fail("empty symbol map");
                const int alphaSize = nInUse + 2;
                const int nGroups = static_cast<int>(br.Bits(3));
                if (nGroups < 2 || nGroups > 6) return fail("bad group count");
                const int nSelectors = static_cast<int>(br.Bits(15));
                if (nSelectors < 1) return fail("no selectors");
                std::vector<uint8_t> selector(static_cast<size_t>(nSelectors));
                {
                    uint8_t pos[6] = { 0, 1, 2, 3, 4, 5 };
                    for (int i = 0; i < nSelectors; ++i)
                    {
                        int j = 0;
                        while (br.Bits(1)) { if (++j >= nGroups) return fail("bad selector"); }
                        const uint8_t v = pos[j];
                        for (; j > 0; --j) pos[j] = pos[j - 1];
                        pos[0] = v;
                        selector[static_cast<size_t>(i)] = v;
                    }
                }
                // Huffman tables.
                int  limit[6][22] = {}, base[6][22] = {}, perm[6][258] = {}, minLen[6] = {};
                for (int g = 0; g < nGroups; ++g)
                {
                    uint8_t len[258];
                    int cur = static_cast<int>(br.Bits(5));
                    for (int s = 0; s < alphaSize; ++s)
                    {
                        for (;;)
                        {
                            if (cur < 1 || cur > 20) return fail("bad code length");
                            if (!br.Bits(1)) break;
                            cur += br.Bits(1) ? -1 : 1;
                        }
                        len[s] = static_cast<uint8_t>(cur);
                    }
                    int mn = 32, mx = 0;
                    for (int s = 0; s < alphaSize; ++s) { mn = (std::min)(mn, static_cast<int>(len[s])); mx = (std::max)(mx, static_cast<int>(len[s])); }
                    int pp = 0;
                    for (int l = mn; l <= mx; ++l) for (int s = 0; s < alphaSize; ++s) if (len[s] == l) perm[g][pp++] = s;
                    int count[22] = {};
                    for (int s = 0; s < alphaSize; ++s) ++count[len[s]];
                    int code = 0, idx = 0;
                    for (int l = mn; l <= mx; ++l)
                    {
                        base[g][l] = idx - code;                        // symbol index = code + base
                        code += count[l]; idx += count[l];
                        limit[g][l] = code - 1;
                        code <<= 1;
                    }
                    minLen[g] = mn;
                    for (int l = mx + 1; l < 22; ++l) limit[g][l] = 0x7FFFFFFF;
                    for (int l = 0; l < mn; ++l) limit[g][l] = -1;
                }
                // MTF + RLE2 decode.
                uint8_t mtf[256];
                for (int i = 0; i < nInUse; ++i) mtf[i] = static_cast<uint8_t>(i);
                uint32_t counts[256] = {};
                uint32_t nblock = 0;
                int groupNo = -1, groupPos = 0, g = 0;
                const int eob = nInUse + 1;
                uint32_t run = 0, runBit = 1;
                for (;;)
                {
                    if (groupPos == 0)
                    {
                        if (++groupNo >= nSelectors) return fail("selectors exhausted");
                        groupPos = 50;
                        g = selector[static_cast<size_t>(groupNo)];
                    }
                    --groupPos;
                    int len = minLen[g];
                    int code = static_cast<int>(br.Bits(len));
                    while (len <= 20 && code > limit[g][len]) { ++len; code = (code << 1) | static_cast<int>(br.Bits(1)); }
                    if (len > 20 || br.Over()) return fail("bad Huffman code");
                    const int pi = code + base[g][len];
                    if (pi < 0 || pi >= alphaSize) return fail("bad Huffman code");
                    const int sym = perm[g][pi];
                    if (sym <= 1)                                       // RUNA / RUNB
                    {
                        run += runBit << sym;
                        runBit <<= 1;
                        if (run > blockMax) return fail("run too long");
                        continue;
                    }
                    if (run)
                    {
                        const uint8_t b = seqToUnseq[mtf[0]];
                        if (nblock + run > blockMax) return fail("block overflow");
                        counts[b] += run;
                        while (run--) tt[nblock++] = b;
                        run = 0; runBit = 1;
                    }
                    if (sym == eob) break;
                    const int idx = sym - 1;
                    const uint8_t v = mtf[idx];
                    for (int k = idx; k > 0; --k) mtf[k] = mtf[k - 1];
                    mtf[0] = v;
                    const uint8_t b = seqToUnseq[v];
                    if (nblock >= blockMax) return fail("block overflow");
                    ++counts[b];
                    tt[nblock++] = b;
                }
                if (origPtr >= nblock) return fail("bad origin pointer");
                // Inverse BWT.
                uint32_t cf[256], sum = 0;
                for (int i = 0; i < 256; ++i) { cf[i] = sum; sum += counts[i]; }
                for (uint32_t i = 0; i < nblock; ++i) tt[cf[tt[i] & 0xFF]++] |= i << 8;
                uint32_t pos = tt[origPtr] >> 8;
                // Undo the initial run-length encoding: four equal bytes are followed by a repeat count.
                int same = 0, prev = -1;
                for (uint32_t i = 0; i < nblock; ++i)
                {
                    pos = tt[pos];
                    const uint8_t ch = static_cast<uint8_t>(pos & 0xFF);
                    pos >>= 8;
                    if (same == 4)
                    {
                        out.insert(out.end(), ch, static_cast<uint8_t>(prev));
                        same = 0; prev = -1;
                        continue;
                    }
                    if (ch == prev) ++same; else { same = 1; prev = ch; }
                    out.push_back(ch);
                }
                if (out.size() > (static_cast<size_t>(1) << 31)) return fail("output too large");
            }
            consumed = 1;
            if (br.Eof()) break;
        }
        (void)consumed;
        return !out.empty() || fail("no data");
    }

    // ================================================================================================================================
    //  12. COORDINATE SYSTEMS, RASTERS, TEXTURES, GEOMETRY CODECS (WKT / WKB / GeoPackage blobs)
    // ================================================================================================================================
    namespace
    {
        constexpr double kDegToRad = kPi / 180.0;

        // Krüger n-series coefficients of one ellipsoid (Karney 2011, order 4: sub-millimetre inside a UTM zone).
        struct TmSeries
        {
            double n, A, e, alpha[4], beta[4], delta[4];
            explicit TmSeries(double a, double invF)
            {
                const double f = invF > 0.0 ? 1.0 / invF : 0.0;
                n = f / (2.0 - f);
                e = std::sqrt(f * (2.0 - f));
                const double n2 = n * n, n3 = n2 * n, n4 = n3 * n;
                A = a / (1.0 + n) * (1.0 + n2 / 4.0 + n4 / 64.0);
                alpha[0] = n / 2.0 - 2.0 * n2 / 3.0 + 5.0 * n3 / 16.0 + 41.0 * n4 / 180.0;
                alpha[1] = 13.0 * n2 / 48.0 - 3.0 * n3 / 5.0 + 557.0 * n4 / 1440.0;
                alpha[2] = 61.0 * n3 / 240.0 - 103.0 * n4 / 140.0;
                alpha[3] = 49561.0 * n4 / 161280.0;
                beta[0] = n / 2.0 - 2.0 * n2 / 3.0 + 37.0 * n3 / 96.0 - n4 / 360.0;
                beta[1] = n2 / 48.0 + n3 / 15.0 - 437.0 * n4 / 1440.0;
                beta[2] = 17.0 * n3 / 480.0 - 37.0 * n4 / 840.0;
                beta[3] = 4397.0 * n4 / 161280.0;
                delta[0] = 2.0 * n - 2.0 * n2 / 3.0 - 2.0 * n3 + 116.0 * n4 / 45.0;
                delta[1] = 7.0 * n2 / 3.0 - 8.0 * n3 / 5.0 - 227.0 * n4 / 45.0;
                delta[2] = 56.0 * n3 / 15.0 - 136.0 * n4 / 35.0;
                delta[3] = 4279.0 * n4 / 630.0;
            }
            // lat / dLon in radians -> (xi, eta) of the conformal sphere, scaled by A
            void Forward(double lat, double dLon, double& xi, double& eta) const
            {
                const double s = std::sin(lat);
                const double t = std::sinh(std::atanh(s) - e * std::atanh(e * s));
                const double xp = std::atan2(t, std::cos(dLon));
                const double ep = std::atanh(std::sin(dLon) / std::sqrt(1.0 + t * t));
                xi = xp; eta = ep;
                for (int j = 1; j <= 4; ++j)
                {
                    xi  += alpha[j - 1] * std::sin(2.0 * j * xp) * std::cosh(2.0 * j * ep);
                    eta += alpha[j - 1] * std::cos(2.0 * j * xp) * std::sinh(2.0 * j * ep);
                }
            }
            void Inverse(double xi, double eta, double& lat, double& dLon) const
            {
                double xp = xi, ep = eta;
                for (int j = 1; j <= 4; ++j)
                {
                    xp -= beta[j - 1] * std::sin(2.0 * j * xi) * std::cosh(2.0 * j * eta);
                    ep -= beta[j - 1] * std::cos(2.0 * j * xi) * std::sinh(2.0 * j * eta);
                }
                const double chi = std::asin(std::sin(xp) / std::cosh(ep));
                lat = chi;
                for (int j = 1; j <= 4; ++j) lat += delta[j - 1] * std::sin(2.0 * j * chi);
                dLon = std::atan2(std::sinh(ep), std::cos(xp));
            }
        };

        // Case-insensitive search for `key` in a WKT / PROJ string; returns npos when absent.
        size_t FindNoCase(const std::string& hay, const char* key, size_t from = 0)
        {
            const size_t kl = std::strlen(key);
            if (hay.size() < kl) return std::string::npos;
            for (size_t i = from; i + kl <= hay.size(); ++i)
            {
                size_t j = 0;
                for (; j < kl; ++j)
                {
                    char a = hay[i + j], b = key[j];
                    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
                    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
                    if (a != b) break;
                }
                if (j == kl) return i;
            }
            return std::string::npos;
        }
        // Number following `key` (after any of  = " , [ and spaces): used for PROJ "+lon_0=" and WKT PARAMETER["name",value].
        bool NumberAfter(const std::string& s, size_t pos, double& v)
        {
            while (pos < s.size() && (s[pos] == '=' || s[pos] == '"' || s[pos] == ',' || s[pos] == '[' || s[pos] == ' ' || s[pos] == ']')) ++pos;
            size_t used = 0; bool ok = false;
            v = ParseNumber(std::string_view(s).substr(pos), used, ok);
            return ok;
        }
        bool WktParam(const std::string& s, const char* name, double& v)
        {
            const size_t p = FindNoCase(s, name);
            return p != std::string::npos && NumberAfter(s, p + std::strlen(name), v);
        }
    }

    bool CrsDef::FromEpsg(int code)
    {
        *this = CrsDef();
        auto utm = [&](int zone, bool south, double aa, double invf)
        {
            kind = Kind::TransverseMercator; a = aa; invF = invf;
            lon0 = -183.0 + 6.0 * zone; lat0 = 0.0; k0 = 0.9996; falseE = 500000.0; falseN = south ? 10000000.0 : 0.0;
        };
        constexpr double kGrs80 = 298.257222101, kWgs84 = 298.257223563;
        if (code == 4326 || code == 4269 || code == 4283 || code == 7844 || code == 4258 || code == 4617 || code == 4167 || code == 4979 || code == 4324 || code == 4019 || code == 4230 || code == 4312)
        { kind = Kind::Geographic; return true; }
        if (code == 3857 || code == 900913 || code == 3785 || code == 102100 || code == 102113) { kind = Kind::WebMercator; return true; }
        if (code >= 32601 && code <= 32660) { utm(code - 32600, false, 6378137.0, kWgs84); return true; }
        if (code >= 32701 && code <= 32760) { utm(code - 32700, true, 6378137.0, kWgs84); return true; }
        if (code >= 26901 && code <= 26923) { utm(code - 26900, false, 6378137.0, kGrs80); return true; }            // NAD83
        if (code >= 25828 && code <= 25838) { utm(code - 25800, false, 6378137.0, kGrs80); return true; }            // ETRS89
        if (code >= 28348 && code <= 28358) { utm(code - 28300, true, 6378137.0, kGrs80); return true; }             // GDA94 MGA
        if (code >= 7846 && code <= 7859)   { utm(code - 7800, true, 6378137.0, kGrs80); return true; }              // GDA2020 MGA
        if (code >= 32201 && code <= 32260) { utm(code - 32200, false, 6378137.0, kWgs84); return true; }
        if (code == 2193)                                                                                              // NZGD2000 / NZTM
        { kind = Kind::TransverseMercator; a = 6378137.0; invF = kGrs80; lon0 = 173.0; lat0 = 0.0; k0 = 0.9996; falseE = 1600000.0; falseN = 10000000.0; return true; }
        if (code == 27700)                                                                                             // British National Grid
        { kind = Kind::TransverseMercator; a = 6377563.396; invF = 299.3249646; lon0 = -2.0; lat0 = 49.0; k0 = 0.9996012717; falseE = 400000.0; falseN = -100000.0; return true; }
        if (code == 2154 || code == 3035 || code == 3034) { kind = Kind::Unknown; return false; }                      // Lambert: not supported
        kind = Kind::Unknown;
        return false;
    }

    bool CrsDef::Parse(std::string_view text)
    {
        const std::string s(text);
        *this = CrsDef();
        size_t b = 0, e = s.size();
        while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n' || s[b] == '\xEF' || s[b] == '\xBB' || s[b] == '\xBF')) ++b;
        while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n' || s[e - 1] == '\0')) --e;
        if (b >= e) { kind = Kind::Geographic; return true; }
        const std::string t = s.substr(b, e - b);

        if (FindNoCase(t, "crs84") != std::string::npos || FindNoCase(t, "crs:84") != std::string::npos) { kind = Kind::Geographic; return true; }
        if (t[0] >= '0' && t[0] <= '9') { size_t u; bool ok; const int c = static_cast<int>(ParseNumber(t, u, ok)); return ok && FromEpsg(c); }
        const bool isWkt = FindNoCase(t, "PROJCS") != std::string::npos || FindNoCase(t, "PROJCRS") != std::string::npos ||
                           FindNoCase(t, "GEOGCS") != std::string::npos || FindNoCase(t, "GEOGCRS") != std::string::npos ||
                           FindNoCase(t, "GEODCRS") != std::string::npos;
        const bool isProj = t[0] == '+' || FindNoCase(t, "+proj=") != std::string::npos;

        // "EPSG:32755", "urn:ogc:def:crs:EPSG::3857", "http://www.opengis.net/def/crs/EPSG/0/4326": the last number.
        if (!isWkt && !isProj && FindNoCase(t, "epsg") != std::string::npos)
        {
            size_t i = t.size();
            while (i > 0 && !(t[i - 1] >= '0' && t[i - 1] <= '9')) --i;
            size_t j = i;
            while (j > 0 && t[j - 1] >= '0' && t[j - 1] <= '9') --j;
            if (j < i) { size_t u; bool ok; const int c = static_cast<int>(ParseNumber(std::string_view(t).substr(j, i - j), u, ok)); if (ok && FromEpsg(c)) return true; }
            kind = Kind::Unknown;
            return false;
        }
        if (isProj)
        {
            double v = 0;
            const size_t pp = FindNoCase(t, "+proj=");
            const std::string proj = pp == std::string::npos ? std::string() : t.substr(pp + 6, t.find_first_of(" \t", pp + 6) == std::string::npos ? std::string::npos : t.find_first_of(" \t", pp + 6) - pp - 6);
            if (proj == "longlat" || proj == "latlong" || proj == "lonlat" || proj == "latlon") { kind = Kind::Geographic; return true; }
            if (proj == "webmerc" || (proj == "merc" && FindNoCase(t, "+a=6378137") != std::string::npos && FindNoCase(t, "+b=6378137") != std::string::npos)) { kind = Kind::WebMercator; return true; }
            if (FindNoCase(t, "+ellps=GRS80") != std::string::npos) invF = 298.257222101;
            if (FindNoCase(t, "+ellps=intl") != std::string::npos) { a = 6378388.0; invF = 297.0; }
            if (FindNoCase(t, "+ellps=airy") != std::string::npos) { a = 6377563.396; invF = 299.3249646; }
            if (FindNoCase(t, "+ellps=bessel") != std::string::npos) { a = 6377397.155; invF = 299.1528128; }
            if (FindNoCase(t, "+ellps=clrk66") != std::string::npos) { a = 6378206.4; invF = 294.9786982; }
            const size_t pa = FindNoCase(t, "+a=");   if (pa != std::string::npos && NumberAfter(t, pa + 3, v)) a = v;
            const size_t pr = FindNoCase(t, "+rf=");  if (pr != std::string::npos && NumberAfter(t, pr + 4, v)) invF = v;
            if (proj == "utm")
            {
                const size_t pz = FindNoCase(t, "+zone=");
                if (pz == std::string::npos || !NumberAfter(t, pz + 6, v)) { kind = Kind::Unknown; return false; }
                kind = Kind::TransverseMercator; lon0 = -183.0 + 6.0 * v; lat0 = 0.0; k0 = 0.9996; falseE = 500000.0;
                falseN = FindNoCase(t, "+south") != std::string::npos ? 10000000.0 : 0.0;
                return true;
            }
            if (proj == "tmerc")
            {
                kind = Kind::TransverseMercator;
                const size_t p0 = FindNoCase(t, "+lon_0="); if (p0 != std::string::npos && NumberAfter(t, p0 + 7, v)) lon0 = v;
                const size_t p1 = FindNoCase(t, "+lat_0="); if (p1 != std::string::npos && NumberAfter(t, p1 + 7, v)) lat0 = v;
                const size_t p2 = FindNoCase(t, "+k_0=");   if (p2 != std::string::npos && NumberAfter(t, p2 + 5, v)) k0 = v;
                const size_t p3 = FindNoCase(t, "+k=");     if (p3 != std::string::npos && NumberAfter(t, p3 + 3, v)) k0 = v;
                const size_t p4 = FindNoCase(t, "+x_0=");   if (p4 != std::string::npos && NumberAfter(t, p4 + 5, v)) falseE = v;
                const size_t p5 = FindNoCase(t, "+y_0=");   if (p5 != std::string::npos && NumberAfter(t, p5 + 5, v)) falseN = v;
                return true;
            }
            kind = Kind::Unknown;
            return false;
        }
        if (isWkt)
        {
            // 1. The projection's own EPSG code is the last AUTHORITY / ID of the string.
            const size_t pe = [&]() { size_t last = std::string::npos, p = 0; while ((p = FindNoCase(t, "\"EPSG\"", p)) != std::string::npos) { last = p; p += 6; } return last; }();
            if (pe != std::string::npos)
            {
                double v;
                if (NumberAfter(t, pe + 6, v) && FromEpsg(static_cast<int>(v))) return true;
            }
            // 2. Explicit parameters.
            const bool proj = FindNoCase(t, "PROJCS") != std::string::npos || FindNoCase(t, "PROJCRS") != std::string::npos;
            if (!proj) { kind = Kind::Geographic; return true; }                              // geographic WKT with an unknown code: degrees
            double v;
            const size_t sp = [&]() { size_t p = FindNoCase(t, "SPHEROID"); return p != std::string::npos ? p + 8 : (p = FindNoCase(t, "ELLIPSOID")) != std::string::npos ? p + 9 : std::string::npos; }();
            if (sp != std::string::npos)
            {
                const size_t c1 = t.find(',', sp);
                if (c1 != std::string::npos && NumberAfter(t, c1, v)) { a = v; const size_t c2 = t.find(',', c1 + 1); if (c2 != std::string::npos && NumberAfter(t, c2, v)) invF = v; }
            }
            if (FindNoCase(t, "Mercator_Auxiliary_Sphere") != std::string::npos || FindNoCase(t, "Pseudo-Mercator") != std::string::npos || FindNoCase(t, "Pseudo_Mercator") != std::string::npos ||
                FindNoCase(t, "Popular Visualisation") != std::string::npos || FindNoCase(t, "Popular_Visualisation") != std::string::npos)
            { kind = Kind::WebMercator; return true; }
            if (FindNoCase(t, "Transverse_Mercator") != std::string::npos || FindNoCase(t, "Transverse Mercator") != std::string::npos || FindNoCase(t, "Gauss_Kruger") != std::string::npos)
            {
                kind = Kind::TransverseMercator;
                if (WktParam(t, "central_meridian", v) || WktParam(t, "longitude of natural origin", v)) lon0 = v;
                if (WktParam(t, "latitude_of_origin", v) || WktParam(t, "latitude of natural origin", v)) lat0 = v;
                if (WktParam(t, "scale_factor", v) || WktParam(t, "scale factor at natural origin", v)) k0 = v;
                if (WktParam(t, "false_easting", v) || WktParam(t, "false easting", v)) falseE = v;
                if (WktParam(t, "false_northing", v) || WktParam(t, "false northing", v)) falseN = v;
                return true;
            }
        }
        kind = Kind::Unknown;
        return false;
    }

    bool CrsDef::ToGeo(double x, double y, double& lat, double& lon) const
    {
        switch (kind)
        {
            case Kind::Geographic: lon = x; lat = y; return true;
            case Kind::WebMercator:
            {
                constexpr double R = 6378137.0;
                lon = x / R / kDegToRad;
                lat = (2.0 * std::atan(std::exp(y / R)) - kPi / 2.0) / kDegToRad;
                return true;
            }
            case Kind::TransverseMercator:
            {
                const TmSeries s(a, invF);
                double xi0, eta0;
                s.Forward(lat0 * kDegToRad, 0.0, xi0, eta0);
                const double k = k0 * s.A;
                double la, dl;
                s.Inverse((y - falseN) / k + xi0, (x - falseE) / k, la, dl);
                lat = la / kDegToRad;
                lon = lon0 + dl / kDegToRad;
                return true;
            }
            default: return false;
        }
    }

    void CrsDef::FromGeo(double lat, double lon, double& x, double& y) const
    {
        switch (kind)
        {
            case Kind::WebMercator:
            {
                constexpr double R = 6378137.0;
                const double la = Clampf(static_cast<float>(lat), -85.0511f, 85.0511f) * kDegToRad;
                x = R * lon * kDegToRad;
                y = R * std::log(std::tan(kPi / 4.0 + la / 2.0));
                return;
            }
            case Kind::TransverseMercator:
            {
                const TmSeries s(a, invF);
                double xi0, eta0, xi, eta;
                s.Forward(lat0 * kDegToRad, 0.0, xi0, eta0);
                s.Forward(lat * kDegToRad, (lon - lon0) * kDegToRad, xi, eta);
                const double k = k0 * s.A;
                x = falseE + k * eta;
                y = falseN + k * (xi - xi0);
                return;
            }
            default: x = lon; y = lat; return;
        }
    }

    // ---- GeoRaster ------------------------------------------------------------------------------------------------------------------
    bool GeoRaster::Prepare()
    {
        const double det = geo[0] * geo[4] - geo[1] * geo[3];
        if (std::fabs(det) < 1e-30 || width <= 0 || height <= 0) return false;
        // pixel = M^-1 * (xy - t)  with M = [[g0, g1], [g3, g4]], t = (g2, g5)
        inv[0] =  geo[4] / det;  inv[1] = -geo[1] / det;  inv[2] = -(inv[0] * geo[2] + inv[1] * geo[5]);
        inv[3] = -geo[3] / det;  inv[4] =  geo[0] / det;  inv[5] = -(inv[3] * geo[2] + inv[4] * geo[5]);
        return true;
    }
    void GeoRaster::Bounds(double& minLat, double& minLon, double& maxLat, double& maxLon) const
    {
        minLat = minLon = 1e9; maxLat = maxLon = -1e9;
        const double cs[4][2] = { { 0.0, 0.0 }, { static_cast<double>(width), 0.0 }, { 0.0, static_cast<double>(height) }, { static_cast<double>(width), static_cast<double>(height) } };
        for (const auto& c : cs)
        {
            const double x = geo[0] * c[0] + geo[1] * c[1] + geo[2], y = geo[3] * c[0] + geo[4] * c[1] + geo[5];
            double la, lo;
            if (!crs.ToGeo(x, y, la, lo)) continue;
            minLat = (std::min)(minLat, la); maxLat = (std::max)(maxLat, la);
            minLon = (std::min)(minLon, lo); maxLon = (std::max)(maxLon, lo);
        }
    }
    bool GeoRaster::PixelFromGeo(double lat, double lon, double& col, double& row) const
    {
        double x, y;
        crs.FromGeo(lat, lon, x, y);
        col = inv[0] * x + inv[1] * y + inv[2];
        row = inv[3] * x + inv[4] * y + inv[5];
        return col >= 0.0 && row >= 0.0 && col < width && row < height;
    }
    bool GeoRaster::SampleRgba(double lat, double lon, uint32_t& out) const
    {
        double c, r;
        if (rgba.empty() || !PixelFromGeo(lat, lon, c, r)) return false;
        c -= 0.5; r -= 0.5;
        int x0 = static_cast<int>(std::floor(c)), y0 = static_cast<int>(std::floor(r));
        const float fx = static_cast<float>(c - x0), fy = static_cast<float>(r - y0);
        const int x1 = Clampi(x0 + 1, 0, width - 1), y1 = Clampi(y0 + 1, 0, height - 1);
        x0 = Clampi(x0, 0, width - 1); y0 = Clampi(y0, 0, height - 1);
        const uint8_t* p00 = &rgba[(static_cast<size_t>(y0) * width + x0) * 4];
        const uint8_t* p10 = &rgba[(static_cast<size_t>(y0) * width + x1) * 4];
        const uint8_t* p01 = &rgba[(static_cast<size_t>(y1) * width + x0) * 4];
        const uint8_t* p11 = &rgba[(static_cast<size_t>(y1) * width + x1) * 4];
        if (p00[3] == 0 && p10[3] == 0 && p01[3] == 0 && p11[3] == 0) return false;          // transparent: no imagery here
        int ch[4];
        for (int i = 0; i < 4; ++i)
        {
            const float top = p00[i] + (p10[i] - p00[i]) * fx, bot = p01[i] + (p11[i] - p01[i]) * fx;
            ch[i] = static_cast<int>(top + (bot - top) * fy + 0.5f);
        }
        out = Rgba(ch[0], ch[1], ch[2], ch[3]);
        return true;
    }
    bool GeoRaster::SampleElevation(double lat, double lon, float& metres) const
    {
        double c, r;
        if (elevation.empty() || !PixelFromGeo(lat, lon, c, r)) return false;
        c -= 0.5; r -= 0.5;
        int x0 = static_cast<int>(std::floor(c)), y0 = static_cast<int>(std::floor(r));
        const float fx = static_cast<float>(c - x0), fy = static_cast<float>(r - y0);
        const int x1 = Clampi(x0 + 1, 0, width - 1), y1 = Clampi(y0 + 1, 0, height - 1);
        x0 = Clampi(x0, 0, width - 1); y0 = Clampi(y0, 0, height - 1);
        const float v[4] = { elevation[static_cast<size_t>(y0) * width + x0], elevation[static_cast<size_t>(y0) * width + x1],
                             elevation[static_cast<size_t>(y1) * width + x0], elevation[static_cast<size_t>(y1) * width + x1] };
        bool bad[4]; int good = 0; float sum = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            bad[i] = (hasNoData && std::fabs(v[i] - noData) < 0.5f) || v[i] != v[i] || v[i] < -11000.0f || v[i] > 9000.0f;
            if (!bad[i]) { ++good; sum += v[i]; }
        }
        if (!good) return false;
        if (good < 4) { metres = sum / static_cast<float>(good); return true; }              // on a no-data edge: average of the valid corners
        const float top = v[0] + (v[1] - v[0]) * fx, bot = v[2] + (v[3] - v[2]) * fx;
        metres = top + (bot - top) * fy;
        return true;
    }

    // ---- MapTexture -----------------------------------------------------------------------------------------------------------------
    bool MapTexture::Sample(float x, float z, uint32_t& out) const
    {
        if (rgba.empty() || maxX <= minX || maxZ <= minZ) return false;
        const float u = (x - minX) / (maxX - minX) * static_cast<float>(width) - 0.5f;
        const float v = (maxZ - z) / (maxZ - minZ) * static_cast<float>(height) - 0.5f;
        int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
        const float fx = u - static_cast<float>(x0), fy = v - static_cast<float>(y0);
        const int x1 = Clampi(x0 + 1, 0, width - 1), y1 = Clampi(y0 + 1, 0, height - 1);
        x0 = Clampi(x0, 0, width - 1); y0 = Clampi(y0, 0, height - 1);
        const uint32_t a = rgba[static_cast<size_t>(y0) * width + x0], b = rgba[static_cast<size_t>(y0) * width + x1];
        const uint32_t c = rgba[static_cast<size_t>(y1) * width + x0], d = rgba[static_cast<size_t>(y1) * width + x1];
        out = MixRgba(MixRgba(a, b, fx), MixRgba(c, d, fx), fy);
        return true;
    }

    // ================================================================================================================================
    //  GEOMETRY CODECS  (features are held in SOURCE CRS units until emitted)
    // ================================================================================================================================
    namespace
    {
        struct GeoPt { double x = 0.0, y = 0.0, z = 0.0; bool hasZ = false; };
        using GeoLine = std::vector<GeoPt>;
        struct GeoPoly { std::vector<GeoLine> rings; };                                  // rings[0] outer, the rest holes
        struct GeoFeature
        {
            std::vector<GeoPt>   points;
            std::vector<GeoLine> lines;
            std::vector<GeoPoly> polys;
            std::vector<std::pair<std::string, std::string>> attrs;                       // already OSM-style or raw column names
            bool Empty() const { return points.empty() && lines.empty() && polys.empty(); }
        };

        // ---- WKB (ISO, EWKB, GeoPackage) ----
        struct WkbReader
        {
            const uint8_t* p; size_t n, pos = 0; bool ok = true;
            WkbReader(const uint8_t* d, size_t len) : p(d), n(len) {}
            bool Need(size_t k) { if (pos + k > n) { ok = false; return false; } return true; }
            uint32_t U32(bool le) { if (!Need(4)) return 0; const uint32_t v = le ? Le32(p + pos) : Be32(p + pos); pos += 4; return v; }
            double F64(bool le) { if (!Need(8)) return 0.0; const double v = le ? LeF64(p + pos) : BeF64(p + pos); pos += 8; return v; }
            void Geometry(GeoFeature& f, int depth)
            {
                if (!Need(5) || depth > 8) { ok = false; return; }
                const bool le = p[pos++] == 1;
                uint32_t type = U32(le);
                bool hasZ = false, hasM = false;
                if (type & 0x80000000u) hasZ = true;
                if (type & 0x40000000u) hasM = true;
                if (type & 0x20000000u) U32(le);                                         // EWKB SRID
                type &= 0x0FFFFFFFu;
                if (type >= 3000) { hasZ = hasM = true; type -= 3000; } else if (type >= 2000) { hasM = true; type -= 2000; } else if (type >= 1000) { hasZ = true; type -= 1000; }
                auto pt = [&](GeoPt& g) { g.x = F64(le); g.y = F64(le); if (hasZ) { g.z = F64(le); g.hasZ = true; } if (hasM) F64(le); };
                auto line = [&](GeoLine& l)
                {
                    const uint32_t c = U32(le);
                    if (!ok || c > (n - pos) / 16) { ok = false; return; }
                    l.resize(c);
                    for (uint32_t i = 0; i < c && ok; ++i) pt(l[i]);
                };
                switch (type)
                {
                    case 1: { GeoPt g; pt(g); if (ok && g.x == g.x && g.y == g.y) f.points.push_back(g); break; }       // NaN point = empty
                    case 2: { GeoLine l; line(l); if (ok && l.size() >= 2) f.lines.push_back(std::move(l)); break; }
                    case 3:
                    {
                        const uint32_t rc = U32(le);
                        if (!ok || rc > (n - pos) / 4 + 1) { ok = false; break; }
                        GeoPoly pg;
                        for (uint32_t r = 0; r < rc && ok; ++r) { GeoLine l; line(l); if (l.size() >= 3) pg.rings.push_back(std::move(l)); }
                        if (ok && !pg.rings.empty()) f.polys.push_back(std::move(pg));
                        break;
                    }
                    case 4: case 5: case 6: case 7:                                      // multi* and collections: nested geometries
                    {
                        const uint32_t c = U32(le);
                        if (!ok || c > (n - pos) / 5 + 1) { ok = false; break; }
                        for (uint32_t i = 0; i < c && ok; ++i) Geometry(f, depth + 1);
                        break;
                    }
                    default: ok = false; break;                                          // curves / surfaces / TIN: not supported
                }
            }
        };
        bool ParseWkb(const uint8_t* d, size_t n, GeoFeature& f) { WkbReader r(d, n); r.Geometry(f, 0); return r.ok && !f.Empty(); }

        // GeoPackage geometry blob = "GP" header + WKB.  `srs` receives the header's srs_id.
        bool ParseGpkgGeometry(const uint8_t* d, size_t n, GeoFeature& f, int& srs)
        {
            if (n < 8 || d[0] != 'G' || d[1] != 'P') return n > 5 && ParseWkb(d, n, f);   // some writers store plain WKB
            const uint8_t flags = d[3];
            const bool le = (flags & 1) != 0;
            if (flags & 0x10) return false;                                              // empty geometry
            srs = static_cast<int>(le ? Le32(d + 4) : Be32(d + 4));
            static const int kEnv[8] = { 0, 32, 48, 48, 64, 0, 0, 0 };
            const int env = kEnv[(flags >> 1) & 7];
            const size_t off = 8 + static_cast<size_t>(env);
            return off < n && ParseWkb(d + off, n - off, f);
        }

        // ---- WKT ----
        struct WktReader
        {
            const char* p; const char* e; bool ok = true;
            WktReader(const char* b, const char* en) : p(b), e(en) {}
            void Skip() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
            bool Eat(char c) { Skip(); if (p < e && *p == c) { ++p; return true; } return false; }
            std::string Word() { Skip(); std::string w; while (p < e && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) w += static_cast<char>(*p++ | 0x20); return w; }
            bool Num(double& v) { Skip(); size_t used = 0; bool good = false; v = ParseNumber(std::string_view(p, static_cast<size_t>(e - p)), used, good); if (!good) return false; p += used; return true; }
            bool Pt(GeoPt& g)
            {
                if (!Num(g.x) || !Num(g.y)) return false;
                double z;
                Skip();
                if (p < e && (*p == '-' || *p == '+' || *p == '.' || (*p >= '0' && *p <= '9'))) { if (Num(z)) { g.z = z; g.hasZ = true; } }
                Skip();
                if (p < e && (*p == '-' || *p == '+' || *p == '.' || (*p >= '0' && *p <= '9'))) { double m; Num(m); }
                return true;
            }
            bool PtList(GeoLine& l)
            {
                if (!Eat('(')) return false;
                do { GeoPt g; if (!Pt(g)) return false; l.push_back(g); } while (Eat(','));
                return Eat(')');
            }
            bool PolyBody(GeoPoly& pg)
            {
                if (!Eat('(')) return false;
                do { GeoLine l; if (!PtList(l)) return false; if (l.size() >= 3) pg.rings.push_back(std::move(l)); } while (Eat(','));
                return Eat(')');
            }
            bool Geom(GeoFeature& f, int depth)
            {
                if (depth > 6) return false;
                std::string w = Word();
                if (w.empty()) return false;
                Skip();
                if (p < e && (*p == 'z' || *p == 'Z' || *p == 'm' || *p == 'M')) { Word(); }       // "POINT Z (...)", "POINTZ", "POINT ZM"
                Skip();
                if (p + 5 <= e && (p[0] == 'E' || p[0] == 'e') && (p[1] == 'M' || p[1] == 'm')) { Word(); return true; }   // EMPTY
                if (w == "point")        { if (!Eat('(')) return false; GeoPt g; if (!Pt(g)) return false; f.points.push_back(g); return Eat(')'); }
                if (w == "linestring" || w == "linearring") { GeoLine l; if (!PtList(l)) return false; if (l.size() >= 2) f.lines.push_back(std::move(l)); return true; }
                if (w == "polygon")      { GeoPoly pg; if (!PolyBody(pg)) return false; if (!pg.rings.empty()) f.polys.push_back(std::move(pg)); return true; }
                if (w == "multipoint")
                {
                    if (!Eat('(')) return false;
                    do { const bool paren = Eat('('); GeoPt g; if (!Pt(g)) return false; f.points.push_back(g); if (paren && !Eat(')')) return false; } while (Eat(','));
                    return Eat(')');
                }
                if (w == "multilinestring") { if (!Eat('(')) return false; do { GeoLine l; if (!PtList(l)) return false; if (l.size() >= 2) f.lines.push_back(std::move(l)); } while (Eat(',')); return Eat(')'); }
                if (w == "multipolygon")    { if (!Eat('(')) return false; do { GeoPoly pg; if (!PolyBody(pg)) return false; if (!pg.rings.empty()) f.polys.push_back(std::move(pg)); } while (Eat(',')); return Eat(')'); }
                if (w == "geometrycollection") { if (!Eat('(')) return false; do { if (!Geom(f, depth + 1)) return false; } while (Eat(',')); return Eat(')'); }
                return false;
            }
        };
        bool ParseWkt(std::string_view s, GeoFeature& f)
        {
            WktReader r(s.data(), s.data() + s.size());
            return r.Geom(f, 0) && !f.Empty();
        }
    }

    // ================================================================================================================================
    //  15. IMAGE DECODERS  (PNG, baseline JPEG, TIFF / GeoTIFF) - what QGIS writes for imagery and elevation rasters
    //      Progressive / arithmetic JPEG, JPEG-in-TIFF, tiled-planar TIFF and other formats go through ImageDecoder (SetImageDecoder).
    // ================================================================================================================================
    namespace
    {
        // ---- PNG -------------------------------------------------------------------------------------------------------------------
        bool DecodePng(const uint8_t* d, size_t n, int& W, int& H, std::vector<uint8_t>& rgba)
        {
            static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
            if (n < 33 || std::memcmp(d, sig, 8) != 0) return false;
            int depth = 0, ctype = 0, interlace = 0;
            std::vector<uint8_t> idat, plte, trns;
            size_t p = 8;
            bool gotHeader = false;
            while (p + 12 <= n)
            {
                const uint32_t len = Be32(d + p); const uint8_t* t = d + p + 4;
                if (len > n - p - 12) return false;
                const uint8_t* body = d + p + 8;
                if (std::memcmp(t, "IHDR", 4) == 0 && len >= 13)
                {
                    W = static_cast<int>(Be32(body)); H = static_cast<int>(Be32(body + 4)); depth = body[8]; ctype = body[9]; interlace = body[12];
                    gotHeader = true;
                }
                else if (std::memcmp(t, "PLTE", 4) == 0) plte.assign(body, body + len);
                else if (std::memcmp(t, "tRNS", 4) == 0) trns.assign(body, body + len);
                else if (std::memcmp(t, "IDAT", 4) == 0) idat.insert(idat.end(), body, body + len);
                else if (std::memcmp(t, "IEND", 4) == 0) break;
                p += 12 + len;
            }
            if (!gotHeader || W <= 0 || H <= 0 || static_cast<int64_t>(W) * H > 120ll * 1000 * 1000 || interlace != 0) return false;   // Adam7: not supported
            int channels;
            switch (ctype) { case 0: channels = 1; break; case 2: channels = 3; break; case 3: channels = 1; break; case 4: channels = 2; break; case 6: channels = 4; break; default: return false; }
            if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) return false;
            const size_t bitsPP = static_cast<size_t>(channels) * depth, rowBytes = (static_cast<size_t>(W) * bitsPP + 7) / 8, bpp = (std::max)(static_cast<size_t>(1), bitsPP / 8);
            std::vector<uint8_t> raw;
            if (!OSMImporter::Inflate(idat.data(), idat.size(), raw, (rowBytes + 1) * static_cast<size_t>(H), true) || raw.size() < (rowBytes + 1) * static_cast<size_t>(H)) return false;
            // unfilter in place
            for (int y = 0; y < H; ++y)
            {
                uint8_t* row = raw.data() + static_cast<size_t>(y) * (rowBytes + 1);
                const uint8_t ft = row[0]; uint8_t* cur = row + 1;
                const uint8_t* prev = y ? raw.data() + static_cast<size_t>(y - 1) * (rowBytes + 1) + 1 : nullptr;
                for (size_t i = 0; i < rowBytes; ++i)
                {
                    const int a = i >= bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0, c2 = (prev && i >= bpp) ? prev[i - bpp] : 0;
                    int pred = 0;
                    switch (ft)
                    {
                        case 1: pred = a; break;
                        case 2: pred = b; break;
                        case 3: pred = (a + b) >> 1; break;
                        case 4: { const int pp = a + b - c2, pa = std::abs(pp - a), pb = std::abs(pp - b), pc = std::abs(pp - c2); pred = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c2); break; }
                        default: break;
                    }
                    cur[i] = static_cast<uint8_t>(cur[i] + pred);
                }
            }
            rgba.assign(static_cast<size_t>(W) * H * 4, 255);
            auto sample = [&](const uint8_t* row, size_t idx) -> int                  // idx-th sample of the row, scaled to 0..255 for gray / colour (raw index for palette)
            {
                if (depth == 8) return row[idx];
                if (depth == 16) return row[idx * 2];
                const size_t bit = idx * static_cast<size_t>(depth);
                const int v = (row[bit >> 3] >> (8 - depth - static_cast<int>(bit & 7))) & ((1 << depth) - 1);
                return ctype == 3 ? v : v * 255 / ((1 << depth) - 1);
            };
            for (int y = 0; y < H; ++y)
            {
                const uint8_t* row = raw.data() + static_cast<size_t>(y) * (rowBytes + 1) + 1;
                uint8_t* o = &rgba[static_cast<size_t>(y) * W * 4];
                for (int x = 0; x < W; ++x, o += 4)
                {
                    const size_t s = static_cast<size_t>(x) * channels;
                    switch (ctype)
                    {
                        case 0: o[0] = o[1] = o[2] = static_cast<uint8_t>(sample(row, s)); break;
                        case 2: o[0] = static_cast<uint8_t>(sample(row, s)); o[1] = static_cast<uint8_t>(sample(row, s + 1)); o[2] = static_cast<uint8_t>(sample(row, s + 2)); break;
                        case 3:
                        {
                            const size_t i = static_cast<size_t>(sample(row, s));
                            if (i * 3 + 2 < plte.size()) { o[0] = plte[i * 3]; o[1] = plte[i * 3 + 1]; o[2] = plte[i * 3 + 2]; }
                            if (i < trns.size()) o[3] = trns[i];
                            break;
                        }
                        case 4: o[0] = o[1] = o[2] = static_cast<uint8_t>(sample(row, s)); o[3] = static_cast<uint8_t>(sample(row, s + 1)); break;
                        default: o[0] = static_cast<uint8_t>(sample(row, s)); o[1] = static_cast<uint8_t>(sample(row, s + 1)); o[2] = static_cast<uint8_t>(sample(row, s + 2)); o[3] = static_cast<uint8_t>(sample(row, s + 3)); break;
                    }
                }
            }
            return true;
        }

        // ---- baseline JPEG ---------------------------------------------------------------------------------------------------------------
        struct JpegHuff
        {
            uint8_t vals[256] = {}; int32_t maxcode[18] = {}, valptr[17] = {}, mincode[17] = {}; bool ok = false;
            void Build(const uint8_t* counts, const uint8_t* v, int nv)
            {
                std::memcpy(vals, v, static_cast<size_t>(nv));
                int code = 0, k = 0;
                for (int l = 1; l <= 16; ++l)
                {
                    valptr[l] = k; mincode[l] = code;
                    code += counts[l - 1]; k += counts[l - 1];
                    maxcode[l] = counts[l - 1] ? code - 1 : -1;
                    code <<= 1;
                }
                maxcode[17] = 0x7FFFFFFF; ok = true;
            }
        };
        struct JpegComp { int id = 0, h = 1, v = 1, tq = 0, td = 0, ta = 0, pred = 0, bw = 0, bh = 0; std::vector<uint8_t> pix; };
        struct JpegBits
        {
            const uint8_t* p; const uint8_t* e; int cur = 0, cnt = 0;
            int Bit()
            {
                if (cnt == 0)
                {
                    int b = 0;
                    if (p < e)
                    {
                        b = *p++;
                        if (b == 0xFF) { if (p < e && *p == 0) ++p; else { --p; b = 0; } }          // marker: feed zeros, stay on it
                    }
                    cur = b; cnt = 8;
                }
                --cnt;
                return (cur >> cnt) & 1;
            }
            int Receive(int n) { int v = 0; while (n--) v = (v << 1) | Bit(); return v; }
            void Reset() { cnt = 0; }
        };
        int JpegDecodeSym(JpegBits& br, const JpegHuff& h)
        {
            int code = 0;
            for (int l = 1; l <= 16; ++l)
            {
                code = (code << 1) | br.Bit();
                if (h.maxcode[l] >= 0 && code <= h.maxcode[l]) return h.vals[(h.valptr[l] + code - h.mincode[l]) & 255];
            }
            return -1;
        }
        bool DecodeJpeg(const uint8_t* d, size_t n, int& W, int& H, std::vector<uint8_t>& rgba)
        {
            static const uint8_t kZig[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                                              35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
            if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
            uint16_t qt[4][64] = {};
            JpegHuff dc[4], ac[4];
            std::vector<JpegComp> comps;
            int restart = 0, hmax = 1, vmax = 1;
            size_t p = 2;
            bool gotSof = false, decoded = false;
            while (p + 4 <= n && !decoded)
            {
                if (d[p] != 0xFF) { ++p; continue; }
                const uint8_t m = d[p + 1];
                if (m == 0xFF) { ++p; continue; }
                if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { p += 2; continue; }
                if (m == 0xD9) break;
                const size_t len = Be16(d + p + 2);
                if (len < 2 || p + 2 + len > n) return false;
                const uint8_t* s = d + p + 4; const uint8_t* se = d + p + 2 + len;
                if (m == 0xDB)
                {
                    while (s < se) { const int pq = s[0] >> 4, tq = s[0] & 15; ++s; if (tq > 3) return false; for (int i = 0; i < 64; ++i) { if (pq) { if (s + 2 > se) return false; qt[tq][kZig[i]] = Be16(s); s += 2; } else { if (s >= se) return false; qt[tq][kZig[i]] = *s++; } } }
                }
                else if (m == 0xC4)
                {
                    while (s + 17 <= se)
                    {
                        const int tc = s[0] >> 4, th = s[0] & 15; const uint8_t* counts = s + 1; int total = 0;
                        for (int i = 0; i < 16; ++i) total += counts[i];
                        if (total > 256 || th > 3 || s + 17 + total > se) return false;
                        (tc ? ac[th] : dc[th]).Build(counts, s + 17, total);
                        s += 17 + total;
                    }
                }
                else if (m == 0xDD) { if (len >= 4) restart = Be16(s); }
                else if (m == 0xC0 || m == 0xC1)
                {
                    if (s[0] != 8 || len < 8) return false;
                    H = Be16(s + 1); W = Be16(s + 3);
                    const int nc = s[5];
                    if ((nc != 1 && nc != 3) || W <= 0 || H <= 0 || static_cast<int64_t>(W) * H > 120ll * 1000 * 1000 || 6 + nc * 3 > static_cast<int>(len) - 2) return false;
                    comps.assign(static_cast<size_t>(nc), JpegComp());
                    for (int i = 0; i < nc; ++i)
                    {
                        comps[static_cast<size_t>(i)].id = s[6 + i * 3]; comps[static_cast<size_t>(i)].h = s[7 + i * 3] >> 4; comps[static_cast<size_t>(i)].v = s[7 + i * 3] & 15; comps[static_cast<size_t>(i)].tq = s[8 + i * 3] & 3;
                        if (comps[static_cast<size_t>(i)].h < 1 || comps[static_cast<size_t>(i)].h > 4 || comps[static_cast<size_t>(i)].v < 1 || comps[static_cast<size_t>(i)].v > 4) return false;
                        hmax = (std::max)(hmax, comps[static_cast<size_t>(i)].h); vmax = (std::max)(vmax, comps[static_cast<size_t>(i)].v);
                    }
                    gotSof = true;
                }
                else if (m >= 0xC2 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) return false;      // progressive / lossless / arithmetic: not supported
                else if (m == 0xDA)
                {
                    if (!gotSof) return false;
                    const int ns = s[0];
                    std::vector<int> order;
                    for (int i = 0; i < ns; ++i)
                        for (size_t k = 0; k < comps.size(); ++k)
                            if (comps[k].id == s[1 + i * 2]) { comps[k].td = (s[2 + i * 2] >> 4) & 3; comps[k].ta = s[2 + i * 2] & 3; order.push_back(static_cast<int>(k)); }
                    if (order.empty() || static_cast<int>(order.size()) != ns || order.size() != comps.size()) return false;     // single interleaved scan only
                    const int mcuW = 8 * hmax, mcuH = 8 * vmax, mcusX = (W + mcuW - 1) / mcuW, mcusY = (H + mcuH - 1) / mcuH;
                    for (JpegComp& c : comps) { c.bw = mcusX * c.h * 8; c.bh = mcusY * c.v * 8; c.pix.assign(static_cast<size_t>(c.bw) * c.bh, 0); c.pred = 0; }
                    // cosine table for the separable float IDCT
                    static float cosT[8][8]; static bool init = false;
                    if (!init) { for (int x = 0; x < 8; ++x) for (int u = 0; u < 8; ++u) cosT[x][u] = static_cast<float>((u == 0 ? 0.35355339059327373 : 0.5) * std::cos((2 * x + 1) * u * kPi / 16.0)); init = true; }
                    JpegBits br{ d + p + 2 + len, d + n };
                    int untilRestart = restart;
                    for (int my = 0; my < mcusY; ++my)
                        for (int mx = 0; mx < mcusX; ++mx)
                        {
                            if (restart && untilRestart == 0)
                            {
                                br.Reset();
                                while (br.p + 1 < br.e && !(br.p[0] == 0xFF && br.p[1] >= 0xD0 && br.p[1] <= 0xD7)) ++br.p;             // skip to RSTn
                                if (br.p + 1 < br.e) br.p += 2;
                                for (JpegComp& c : comps) c.pred = 0;
                                untilRestart = restart;
                            }
                            --untilRestart;
                            for (int ci : order)
                            {
                                JpegComp& c = comps[static_cast<size_t>(ci)];
                                for (int by = 0; by < c.v; ++by)
                                    for (int bx = 0; bx < c.h; ++bx)
                                    {
                                        int blk[64] = {};
                                        const int t = JpegDecodeSym(br, dc[c.td]);
                                        if (t < 0 || t > 16) return false;
                                        int diff = t ? br.Receive(t) : 0;
                                        if (t && diff < (1 << (t - 1))) diff -= (1 << t) - 1;
                                        c.pred += diff;
                                        blk[0] = c.pred * qt[c.tq][0];
                                        for (int k = 1; k < 64;)
                                        {
                                            const int rs = JpegDecodeSym(br, ac[c.ta]);
                                            if (rs < 0) return false;
                                            const int r = rs >> 4, sz = rs & 15;
                                            if (sz == 0) { if (r == 15) { k += 16; continue; } break; }
                                            k += r;
                                            if (k > 63) break;
                                            int v = br.Receive(sz);
                                            if (v < (1 << (sz - 1))) v -= (1 << sz) - 1;
                                            blk[kZig[k]] = v * qt[c.tq][kZig[k]];
                                            ++k;
                                        }
                                        // IDCT: rows then columns
                                        float tmp[64];
                                        for (int y = 0; y < 8; ++y)
                                            for (int x = 0; x < 8; ++x)
                                            {
                                                float s2 = 0.0f;
                                                for (int u = 0; u < 8; ++u) s2 += cosT[x][u] * static_cast<float>(blk[y * 8 + u]);
                                                tmp[y * 8 + x] = s2;
                                            }
                                        const int ox = (mx * c.h + bx) * 8, oy = (my * c.v + by) * 8;
                                        for (int x = 0; x < 8; ++x)
                                            for (int y = 0; y < 8; ++y)
                                            {
                                                float s2 = 0.0f;
                                                for (int v2 = 0; v2 < 8; ++v2) s2 += cosT[y][v2] * tmp[v2 * 8 + x];
                                                const int val = static_cast<int>(std::lround(s2)) + 128;
                                                c.pix[static_cast<size_t>(oy + y) * c.bw + (ox + x)] = static_cast<uint8_t>(val < 0 ? 0 : (val > 255 ? 255 : val));
                                            }
                                    }
                            }
                        }
                    decoded = true;
                    break;
                }
                p += 2 + len;
            }
            if (!decoded) return false;
            rgba.assign(static_cast<size_t>(W) * H * 4, 255);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                {
                    uint8_t* o = &rgba[(static_cast<size_t>(y) * W + x) * 4];
                    auto at = [&](const JpegComp& c) { return static_cast<float>(c.pix[static_cast<size_t>(y * c.v / vmax) * c.bw + static_cast<size_t>(x * c.h / hmax)]); };
                    if (comps.size() == 1) { o[0] = o[1] = o[2] = static_cast<uint8_t>(at(comps[0])); continue; }
                    const float Y = at(comps[0]), cb = at(comps[1]) - 128.0f, cr = at(comps[2]) - 128.0f;
                    o[0] = static_cast<uint8_t>(Clampi(static_cast<int>(Y + 1.402f * cr + 0.5f), 0, 255));
                    o[1] = static_cast<uint8_t>(Clampi(static_cast<int>(Y - 0.344136f * cb - 0.714136f * cr + 0.5f), 0, 255));
                    o[2] = static_cast<uint8_t>(Clampi(static_cast<int>(Y + 1.772f * cb + 0.5f), 0, 255));
                }
            return true;
        }

        // ---- TIFF / GeoTIFF ---------------------------------------------------------------------------------------------------------------
        struct TiffImage
        {
            int width = 0, height = 0;
            std::vector<uint8_t> rgba;                 // imagery
            std::vector<float>   elevation;            // single-band 16 / 32 / 64-bit rasters
            bool   hasNoData = false; float noData = 0.0f;
            bool   hasGeo = false; double geo[6] = { 0, 0, 0, 0, 0, 0 };
            CrsDef crs; bool hasCrs = false;
        };
        bool TiffLzw(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expect)
        {
            out.clear(); out.reserve(expect);
            struct Ent { int prefix; uint8_t ch; uint16_t len; };
            std::vector<Ent> tab(4096);
            int next = 258, bits = 9; uint32_t buf = 0; int cnt = 0; size_t pos = 0; int prev = -1;
            std::vector<uint8_t> tmp;
            auto emit = [&](int code) -> uint8_t                                   // writes the string of `code`, returns its first byte
            {
                tmp.clear();
                while (code >= 258) { tmp.push_back(tab[static_cast<size_t>(code)].ch); code = tab[static_cast<size_t>(code)].prefix; }
                tmp.push_back(static_cast<uint8_t>(code));
                for (size_t i = tmp.size(); i-- > 0;) out.push_back(tmp[i]);
                return tmp.back();
            };
            for (;;)
            {
                while (cnt < bits && pos < n) { buf = (buf << 8) | src[pos++]; cnt += 8; }
                if (cnt < bits) break;
                const int code = static_cast<int>((buf >> (cnt - bits)) & ((1u << bits) - 1)); cnt -= bits;
                if (code == 257) break;
                if (code == 256) { next = 258; bits = 9; prev = -1; continue; }
                if (prev < 0) { if (code > 255) return false; out.push_back(static_cast<uint8_t>(code)); prev = code; continue; }
                uint8_t first;
                if (code < next) { first = emit(code); }
                else if (code == next) { const uint8_t f = [&]() { int c2 = prev; while (c2 >= 258) c2 = tab[static_cast<size_t>(c2)].prefix; return static_cast<uint8_t>(c2); }(); first = emit(prev); out.push_back(f); }
                else return false;
                if (next < 4096) { tab[static_cast<size_t>(next)] = { prev, first, 0 }; ++next; }
                if (next + 1 >= (1 << bits) && bits < 12) ++bits;                  // "early change"
                prev = code;
                if (out.size() > expect + 65536) break;
            }
            return true;
        }
        bool TiffPackBits(const uint8_t* s, size_t n, std::vector<uint8_t>& out)
        {
            out.clear();
            for (size_t i = 0; i < n;)
            {
                const int8_t h = static_cast<int8_t>(s[i++]);
                if (h >= 0) { const size_t c = static_cast<size_t>(h) + 1; if (i + c > n) return false; out.insert(out.end(), s + i, s + i + c); i += c; }
                else if (h != -128) { if (i >= n) return false; out.insert(out.end(), static_cast<size_t>(1 - h), s[i++]); }
            }
            return true;
        }
        bool DecodeTiff(const uint8_t* d, size_t n, TiffImage& img, bool wantDem)
        {
            if (n < 8) return false;
            const bool le = d[0] == 'I' && d[1] == 'I';
            if (!le && !(d[0] == 'M' && d[1] == 'M')) return false;
            auto u16 = [&](size_t o) -> uint32_t { return o + 2 <= n ? (le ? Le16(d + o) : Be16(d + o)) : 0; };
            auto u32 = [&](size_t o) -> uint32_t { return o + 4 <= n ? (le ? Le32(d + o) : Be32(d + o)) : 0; };
            auto f64 = [&](size_t o) -> double { return o + 8 <= n ? (le ? LeF64(d + o) : BeF64(d + o)) : 0.0; };
            if (u16(2) != 42) return false;                                         // BigTIFF (43) not supported
            size_t ifd = u32(4);
            if (ifd + 2 > n) return false;
            // collect the tags we need: (type, count, value offset)
            struct Tag { uint32_t type = 0, count = 0; size_t off = 0; bool present = false; };
            std::unordered_map<uint32_t, Tag> tags;
            const uint32_t nEntries = u16(ifd);
            for (uint32_t i = 0; i < nEntries && ifd + 2 + (i + 1) * 12 <= n; ++i)
            {
                const size_t e = ifd + 2 + i * 12;
                Tag t; t.type = u16(e + 2); t.count = u32(e + 4); t.present = true;
                static const uint32_t kSize[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
                const size_t total = static_cast<size_t>(t.count) * (t.type < 13 ? kSize[t.type] : 1);
                t.off = total <= 4 ? e + 8 : u32(e + 8);
                tags[u16(e)] = t;
            }
            auto val = [&](uint32_t tag, size_t idx, uint32_t dflt) -> uint32_t
            {
                const auto it = tags.find(tag);
                if (it == tags.end() || idx >= it->second.count) return dflt;
                const Tag& t = it->second;
                if (t.type == 3) return u16(t.off + idx * 2);
                if (t.type == 4) return u32(t.off + idx * 4);
                if (t.type == 1 || t.type == 7) return t.off + idx < n ? d[t.off + idx] : dflt;
                return dflt;
            };
            auto count = [&](uint32_t tag) -> uint32_t { const auto it = tags.find(tag); return it == tags.end() ? 0 : it->second.count; };
            const int W = static_cast<int>(val(256, 0, 0)), H = static_cast<int>(val(257, 0, 0));
            const int spp = static_cast<int>(val(277, 0, 1)), bps = static_cast<int>(val(258, 0, 1)), comp = static_cast<int>(val(259, 0, 1)),
                      photo = static_cast<int>(val(262, 0, 1)), planar = static_cast<int>(val(284, 0, 1)), predictor = static_cast<int>(val(317, 0, 1)), sfmt = static_cast<int>(val(339, 0, 1));
            if (W <= 0 || H <= 0 || static_cast<int64_t>(W) * H > 120ll * 1000 * 1000 || planar != 1 || spp < 1 || spp > 8) return false;
            if (bps != 8 && bps != 16 && bps != 32 && bps != 64) return false;
            if (predictor == 3 || predictor > 3) return false;                      // floating point predictor
            const size_t pixBytes = static_cast<size_t>(spp) * static_cast<size_t>(bps / 8), rowBytes = static_cast<size_t>(W) * pixBytes;
            std::vector<uint8_t> raw(rowBytes * static_cast<size_t>(H), 0);
            auto decompress = [&](const uint8_t* s, size_t len, std::vector<uint8_t>& out, size_t expect) -> bool
            {
                if (comp == 1) { out.assign(s, s + len); return true; }
                if (comp == 5) return TiffLzw(s, len, out, expect);
                if (comp == 8 || comp == 32946) return OSMImporter::Inflate(s, len, out, expect, true);
                if (comp == 32773) return TiffPackBits(s, len, out);
                return false;
            };
            const bool tiled = tags.count(322) != 0;
            std::vector<uint8_t> chunk;
            if (!tiled)
            {
                const int rps = static_cast<int>(val(278, 0, static_cast<uint32_t>(H)));
                const uint32_t ns = count(273);
                for (uint32_t s = 0; s < ns; ++s)
                {
                    const size_t off = val(273, s, 0), bc = val(279, s, 0);
                    const int row0 = static_cast<int>(s) * rps;
                    if (row0 >= H || off + bc > n) break;
                    const int rows = (std::min)(rps, H - row0);
                    if (!decompress(d + off, bc, chunk, rowBytes * static_cast<size_t>(rows))) return false;
                    std::memcpy(&raw[static_cast<size_t>(row0) * rowBytes], chunk.data(), (std::min)(chunk.size(), rowBytes * static_cast<size_t>(rows)));
                }
            }
            else
            {
                const int tw = static_cast<int>(val(322, 0, 0)), th = static_cast<int>(val(323, 0, 0));
                if (tw <= 0 || th <= 0) return false;
                const int across = (W + tw - 1) / tw;
                const uint32_t nt = count(324);
                for (uint32_t t = 0; t < nt; ++t)
                {
                    const size_t off = val(324, t, 0), bc = val(325, t, 0);
                    if (off + bc > n) break;
                    if (!decompress(d + off, bc, chunk, static_cast<size_t>(tw) * th * pixBytes)) return false;
                    const int x0 = static_cast<int>(t % static_cast<uint32_t>(across)) * tw, y0 = static_cast<int>(t / static_cast<uint32_t>(across)) * th;
                    for (int y = 0; y < th && y0 + y < H; ++y)
                    {
                        const size_t srcOff = static_cast<size_t>(y) * tw * pixBytes;
                        if (srcOff + static_cast<size_t>((std::min)(tw, W - x0)) * pixBytes > chunk.size()) break;
                        if (predictor == 2)                                           // horizontal differencing inside the tile row
                            for (size_t i = pixBytes; i < static_cast<size_t>(tw) * pixBytes && bps == 8; ++i) chunk[srcOff + i] = static_cast<uint8_t>(chunk[srcOff + i] + chunk[srcOff + i - pixBytes]);
                        std::memcpy(&raw[static_cast<size_t>(y0 + y) * rowBytes + static_cast<size_t>(x0) * pixBytes], &chunk[srcOff], static_cast<size_t>((std::min)(tw, W - x0)) * pixBytes);
                    }
                }
            }
            if (predictor == 2 && !tiled)
                for (int y = 0; y < H; ++y)
                {
                    uint8_t* row = &raw[static_cast<size_t>(y) * rowBytes];
                    if (bps == 8) { for (size_t i = pixBytes; i < rowBytes; ++i) row[i] = static_cast<uint8_t>(row[i] + row[i - pixBytes]); }
                    else if (bps == 16)
                        for (size_t i = pixBytes; i + 1 < rowBytes; i += 2)
                        {
                            const uint16_t a = le ? Le16(row + i) : Be16(row + i), b = le ? Le16(row + i - pixBytes) : Be16(row + i - pixBytes);
                            const uint16_t s = static_cast<uint16_t>(a + b);
                            if (le) { row[i] = static_cast<uint8_t>(s & 0xFF); row[i + 1] = static_cast<uint8_t>(s >> 8); } else { row[i] = static_cast<uint8_t>(s >> 8); row[i + 1] = static_cast<uint8_t>(s & 0xFF); }
                        }
                }
            // sample accessor (any width / format) as a float
            auto sampleAt = [&](size_t pixel, int band) -> double
            {
                const uint8_t* q = &raw[pixel * pixBytes + static_cast<size_t>(band) * static_cast<size_t>(bps / 8)];
                if (bps == 8) return sfmt == 2 ? static_cast<double>(static_cast<int8_t>(q[0])) : static_cast<double>(q[0]);
                if (bps == 16) { const uint16_t v = le ? Le16(q) : Be16(q); return sfmt == 2 ? static_cast<double>(static_cast<int16_t>(v)) : static_cast<double>(v); }
                if (bps == 32)
                {
                    const uint32_t v = le ? Le32(q) : Be32(q);
                    if (sfmt == 3) { float f; std::memcpy(&f, &v, 4); return static_cast<double>(f); }
                    return sfmt == 2 ? static_cast<double>(static_cast<int32_t>(v)) : static_cast<double>(v);
                }
                return le ? LeF64(q) : BeF64(q);
            };
            img.width = W; img.height = H;
            const bool dem = wantDem && spp == 1 && (bps >= 16 || sfmt == 3) && (photo == 0 || photo == 1);
            if (dem)
            {
                img.elevation.resize(static_cast<size_t>(W) * H);
                for (size_t i = 0; i < img.elevation.size(); ++i) img.elevation[i] = static_cast<float>(sampleAt(i, 0));
            }
            else
            {
                img.rgba.assign(static_cast<size_t>(W) * H * 4, 255);
                const uint32_t extra = val(338, 0, 0);                              // 1 / 2: associated / unassociated alpha
                // 16-bit+ samples are scaled with the file's own range (assume full range for integers)
                auto to8 = [&](size_t pixel, int band) -> uint8_t
                {
                    const double v = sampleAt(pixel, band);
                    if (bps == 8) return static_cast<uint8_t>(v);
                    if (bps == 16) return static_cast<uint8_t>(static_cast<int>(v) >> 8);
                    return static_cast<uint8_t>(Clampi(static_cast<int>(v), 0, 255));
                };
                const size_t cmN = count(320), cmOff = tags.count(320) ? tags[320].off : 0;
                for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i)
                {
                    uint8_t* o = &img.rgba[i * 4];
                    if (photo == 3 && cmN >= 768)
                    {
                        const uint32_t idx = static_cast<uint32_t>(sampleAt(i, 0));
                        o[0] = static_cast<uint8_t>(u16(cmOff + (idx % 256) * 2) >> 8); o[1] = static_cast<uint8_t>(u16(cmOff + (256 + idx % 256) * 2) >> 8); o[2] = static_cast<uint8_t>(u16(cmOff + (512 + idx % 256) * 2) >> 8);
                    }
                    else if (spp >= 3 && photo == 2) { o[0] = to8(i, 0); o[1] = to8(i, 1); o[2] = to8(i, 2); if (spp >= 4 && extra) o[3] = to8(i, 3); }
                    else
                    {
                        uint8_t g = to8(i, 0);
                        if (photo == 0) g = static_cast<uint8_t>(255 - g);
                        else if (bps > 8 && wantDem == false) g = to8(i, 0);
                        o[0] = o[1] = o[2] = g;
                        if (spp == 2 && extra) o[3] = to8(i, 1);
                    }
                }
            }
            // GDAL_NODATA (ASCII number)
            if (tags.count(42113)) { const Tag& t = tags[42113]; std::string s(reinterpret_cast<const char*>(d + (t.off < n ? t.off : 0)), (std::min)(static_cast<size_t>(t.count), n - (t.off < n ? t.off : 0))); img.hasNoData = !s.empty(); img.noData = static_cast<float>(ParseDouble(s, -32768.0)); }
            // georeferencing: tie points + pixel scale, or a full model transformation
            if (tags.count(33550) && tags.count(33922) && count(33922) >= 6)
            {
                const double sx = f64(tags[33550].off), sy = f64(tags[33550].off + 8);
                const size_t tp = tags[33922].off;
                const double I = f64(tp), J = f64(tp + 8), X = f64(tp + 24), Y = f64(tp + 32);
                img.geo[0] = sx; img.geo[1] = 0.0; img.geo[2] = X - I * sx;
                img.geo[3] = 0.0; img.geo[4] = -sy; img.geo[5] = Y + J * sy;
                img.hasGeo = sx != 0.0 && sy != 0.0;
            }
            else if (tags.count(34264) && count(34264) >= 16)
            {
                const size_t mt = tags[34264].off;
                img.geo[0] = f64(mt); img.geo[1] = f64(mt + 8); img.geo[2] = f64(mt + 24);
                img.geo[3] = f64(mt + 32); img.geo[4] = f64(mt + 40); img.geo[5] = f64(mt + 56);
                img.hasGeo = true;
            }
            // GeoKeys: raster type (point / area), model type, EPSG codes, user-defined Transverse Mercator parameters
            if (tags.count(34735) && count(34735) >= 4)
            {
                const size_t gk = tags[34735].off; const uint32_t nk = u16(gk + 6);
                std::unordered_map<uint32_t, uint32_t> keys;
                for (uint32_t k = 0; k < nk && k < 200; ++k) { const size_t e = gk + 8 + k * 8; if (u16(e + 2) == 0) keys[u16(e)] = u16(e + 6); }
                auto dbl = [&](uint32_t key, double& v) -> bool
                {
                    const size_t gk2 = tags[34735].off;
                    for (uint32_t k = 0; k < nk && k < 200; ++k) { const size_t e = gk2 + 8 + k * 8; if (u16(e) == key && u16(e + 2) == 34736 && tags.count(34736)) { v = f64(tags[34736].off + static_cast<size_t>(u16(e + 6)) * 8); return true; } }
                    return false;
                };
                if (keys.count(1025) && keys[1025] == 2 && img.hasGeo) { img.geo[2] -= img.geo[0] * 0.5; img.geo[5] -= img.geo[4] * 0.5; }      // PixelIsPoint
                const uint32_t proj = keys.count(3072) ? keys[3072] : 0, geog = keys.count(2048) ? keys[2048] : 0, model = keys.count(1024) ? keys[1024] : 0;
                if (proj && proj != 32767 && img.crs.FromEpsg(static_cast<int>(proj))) img.hasCrs = true;
                else if (!proj && geog && geog != 32767 && img.crs.FromEpsg(static_cast<int>(geog))) img.hasCrs = true;
                else if (model == 2) { img.crs = CrsDef(); img.hasCrs = true; }
                else if (keys.count(3075) && keys[3075] == 1)                          // CT_TransverseMercator
                {
                    double v; CrsDef c2; c2.kind = CrsDef::Kind::TransverseMercator;
                    if (dbl(3088, v)) c2.lon0 = v; else if (dbl(3080, v)) c2.lon0 = v;
                    if (dbl(3089, v)) c2.lat0 = v; else if (dbl(3081, v)) c2.lat0 = v;
                    if (dbl(3092, v)) c2.k0 = v;
                    if (dbl(3082, v)) c2.falseE = v;
                    if (dbl(3083, v)) c2.falseN = v;
                    img.crs = c2; img.hasCrs = true;
                }
            }
            return true;
        }

        // Any supported image -> RGBA (no georeferencing).  Unknown formats go to the user's decoder.
        bool DecodeImageData(const uint8_t* d, size_t n, const ImageDecoder& decoder, int& w, int& h, std::vector<uint8_t>& rgba)
        {
            if (n >= 8 && d[0] == 0x89 && d[1] == 'P') { if (DecodePng(d, n, w, h, rgba)) return true; }
            else if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) { if (DecodeJpeg(d, n, w, h, rgba)) return true; }
            else if (n >= 8 && ((d[0] == 'I' && d[1] == 'I') || (d[0] == 'M' && d[1] == 'M')))
            {
                TiffImage t;
                if (DecodeTiff(d, n, t, false) && !t.rgba.empty()) { w = t.width; h = t.height; rgba = std::move(t.rgba); return true; }
            }
            return decoder && decoder(d, n, w, h, rgba) && w > 0 && h > 0 && rgba.size() >= static_cast<size_t>(w) * h * 4;
        }
    }

    // ================================================================================================================================
    //  13. FOREIGN VECTOR DATA -> OSM ELEMENTS
    //      Every non-OSM source (GeoJSON, shapefile, GeoPackage, KML, GPX, CSV, WKT ...) is converted into the same OSMDataSet the OSM
    //      loaders fill: nodes / ways / relations with OSM-style tags.  After that the whole classification + build pipeline (roads,
    //      buildings with roofs, land use, water, contours, trees ...) applies unchanged.  Synthetic ids start at 5e18 so they never
    //      clash with real OSM ids.
    // ================================================================================================================================
    namespace
    {
        using TagList = std::vector<std::pair<std::string, std::string>>;
        enum class GeomKind : uint8_t { Point, Line, Area };

        // What a loader needs: the output set, the options, and the sinks for messages / tracks / rasters.
        struct LoadCtx
        {
            OSMDataSet&                    ds;
            const SourceOptions&           opt;
            std::vector<std::string>&      msgs;
            std::vector<ImportedTrack>&    tracks;
            std::vector<GeoRaster>&        rasters;
            const ImageDecoder&            decoder;
            std::string                    name;                          // file name (layer hint fallback)
            // Reads a file next to / inside the source (shapefile .dbf / .prj, KML overlay images ...); false when absent.
            std::function<bool(const std::string& relativeName, std::vector<uint8_t>& out)> resolve;
            int64_t                        nextId = 0;                   // next synthetic id
            int                            features = 0;                 // features emitted (zero -> "nothing found" warning)
            std::unordered_set<int64_t>    seenNodes;                    // OSM JSON: ids already added (out geom repeats nodes)
        };

        // ---- element writer ------------------------------------------------------------------------------------------------------
        uint32_t PushTags(OSMDataSet& ds, const TagList& t)
        {
            const uint32_t first = static_cast<uint32_t>(ds.tags.size());
            for (const auto& kv : t) ds.tags.push_back({ ds.Intern(kv.first), ds.Intern(kv.second) });
            return first;
        }
        int64_t PutNode(LoadCtx& c, int64_t id, double lat, double lon, const TagList& t)
        {
            Node n; n.id = id; n.lat = lat; n.lon = lon; n.tagCount = static_cast<uint32_t>(t.size()); n.tagFirst = PushTags(c.ds, t);
            c.ds.nodes.push_back(n);
            return id;
        }
        int64_t PutWay(LoadCtx& c, int64_t id, const std::vector<int64_t>& refs, const TagList& t)
        {
            Way w; w.id = id; w.refFirst = static_cast<uint32_t>(c.ds.wayRefs.size()); w.refCount = static_cast<uint32_t>(refs.size());
            c.ds.wayRefs.insert(c.ds.wayRefs.end(), refs.begin(), refs.end());
            w.tagCount = static_cast<uint32_t>(t.size()); w.tagFirst = PushTags(c.ds, t);
            c.ds.ways.push_back(w);
            return id;
        }
        int64_t PutRelation(LoadCtx& c, int64_t id, const std::vector<std::pair<int64_t, const char*>>& wayMembers, const TagList& t)
        {
            Relation r; r.id = id; r.memberFirst = static_cast<uint32_t>(c.ds.members.size()); r.memberCount = static_cast<uint32_t>(wayMembers.size());
            for (const auto& m : wayMembers) { Member mm; mm.ref = m.first; mm.type = MemberType::Way; mm.role = c.ds.Intern(m.second); c.ds.members.push_back(mm); }
            r.tagCount = static_cast<uint32_t>(t.size()); r.tagFirst = PushTags(c.ds, t);
            c.ds.relations.push_back(r);
            return id;
        }

        // ---- time ----------------------------------------------------------------------------------------------------------------
        // Days since 1970-01-01 of a proleptic Gregorian date (Hinnant's algorithm).
        int64_t DaysFromCivil(int y, int m, int d)
        {
            y -= m <= 2;
            const int64_t era = (y >= 0 ? y : y - 399) / 400;
            const int64_t yoe = y - era * 400;
            const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + doe - 719468;
        }
        // "2024-05-17T08:30:12.5Z", "2024-05-17 08:30:12+02:00", "2024/05/17 08:30:12.250" -> UTC epoch seconds.
        bool ParseIsoTime(std::string_view s, double& out)
        {
            int f[6] = { 0, 0, 0, 0, 0, 0 };
            size_t i = 0;
            auto num = [&](int& v, int maxDigits) -> bool
            {
                int n = 0; v = 0;
                while (i < s.size() && n < maxDigits && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); ++i; ++n; }
                return n > 0;
            };
            if (!num(f[0], 4) || i >= s.size()) return false;
            ++i;                                                          // - or /
            if (!num(f[1], 2) || i >= s.size()) return false;
            ++i;
            if (!num(f[2], 2)) return false;
            if (i < s.size() && (s[i] == 'T' || s[i] == ' ')) { ++i; if (!num(f[3], 2) || i >= s.size() || s[i] != ':') return false; ++i; if (!num(f[4], 2)) return false; if (i < s.size() && s[i] == ':') { ++i; num(f[5], 2); } }
            double frac = 0.0;
            if (i < s.size() && s[i] == '.') { ++i; double sc = 0.1; while (i < s.size() && s[i] >= '0' && s[i] <= '9') { frac += (s[i] - '0') * sc; sc *= 0.1; ++i; } }
            double off = 0.0;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-'))
            {
                const double sign = s[i] == '-' ? -1.0 : 1.0; ++i;
                int hh = 0, mm = 0;
                num(hh, 2); if (i < s.size() && s[i] == ':') ++i; num(mm, 2);
                off = sign * (hh * 3600.0 + mm * 60.0);
            }
            if (f[1] < 1 || f[1] > 12 || f[2] < 1 || f[2] > 31) return false;
            out = static_cast<double>(DaysFromCivil(f[0], f[1], f[2])) * 86400.0 + f[3] * 3600.0 + f[4] * 60.0 + f[5] + frac - off;
            return true;
        }

        // ---- attribute mapping ---------------------------------------------------------------------------------------------------
        bool IsNullText(const std::string& v) { return v.empty() || v == "NULL" || v == "null" || v == "<Null>" || v == "<NULL>" || v == "None" || v == "nan" || v == "NaN"; }
        bool HasWord(const std::string& h, const char* w) { return h.find(w) != std::string::npos; }
        bool IsYesText(const std::string& v) { return v == "T" || v == "t" || v == "Y" || v == "y" || v == "1" || v == "yes" || v == "Yes" || v == "true" || v == "True" || v == "TRUE"; }
        std::string Slug(const std::string& s)
        {
            std::string r = LowerAscii(s);
            for (char& ch : r) if (ch == ' ' || ch == '-' || ch == '/') ch = '_';
            return r;
        }

        const std::unordered_set<std::string>& OsmKeys()
        {
            static const std::unordered_set<std::string> keys = {
                "building", "building:part", "building:levels", "building:colour", "building:material", "highway", "railway", "waterway", "natural", "landuse",
                "leisure", "amenity", "shop", "tourism", "historic", "barrier", "place", "power", "aeroway", "man_made", "boundary", "admin_level", "military",
                "craft", "office", "sport", "water", "area", "bridge", "tunnel", "layer", "ref", "height", "min_height", "min_level", "roof:shape", "roof:height",
                "roof:levels", "roof:colour", "roof:material", "roof:orientation", "roof:direction", "roof:angle", "surface", "width", "lanes", "oneway", "maxspeed",
                "ele", "name", "contour", "type", "leaf_type", "leaf_cycle", "public_transport", "service", "junction", "geological", "seamark:type", "depth",
                "population", "gps_trace", "denotation", "wetland", "genus", "species" };
            return keys;
        }
        // The keys that make an element a drawable feature at all.
        bool IsFeatureKey(const std::string& k)
        {
            static const std::unordered_set<std::string> keys = {
                "building", "building:part", "highway", "railway", "waterway", "natural", "landuse", "leisure", "amenity", "shop", "tourism", "historic", "barrier",
                "place", "power", "aeroway", "man_made", "boundary", "contour", "military", "public_transport", "craft", "office", "geological", "gps_trace" };
            return keys.count(k) != 0;
        }

        void NormalizeHighway(const std::string& raw, TagList& out)
        {
            const std::string v = LowerAscii(raw);
            const char* hw = "residential";
            if (HasWord(v, "motorway") || HasWord(v, "freeway") || HasWord(v, "expressway") || HasWord(v, "interstate")) hw = "motorway";
            else if (HasWord(v, "trunk")) hw = "trunk";
            else if (HasWord(v, "primary") || HasWord(v, "arterial") || HasWord(v, "principal") || HasWord(v, "highway")) hw = "primary";
            else if (HasWord(v, "secondary")) hw = "secondary";
            else if (HasWord(v, "tertiary") || HasWord(v, "collector")) hw = "tertiary";
            else if (HasWord(v, "service") || HasWord(v, "alley") || HasWord(v, "driveway") || HasWord(v, "parking")) hw = "service";
            else if (HasWord(v, "track") || HasWord(v, "unpaved") || HasWord(v, "dirt") || HasWord(v, "4wd") || HasWord(v, "gravel")) hw = "track";
            else if (HasWord(v, "cycle") || HasWord(v, "bike")) hw = "cycleway";
            else if (HasWord(v, "step") || HasWord(v, "stair")) hw = "steps";
            else if (HasWord(v, "pedestrian")) hw = "pedestrian";
            else if (HasWord(v, "foot") || HasWord(v, "walk") || HasWord(v, "sidewalk") || HasWord(v, "crossing")) hw = "footway";
            else if (HasWord(v, "path") || HasWord(v, "trail")) hw = "path";
            out.emplace_back("highway", hw);
        }
        void NormalizeLanduse(const std::string& raw, TagList& out)
        {
            const std::string v = LowerAscii(raw);
            if (HasWord(v, "forest") || HasWord(v, "wood") || HasWord(v, "tree") || HasWord(v, "conifer") || HasWord(v, "broadleaf")) out.emplace_back("landuse", "forest");
            else if (HasWord(v, "water") || HasWord(v, "lake") || HasWord(v, "ocean") || HasWord(v, "sea") || HasWord(v, "river") || HasWord(v, "pond")) out.emplace_back("natural", "water");
            else if (HasWord(v, "wetland") || HasWord(v, "marsh") || HasWord(v, "swamp")) out.emplace_back("natural", "wetland");
            else if (HasWord(v, "scrub") || HasWord(v, "shrub") || HasWord(v, "bush")) out.emplace_back("natural", "scrub");
            else if (HasWord(v, "heath")) out.emplace_back("natural", "heath");
            else if (HasWord(v, "sand") || HasWord(v, "beach") || HasWord(v, "dune")) out.emplace_back("natural", "sand");
            else if (HasWord(v, "rock") || HasWord(v, "bare") || HasWord(v, "barren")) out.emplace_back("natural", "bare_rock");
            else if (HasWord(v, "glacier") || HasWord(v, "ice") || HasWord(v, "snow")) out.emplace_back("natural", "glacier");
            else if (HasWord(v, "park") || HasWord(v, "recreation") || HasWord(v, "garden")) out.emplace_back("leisure", "park");
            else if (HasWord(v, "orchard")) out.emplace_back("landuse", "orchard");
            else if (HasWord(v, "vineyard")) out.emplace_back("landuse", "vineyard");
            else if (HasWord(v, "farm") || HasWord(v, "crop") || HasWord(v, "agri") || HasWord(v, "cultiv") || HasWord(v, "arable") || HasWord(v, "paddy")) out.emplace_back("landuse", "farmland");
            else if (HasWord(v, "commerc") || HasWord(v, "retail") || HasWord(v, "office") || HasWord(v, "business")) out.emplace_back("landuse", "commercial");
            else if (HasWord(v, "industr") || HasWord(v, "quarry") || HasWord(v, "mine")) out.emplace_back("landuse", "industrial");
            else if (HasWord(v, "cemet") || HasWord(v, "grave")) out.emplace_back("landuse", "cemetery");
            else if (HasWord(v, "military")) out.emplace_back("landuse", "military");
            else if (HasWord(v, "resid") || HasWord(v, "urban") || HasWord(v, "housing") || HasWord(v, "built") || HasWord(v, "settle") || HasWord(v, "develop")) out.emplace_back("landuse", "residential");
            else out.emplace_back("landuse", "grass");                                                      // grass / meadow / pasture / unknown
        }

        // Geofabrik shapefiles (and QGIS exports of them) describe features with an `fclass` column.  `hint` = layer name.
        bool FclassTags(const std::string& hint, const std::string& fc, GeomKind gk, TagList& out)
        {
            auto has = [&](const char* w) { return HasWord(hint, w); };
            if (has("road"))
            {
                if (fc.compare(0, 11, "track_grade") == 0) out.emplace_back("highway", "track");
                else if (fc == "unknown") out.emplace_back("highway", "road");
                else out.emplace_back("highway", fc);
                return true;
            }
            if (has("building")) { out.emplace_back("building", "yes"); return true; }
            if (has("landuse"))
            {
                if (fc == "park" || fc == "common" || fc == "recreation_ground" || fc == "nature_reserve") out.emplace_back("leisure", fc == "park" ? "park" : (fc == "nature_reserve" ? "nature_reserve" : "common"));
                else if (fc == "scrub" || fc == "heath") out.emplace_back("natural", fc);
                else out.emplace_back("landuse", fc);
                return true;
            }
            if (has("natural"))
            {
                if (fc == "beach") out.emplace_back("natural", "beach");
                else out.emplace_back("natural", fc);
                return true;
            }
            if (has("waterway")) { out.emplace_back("waterway", fc); return true; }
            if (has("water"))
            {
                if (fc == "wetland") out.emplace_back("natural", "wetland");
                else if (fc == "glacier") out.emplace_back("natural", "glacier");
                else { out.emplace_back("natural", "water"); if (fc != "water") out.emplace_back("water", fc); }
                return true;
            }
            if (has("rail")) { out.emplace_back("railway", fc); return true; }
            if (has("place")) { out.emplace_back("place", fc); return true; }
            if (has("pofw")) { out.emplace_back("amenity", "place_of_worship"); return true; }
            if (has("transport"))
            {
                if (fc == "railway_station" || fc == "railway_halt" || fc == "tram_stop") out.emplace_back("railway", "station");
                else out.emplace_back("highway", "bus_stop");
                out.emplace_back("public_transport", "platform");
                return true;
            }
            if (has("poi"))
            {
                static const char* kTourism[] = { "hotel", "motel", "guesthouse", "hostel", "museum", "zoo", "theme_park", "attraction", "viewpoint", "information", "camp_site", "caravan_site", "chalet", "alpine_hut", "artwork", "picnic_site", "tourist_info", "monument" };
                static const char* kShop[]    = { "supermarket", "bakery", "kiosk", "mall", "department_store", "general", "convenience", "clothes", "florist", "hairdresser", "butcher", "furniture", "bookshop", "greengrocer", "jeweller", "shoe_shop", "gift_shop", "sports_shop", "stationery", "beverages", "optician", "mobile_phone_shop", "toy_shop", "newsagent", "outdoor_shop", "car_dealership", "bicycle_shop", "doityourself", "garden_centre", "laundry", "beauty_shop", "video_shop", "travel_agent", "computer_shop", "market_place" };
                static const char* kHistoric[] = { "memorial", "castle", "ruins", "archaeological", "wayside_cross", "wayside_shrine", "battlefield", "fort", "lighthouse" };
                for (const char* w : kTourism)  if (fc == w) { out.emplace_back("tourism", fc == "tourist_info" ? "information" : fc); return true; }
                for (const char* w : kShop)     if (fc == w) { out.emplace_back("shop", fc); return true; }
                for (const char* w : kHistoric) if (fc == w) { out.emplace_back("historic", fc); return true; }
                out.emplace_back("amenity", fc);
                return true;
            }
            (void)gk;
            return false;
        }

        // Translates one source feature's attributes into OSM tags.  `mapped` = the result describes a drawable feature.
        TagList MapAttributes(const TagList& rawIn, const std::string& hintIn, GeomKind gk, const SourceOptions& opt, bool& mapped)
        {
            const std::string hint = LowerAscii(hintIn);
            // 1. normalise the column names; unpack GDAL's hstore  other_tags  ("k"=>"v","k2"=>"v2").
            TagList raw;
            raw.reserve(rawIn.size() + 4);
            for (const auto& kv : rawIn)
            {
                if (IsNullText(kv.second)) continue;
                std::string k = LowerAscii(kv.first);
                if (k == "other_tags")
                {
                    const std::string& s = kv.second;
                    size_t i = 0;
                    auto quoted = [&](std::string& v) -> bool
                    {
                        if (i >= s.size() || s[i] != '"') return false;
                        ++i; v.clear();
                        while (i < s.size() && s[i] != '"') { if (s[i] == '\\' && i + 1 < s.size()) ++i; v += s[i++]; }
                        if (i >= s.size()) return false;
                        ++i;
                        return true;
                    };
                    while (i < s.size())
                    {
                        std::string a, b;
                        if (!quoted(a) || s.compare(i, 2, "=>") != 0) break;
                        i += 2;
                        if (!quoted(b)) break;
                        raw.emplace_back(a, b);
                        while (i < s.size() && (s[i] == ',' || s[i] == ' ')) ++i;
                    }
                    continue;
                }
                raw.emplace_back(std::move(k), kv.second);
            }
            auto find = [&](std::initializer_list<const char*> names) -> const std::string*
            {
                for (const char* n : names) for (const auto& kv : raw) if (kv.first == n) return &kv.second;
                return nullptr;
            };

            TagList out;
            std::unordered_set<std::string> used;                                           // lowercased source columns already consumed
            auto put = [&](const std::string& k, const std::string& v) { for (auto& e : out) if (e.first == k) { return; } out.emplace_back(k, v); };

            // 2. OSM-style columns pass through unchanged (QuickOSM, osmconf.ini exports, Overpass -> GeoJSON ...).
            bool osmLike = false;
            for (const auto& kv : raw) if (IsFeatureKey(kv.first)) osmLike = true;
            if (osmLike)
            {
                for (const auto& kv : raw)
                {
                    const bool known = OsmKeys().count(kv.first) != 0 || kv.first.compare(0, 5, "name:") == 0 || kv.first.compare(0, 5, "roof:") == 0 || kv.first.compare(0, 9, "building:") == 0;
                    if (known) { put(kv.first, kv.second); used.insert(kv.first); if (IsFeatureKey(kv.first)) mapped = true; }
                }
            }
            // 3. Geofabrik fclass, then layer-name rules.
            if (!mapped)
            {
                if (const std::string* fc = find({ "fclass" }))
                {
                    TagList t;
                    if (FclassTags(hint, LowerAscii(*fc), gk, t)) { for (auto& kv : t) put(kv.first, kv.second); mapped = !t.empty(); used.insert("fclass"); }
                }
            }
            if (!mapped)
            {
                auto has = [&](const char* w) { return HasWord(hint, w); };
                auto value = [&](std::initializer_list<const char*> names) -> std::string { const std::string* v = find(names); return v ? *v : std::string(); };
                if (has("build") || has("footprint") || has("bldg")) { put("building", "yes"); mapped = true; }
                else if (has("road") || has("street") || has("highway") || has("route") || has("transport"))
                {
                    TagList t; NormalizeHighway(value({ "highway", "type", "class", "roadclass", "road_type", "category", "fclass", "func_class", "rd_class", "roadtype" }), t);
                    for (auto& kv : t) put(kv.first, kv.second);
                    mapped = true;
                }
                else if (has("rail") || has("train") || has("tram") || has("metro") || has("subway") || has("transit"))
                { put("railway", has("tram") ? "tram" : ((has("subway") || has("metro")) ? "subway" : "rail")); mapped = true; }
                else if (has("contour") || has("isoline") || has("isohyps") || has("elev"))
                {
                    put("contour", "elevation");
                    if (const std::string* v = find({ "ele", "elev", "elevation", "contour", "value", "level", "height", "z", "altitude" })) put("ele", *v);
                    mapped = true;
                }
                else if (has("bathy") || has("isobath") || has("depth"))
                {
                    put("contour", "depth");
                    if (const std::string* v = find({ "depth", "depthm", "value", "level", "ele", "z" })) put("ele", *v);
                    mapped = true;
                }
                else if (has("coast") || has("shore")) { put("natural", "coastline"); mapped = true; }
                else if (has("water") || has("lake") || has("pond") || has("reservoir") || has("hydro") || has("river") || has("stream") || has("canal") || has("creek") || has("wetland"))
                {
                    if (gk == GeomKind::Area) put("natural", has("wetland") ? "wetland" : "water");
                    else put("waterway", (has("stream") || has("creek")) ? "stream" : (has("canal") ? "canal" : "river"));
                    mapped = true;
                }
                else if (has("landuse") || has("landcover") || has("land_cover") || has("land use") || has("zoning") || has("zone") || has("forest") || has("wood") || has("vegetation"))
                {
                    TagList t; NormalizeLanduse(has("forest") || has("wood") ? std::string("forest") : value({ "landuse", "class", "type", "category", "descript", "lu", "landcover", "cover", "zone", "fclass" }), t);
                    for (auto& kv : t) put(kv.first, kv.second);
                    mapped = true;
                }
                else if (has("park") || has("green") || has("garden")) { put("leisure", "park"); mapped = true; }
                else if (has("boundary") || has("admin") || has("border"))
                {
                    put("boundary", "administrative");
                    put("admin_level", value({ "admin_level", "level", "adminlevel" }).empty() ? std::string("4") : value({ "admin_level", "level", "adminlevel" }));
                    mapped = true;
                }
                else if (has("peak") || has("summit") || has("mountain") || has("volcano")) { put("natural", has("volcano") ? "volcano" : "peak"); mapped = true; }
                else if (has("place") || has("city") || has("town") || has("settlement") || has("village") || has("locality"))
                {
                    const std::string pc = LowerAscii(value({ "place", "type", "class", "fclass", "featurecode" }));
                    const double pop = ParseDouble(value({ "population", "pop", "pop_max", "pop2020", "pop_est" }), 0.0);
                    put("place", (pc == "city" || pc == "town" || pc == "village" || pc == "hamlet" || pc == "suburb") ? pc : (pop > 200000.0 ? "city" : (pop > 20000.0 ? "town" : "village")));
                    mapped = true;
                }
                else if (has("power")) { put("power", "line"); mapped = true; }
                else if (has("wall") || has("fence") || has("hedge") || has("barrier")) { put("barrier", has("wall") ? "wall" : (has("hedge") ? "hedge" : "fence")); mapped = true; }
                else if (has("airport") || has("runway") || has("aero")) { put("aeroway", gk == GeomKind::Line ? "runway" : "aerodrome"); mapped = true; }
                else if (has("tree")) { put("natural", "tree"); mapped = true; }
                else if (has("poi") || has("landmark") || has("amenity") || has("shop") || has("attraction")) { put("tourism", "attraction"); mapped = true; }
            }
            // 4. Column aliases (always; they never overwrite a tag set above).
            if (const std::string* v = find({ "name", "nom", "nombre", "nome", "naam", "namn", "label", "title", "str_name", "name_en", "full_name", "feature_name", "site_name" })) put("name", *v);
            if (const std::string* v = find({ "height", "hgt", "bldg_hgt", "building_h", "building_height", "bldg_height", "heightm", "height_m", "h_m", "mean_height", "hauteur", "roof_height_m", "hoehe", "elev_height" })) put("height", *v);
            if (const std::string* v = find({ "levels", "floors", "storeys", "stories", "num_floors", "nb_etages", "no_floors", "bldg_levels", "number_of_floors", "nfloors" })) put("building:levels", *v);
            if (gk == GeomKind::Point || out.empty() || find({ "contour" }) == nullptr)
                if (const std::string* v = find({ "ele", "elevation", "elev", "altitude", "alt", "elev_m", "z_value" })) { if (gk != GeomKind::Area) put("ele", *v); }
            if (gk == GeomKind::Line)
            {
                if (const std::string* v = find({ "width", "widthm", "width_m" })) put("width", *v);
                if (const std::string* v = find({ "oneway" })) put("oneway", IsYesText(*v) ? "yes" : *v);
                if (const std::string* v = find({ "maxspeed" })) put("maxspeed", *v);
                if (const std::string* v = find({ "layer" })) put("layer", *v);
                if (const std::string* v = find({ "bridge" })) if (IsYesText(*v)) put("bridge", "yes");
                if (const std::string* v = find({ "tunnel" })) if (IsYesText(*v)) put("tunnel", "yes");
            }
            if (const std::string* v = find({ "population" })) put("population", *v);
            // 5. everything else, namespaced so it can never be mistaken for an OSM key.
            if (opt.keepUnmappedAttributes)
                for (const auto& kv : raw)
                {
                    if (used.count(kv.first) || kv.first == "fclass" || kv.second.size() > 255) continue;
                    bool alreadyOut = false;
                    for (const auto& e : out) if (e.first == kv.first) { alreadyOut = true; break; }
                    if (!alreadyOut) out.emplace_back("gis:" + kv.first, kv.second);
                }
            // 6. user defaults, then built-in last resorts so an unknown layer still shows up.
            if (!mapped)
            {
                const std::string& userTags = gk == GeomKind::Point ? opt.pointTags : (gk == GeomKind::Line ? opt.lineTags : opt.areaTags);
                if (!userTags.empty())
                {
                    TagList t; ParseTagList(userTags, t);
                    for (auto& kv : t) { put(kv.first, kv.second); if (IsFeatureKey(kv.first)) mapped = true; }
                }
            }
            if (!mapped)
            {
                bool named = false;
                for (const auto& e : out) if (e.first == "name") named = true;
                if (gk == GeomKind::Point) { if (named) { put("tourism", "attraction"); mapped = true; } }
                else if (gk == GeomKind::Line) { put("highway", "path"); mapped = true; }
                else { put("landuse", "grass"); mapped = true; }
            }
            return out;
        }

        // ---- feature emission ----------------------------------------------------------------------------------------------------
        bool InGeoRange(double lat, double lon) { return lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0 && lat == lat && lon == lon; }

        // Writes one source feature (geometry in `crs` units) as OSM nodes / ways / relations.
        void EmitFeature(LoadCtx& c, const GeoFeature& f, const CrsDef& crs, const std::string& hint)
        {
            auto toGeo = [&](const GeoPt& p, double& lat, double& lon) { return crs.ToGeo(p.x, p.y, lat, lon) && InGeoRange(lat, lon); };
            auto addNodes = [&](const GeoLine& l, std::vector<int64_t>& refs, bool close)
            {
                refs.clear();
                double lastLat = 0.0, lastLon = 0.0, firstLat = 0.0, firstLon = 0.0; bool have = false;
                for (size_t i = 0; i < l.size(); ++i)
                {
                    double lat, lon;
                    if (!toGeo(l[i], lat, lon)) continue;
                    // vertices closer than ~0.5 m add nothing to a map: dropped (the last one is always kept)
                    if (have && i + 1 < l.size() && std::fabs(lat - lastLat) < 4.5e-6 && std::fabs(lon - lastLon) < 4.5e-6) continue;
                    // a ring that repeats its first vertex at the end (shapefile / GeoJSON / WKT) re-uses the first node instead
                    if (close && have && i + 1 == l.size() && lat == firstLat && lon == firstLon && !refs.empty()) { refs.push_back(refs.front()); lastLat = lat; lastLon = lon; continue; }
                    refs.push_back(PutNode(c, c.nextId++, lat, lon, TagList()));
                    if (!have) { firstLat = lat; firstLon = lon; }
                    lastLat = lat; lastLon = lon; have = true;
                }
                if (close && refs.size() >= 3 && refs.front() != refs.back()) refs.push_back(refs.front());
            };
            std::vector<int64_t> refs;
            bool any = false;

            for (const GeoPt& p : f.points)
            {
                double lat, lon;
                if (!toGeo(p, lat, lon)) continue;
                bool mapped = false;
                TagList t = MapAttributes(f.attrs, hint, GeomKind::Point, c.opt, mapped);
                if (!mapped) continue;
                if (p.hasZ) { bool has = false; for (auto& e : t) if (e.first == "ele") has = true; if (!has) t.emplace_back("ele", std::to_string(static_cast<int>(std::lround(p.z)))); }
                PutNode(c, c.nextId++, lat, lon, t);
                any = true;
            }
            for (const GeoLine& l : f.lines)
            {
                bool mapped = false;
                const TagList t = MapAttributes(f.attrs, hint, GeomKind::Line, c.opt, mapped);
                addNodes(l, refs, false);
                if (refs.size() < 2) continue;
                PutWay(c, c.nextId++, refs, t);
                any = true;
            }
            for (const GeoPoly& pg : f.polys)
            {
                bool mapped = false;
                TagList t = MapAttributes(f.attrs, hint, GeomKind::Area, c.opt, mapped);
                bool boundary = false, flagged = false;
                for (const auto& e : t) { if (e.first == "boundary") boundary = true; if (e.first == "area") flagged = true; }
                // The outline of an administrative boundary is a line, not a filled area.
                if (!flagged && !boundary) t.emplace_back("area", "yes");
                std::vector<std::vector<int64_t>> rings;
                for (const GeoLine& r : pg.rings) { addNodes(r, refs, true); if (refs.size() >= 4) rings.push_back(refs); }
                if (rings.empty()) continue;
                if (rings.size() == 1 || boundary)
                {
                    for (const auto& rr : rings) PutWay(c, c.nextId++, rr, t);
                }
                else
                {
                    // outer ring + holes -> multipolygon relation (tags move to the relation)
                    std::vector<std::pair<int64_t, const char*>> members;
                    for (size_t i = 0; i < rings.size(); ++i) members.emplace_back(PutWay(c, c.nextId++, rings[i], TagList()), i == 0 ? "outer" : "inner");
                    TagList rt;
                    for (const auto& e : t) if (e.first != "area") rt.push_back(e);
                    rt.emplace_back("type", "multipolygon");
                    PutRelation(c, c.nextId++, members, rt);
                }
                any = true;
            }
            if (any) ++c.features;
        }

        // The CRS a loader should use for a source: the user's override, else the file's own, else WGS84.
        CrsDef ChooseCrs(const LoadCtx& c, const CrsDef& fileCrs, bool haveFileCrs)
        {
            CrsDef r;
            if (!c.opt.crs.empty())
            {
                if (r.Parse(c.opt.crs)) return r;
                c.msgs.push_back(c.name + ": cannot read the CRS override \"" + c.opt.crs + "\"; using the file's CRS");
            }
            return haveFileCrs ? fileCrs : CrsDef();
        }
        std::string HintOf(const LoadCtx& c, const std::string& layer = std::string())
        {
            if (!c.opt.layerHint.empty()) return c.opt.layerHint;
            return layer.empty() ? BaseName(c.name) : layer;
        }

        // ---- OSM JSON (Overpass `out json`, JOSM .json) -----------------------------------------------------------------------------
        bool LoadOsmJson(const uint8_t* data, size_t size, LoadCtx& c)
        {
            JsonParser jp(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
            auto tagsOf = [&](const JVal& e, TagList& t)
            {
                t.clear();
                if (const JVal* tg = e.Get("tags")) if (tg->IsObj()) for (const auto& kv : tg->o) t.emplace_back(kv.first, JText(&kv.second));
            };
            auto element = [&](JVal& e, const JVal&) -> bool
            {
                const JVal* ty = e.Get("type");
                if (!ty || !ty->IsStr()) return true;
                const int64_t id = static_cast<int64_t>(JNum(e.Get("id")));
                TagList t;
                tagsOf(e, t);
                if (ty->s == "node")
                {
                    const JVal* la = e.Get("lat"); const JVal* lo = e.Get("lon");
                    if (!la || !lo || !c.seenNodes.insert(id).second) return true;
                    PutNode(c, id, JNum(la), JNum(lo), t);
                }
                else if (ty->s == "way")
                {
                    std::vector<int64_t> refs;
                    const JVal* nd = e.Get("nodes");
                    const JVal* geo = e.Get("geometry");                       // `out geom`: coordinates inline
                    if (nd && nd->IsArr()) for (const JVal& n : nd->a) refs.push_back(static_cast<int64_t>(JNum(&n)));
                    if (geo && geo->IsArr() && geo->a.size() == refs.size())
                        for (size_t i = 0; i < refs.size(); ++i)
                        {
                            const JVal* la = geo->a[i].Get("lat"); const JVal* lo = geo->a[i].Get("lon");
                            if (la && lo && c.seenNodes.insert(refs[i]).second) PutNode(c, refs[i], JNum(la), JNum(lo), TagList());
                        }
                    PutWay(c, id, refs, t);
                }
                else if (ty->s == "relation")
                {
                    Relation r; r.id = id; r.memberFirst = static_cast<uint32_t>(c.ds.members.size());
                    if (const JVal* ms = e.Get("members")) if (ms->IsArr())
                        for (const JVal& m : ms->a)
                        {
                            const JVal* mt = m.Get("type");
                            Member mm;
                            mm.ref  = static_cast<int64_t>(JNum(m.Get("ref")));
                            mm.type = (mt && mt->s == "way") ? MemberType::Way : ((mt && mt->s == "relation") ? MemberType::Relation : MemberType::Node);
                            const JVal* ro = m.Get("role");
                            mm.role = c.ds.Intern(ro ? ro->s : std::string());
                            c.ds.members.push_back(mm);
                        }
                    r.memberCount = static_cast<uint32_t>(c.ds.members.size()) - r.memberFirst;
                    r.tagCount = static_cast<uint32_t>(t.size()); r.tagFirst = PushTags(c.ds, t);
                    c.ds.relations.push_back(r);
                }
                ++c.features;
                return true;
            };
            const std::function<bool(JVal&, const JVal&)> sink = element;
            JVal top;
            if (!jp.Parse(top, &sink)) { c.msgs.push_back(c.name + ": " + jp.Error()); return false; }
            // A tiny file may be a plain array of elements.
            if (top.IsArr()) for (JVal& e : top.a) element(e, top);
            return c.features > 0;
        }

        // ---- GeoJSON ---------------------------------------------------------------------------------------------------------------
        bool GeoJsonCoords(const JVal& a, GeoLine& l)
        {
            if (!a.IsArr()) return false;
            l.reserve(a.a.size());
            for (const JVal& p : a.a)
            {
                if (!p.IsArr() || p.a.size() < 2) continue;
                GeoPt g; g.x = JNum(&p.a[0]); g.y = JNum(&p.a[1]);
                if (p.a.size() > 2 && p.a[2].IsNum()) { g.z = p.a[2].n; g.hasZ = true; }
                l.push_back(g);
            }
            return true;
        }
        void GeoJsonGeometry(const JVal* g, GeoFeature& f, int depth)
        {
            if (!g || !g->IsObj() || depth > 6) return;
            const JVal* ty = g->Get("type");
            if (!ty || !ty->IsStr()) return;
            const JVal* co = g->Get("coordinates");
            const std::string& t = ty->s;
            if (t == "GeometryCollection") { if (const JVal* gs = g->Get("geometries")) if (gs->IsArr()) for (const JVal& x : gs->a) GeoJsonGeometry(&x, f, depth + 1); return; }
            if (!co || !co->IsArr()) return;
            auto pushPoly = [&](const JVal& rings)
            {
                GeoPoly pg;
                for (const JVal& r : rings.a) { GeoLine l; if (GeoJsonCoords(r, l) && l.size() >= 3) pg.rings.push_back(std::move(l)); }
                if (!pg.rings.empty()) f.polys.push_back(std::move(pg));
            };
            if (t == "Point")           { GeoLine l; l.reserve(1); JVal wrap; wrap.t = JVal::T::Arr; wrap.a.push_back(*co); if (GeoJsonCoords(wrap, l) && !l.empty()) f.points.push_back(l[0]); }
            else if (t == "MultiPoint") { GeoLine l; if (GeoJsonCoords(*co, l)) for (const GeoPt& p : l) f.points.push_back(p); }
            else if (t == "LineString") { GeoLine l; if (GeoJsonCoords(*co, l) && l.size() >= 2) f.lines.push_back(std::move(l)); }
            else if (t == "MultiLineString") { for (const JVal& x : co->a) { GeoLine l; if (GeoJsonCoords(x, l) && l.size() >= 2) f.lines.push_back(std::move(l)); } }
            else if (t == "Polygon")    pushPoly(*co);
            else if (t == "MultiPolygon") { for (const JVal& x : co->a) if (x.IsArr()) pushPoly(x); }
        }
    }

    namespace
    {
        // ---- GeoJSON / GeoJSON sequence ------------------------------------------------------------------------------------------------
        // Reads the CRS member ("crs": { "properties": { "name": "urn:ogc:def:crs:EPSG::3857" } }).  RFC 7946 files are WGS84.
        bool GeoJsonCrs(const JVal& top, CrsDef& crs)
        {
            const JVal* cr = top.Get("crs");
            if (!cr) return false;
            const JVal* pr = cr->Get("properties");
            const JVal* nm = pr ? pr->Get("name") : nullptr;
            return nm && nm->IsStr() && crs.Parse(nm->s);
        }
        void GeoJsonFeature(LoadCtx& c, const JVal& feat, const CrsDef& crs, const std::string& hint)
        {
            GeoFeature f;
            const JVal* ty = feat.Get("type");
            if (ty && ty->IsStr() && ty->s == "Feature")
            {
                GeoJsonGeometry(feat.Get("geometry"), f, 0);
                const JVal* pr = feat.Get("properties");
                if (pr && pr->IsObj())
                    for (const auto& kv : pr->o)
                    {
                        if (kv.second.IsObj() || kv.second.IsArr())
                        {
                            // osmtogeojson keeps the OSM tags in properties.tags; other nested values are not tags
                            if (kv.first == "tags" && kv.second.IsObj()) for (const auto& tv : kv.second.o) f.attrs.emplace_back(tv.first, JText(&tv.second));
                            continue;
                        }
                        f.attrs.emplace_back(kv.first, JText(&kv.second));
                    }
            }
            else GeoJsonGeometry(&feat, f, 0);                                  // a bare geometry object
            if (!f.Empty()) EmitFeature(c, f, crs, hint);
        }
        bool LoadGeoJson(const uint8_t* data, size_t size, LoadCtx& c)
        {
            JsonParser jp(reinterpret_cast<const char*>(data), reinterpret_cast<const char*>(data) + size);
            CrsDef crs;
            bool crsKnown = false, crsDone = false;
            const std::string hint = HintOf(c);
            auto element = [&](JVal& e, const JVal& top) -> bool
            {
                if (!crsDone) { crsDone = true; CrsDef fc; crsKnown = GeoJsonCrs(top, fc); crs = ChooseCrs(c, fc, crsKnown); }
                GeoJsonFeature(c, e, crs, hint);
                return true;
            };
            const std::function<bool(JVal&, const JVal&)> sink = element;
            JVal top;
            if (!jp.Parse(top, &sink)) { c.msgs.push_back(c.name + ": " + jp.Error()); return false; }
            if (!crsDone)                                                       // single Feature / bare geometry / empty collection
            {
                CrsDef fc; crsKnown = GeoJsonCrs(top, fc); crs = ChooseCrs(c, fc, crsKnown);
                if (!crs.IsValid()) { c.msgs.push_back(c.name + ": unsupported CRS (re-export as EPSG:4326, 3857 or a UTM zone)"); return false; }
                const JVal* ty = top.Get("type");
                if (ty && ty->IsStr() && ty->s == "FeatureCollection") return true;
                GeoJsonFeature(c, top, crs, hint);
            }
            if (!crs.IsValid()) { c.msgs.push_back(c.name + ": unsupported CRS (re-export as EPSG:4326, 3857 or a UTM zone)"); return false; }
            return c.features > 0;
        }
        bool LoadGeoJsonSeq(const uint8_t* data, size_t size, LoadCtx& c)
        {
            const std::string hint = HintOf(c);
            CrsDef crs = ChooseCrs(c, CrsDef(), false);
            size_t i = 0;
            while (i < size)
            {
                size_t e = i;
                while (e < size && data[e] != '\n') ++e;
                while (i < e && (data[i] == 0x1E || data[i] == ' ' || data[i] == '\r' || data[i] == '\t')) ++i;     // RS separators of RFC 8142
                if (i < e)
                {
                    JsonParser jp(reinterpret_cast<const char*>(data + i), reinterpret_cast<const char*>(data + e));
                    JVal v;
                    if (jp.Parse(v)) GeoJsonFeature(c, v, crs, hint);
                }
                i = e + 1;
            }
            return c.features > 0;
        }

        // ---- GPS tracks -> map ways + ImportedTrack ----------------------------------------------------------------------------------------
        void EmitTrack(LoadCtx& c, ImportedTrack&& t)
        {
            if (t.samples.size() < 2) return;
            std::vector<int64_t> refs;
            refs.reserve(t.samples.size());
            double lastLat = 0.0, lastLon = 0.0; bool have = false;
            for (size_t i = 0; i < t.samples.size(); ++i)
            {
                const TrackSample& s = t.samples[i];
                if (!InGeoRange(s.lat, s.lon)) continue;
                // ~1.5 m decimation: a GPS log at 1 Hz is far denser than the map needs
                if (have && i + 1 < t.samples.size() && std::fabs(s.lat - lastLat) < 1.35e-5 && std::fabs(s.lon - lastLon) < 1.35e-5) continue;
                refs.push_back(PutNode(c, c.nextId++, s.lat, s.lon, TagList()));
                lastLat = s.lat; lastLon = s.lon; have = true;
            }
            if (refs.size() >= 2)
            {
                TagList tg; tg.emplace_back("gps_trace", t.isRoute ? "route" : "yes");
                if (!t.name.empty()) tg.emplace_back("name", t.name);
                PutWay(c, c.nextId++, refs, tg);
                ++c.features;
            }
            c.tracks.push_back(std::move(t));
        }
        void EmitWaypoint(LoadCtx& c, double lat, double lon, const std::string& name, bool hasEle, double ele, const std::string& desc)
        {
            if (!InGeoRange(lat, lon)) return;
            TagList t;
            t.emplace_back("tourism", "attraction");
            t.emplace_back("gps_waypoint", "yes");
            t.emplace_back("name", !name.empty() ? name : (!desc.empty() ? desc : std::string("Waypoint")));
            if (hasEle) t.emplace_back("ele", std::to_string(static_cast<int>(std::lround(ele))));
            PutNode(c, c.nextId++, lat, lon, t);
            ++c.features;
        }
        std::string LocalName(const std::string& q) { const size_t p = q.rfind(':'); return p == std::string::npos ? q : q.substr(p + 1); }
        std::string AttrOf(const std::vector<XMLAttribute>& attrs, const char* key)
        {
            for (const XMLAttribute& a : attrs) if (a.name == key) return std::string(a.value);
            return {};
        }
        std::string Trim(const std::string& s)
        {
            size_t b = 0, e = s.size();
            while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
            while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
            return s.substr(b, e - b);
        }

        // ---- GPX ---------------------------------------------------------------------------------------------------------------------
        bool LoadGpx(const uint8_t* data, size_t size, LoadCtx& c)
        {
            enum class In { None, Wpt, Trk, Rte };
            In in = In::None;
            bool inPoint = false;
            TrackSample pt; std::string ptName, ptDesc, trackName, text;
            bool collect = false;
            ImportedTrack seg; int segNo = 0;
            auto finishSeg = [&](bool route)
            {
                if (seg.samples.size() >= 2)
                {
                    seg.isRoute = route;
                    seg.name = trackName.empty() ? BaseName(c.name) : trackName;
                    if (segNo > 0) seg.name += " #" + std::to_string(segNo + 1);
                    ++segNo;
                    EmitTrack(c, std::move(seg));
                }
                seg = ImportedTrack();
            };
            XMLSAXCallbacks cb;
            cb.onStartElement = [&](const std::string& q, const std::string&, const std::string&, const std::vector<XMLAttribute>& attrs)
            {
                const std::string n = LocalName(q);
                text.clear();
                collect = false;
                if (n == "wpt" || n == "trkpt" || n == "rtept")
                {
                    pt = TrackSample(); ptName.clear(); ptDesc.clear();
                    pt.lat = ParseDouble(AttrOf(attrs, "lat")); pt.lon = ParseDouble(AttrOf(attrs, "lon"));
                    inPoint = true;
                    if (n == "wpt") in = In::Wpt;
                }
                else if (n == "trk")    { in = In::Trk; trackName.clear(); segNo = 0; seg = ImportedTrack(); }
                else if (n == "rte")    { in = In::Rte; trackName.clear(); segNo = 0; seg = ImportedTrack(); }
                else if (n == "trkseg") { seg = ImportedTrack(); }
                else if (n == "ele" || n == "time" || n == "name" || n == "desc" || n == "cmt" || n == "sym") collect = true;
            };
            cb.onCharacters = [&](const std::string& t, bool) { if (collect) text += t; };
            cb.onEndElement = [&](const std::string& q, const std::string&, const std::string&)
            {
                const std::string n = LocalName(q);
                if (n == "ele")       { pt.ele = static_cast<float>(ParseDouble(Trim(text))); pt.hasEle = true; }
                else if (n == "time") { double t; if (ParseIsoTime(Trim(text), t)) pt.time = t; }
                else if (n == "name") { if (inPoint) ptName = Trim(text); else if (in == In::Trk || in == In::Rte) trackName = Trim(text); }
                else if (n == "desc" || n == "cmt") { if (inPoint && ptDesc.empty()) ptDesc = Trim(text); }
                else if (n == "wpt")  { EmitWaypoint(c, pt.lat, pt.lon, ptName, pt.hasEle, pt.ele, ptDesc); inPoint = false; in = In::None; }
                else if (n == "trkpt" || n == "rtept") { seg.samples.push_back(pt); inPoint = false; }
                else if (n == "trkseg") finishSeg(false);
                else if (n == "trk")    { finishSeg(false); in = In::None; }
                else if (n == "rte")    { finishSeg(true);  in = In::None; }
                collect = false;
            };
            XMLParser parser;
            parser.SetNamespaceProcessing(false);
            const XMLParseResult res = parser.ParseMemorySAX(data, size, cb);
            if (!res) { c.msgs.push_back(c.name + ": GPX: " + res.description + " (line " + std::to_string(res.line) + ")"); return false; }
            return c.features > 0;
        }

        // ---- KML (+ KMZ through the zip layer) ------------------------------------------------------------------------------------------
        void ParseKmlCoords(const std::string& s, GeoLine& out)
        {
            out.clear();
            size_t i = 0;
            while (i < s.size())
            {
                while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
                if (i >= s.size()) break;
                GeoPt g; double v[3] = { 0, 0, 0 }; int n = 0;
                while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n')
                {
                    size_t used = 0; bool ok = false;
                    // ',' separates the numbers here: hand ParseNumber only the digits up to the next comma / space
                    size_t e = i;
                    while (e < s.size() && s[e] != ',' && s[e] != ' ' && s[e] != '\t' && s[e] != '\r' && s[e] != '\n') ++e;
                    const double d = ParseNumber(std::string_view(s).substr(i, e - i), used, ok);
                    if (ok && n < 3) v[n++] = d;
                    i = e;
                    if (i < s.size() && s[i] == ',') ++i;
                }
                if (n >= 2) { g.x = v[0]; g.y = v[1]; if (n >= 3) { g.z = v[2]; g.hasZ = true; } out.push_back(g); }
            }
        }
        bool LoadKml(const uint8_t* data, size_t size, LoadCtx& c)
        {
            std::vector<std::string> stack;
            std::string text;
            bool collect = false;
            GeoFeature pm; TagList pmAttrs; bool inPlacemark = false;
            GeoPoly poly; bool innerRing = false; GeoLine coords;
            std::string dataName;
            std::vector<std::string> whens; std::vector<GeoPt> trackCoords;
            // GroundOverlay
            bool inOverlay = false; std::string ovName, ovHref; double ovN = 0, ovS = 0, ovE = 0, ovW = 0; bool ovBox = false;
            const std::string hintBase = HintOf(c);
            const CrsDef crs = CrsDef();                                        // KML is always WGS84 lon / lat
            XMLSAXCallbacks cb;
            cb.onStartElement = [&](const std::string& q, const std::string&, const std::string&, const std::vector<XMLAttribute>& attrs)
            {
                const std::string n = LocalName(q);
                stack.push_back(n);
                text.clear();
                collect = (n == "name" || n == "coordinates" || n == "SimpleData" || n == "value" || n == "when" || n == "coord" || n == "href" || n == "north" || n == "south" ||
                           n == "east" || n == "west" || n == "description");
                if (n == "Placemark") { pm = GeoFeature(); pmAttrs.clear(); inPlacemark = true; poly = GeoPoly(); }
                else if (n == "outerBoundaryIs") innerRing = false;
                else if (n == "innerBoundaryIs") innerRing = true;
                else if (n == "Polygon") poly = GeoPoly();
                else if (n == "SimpleData") dataName = AttrOf(attrs, "name");
                else if (n == "Data") dataName = AttrOf(attrs, "name");
                else if (n == "Track") { whens.clear(); trackCoords.clear(); }
                else if (n == "GroundOverlay") { inOverlay = true; ovName.clear(); ovHref.clear(); ovBox = false; }
            };
            cb.onCharacters = [&](const std::string& t, bool) { if (collect) text += t; };
            cb.onEndElement = [&](const std::string& q, const std::string&, const std::string&)
            {
                const std::string n = LocalName(q);
                const std::string parent = stack.size() >= 2 ? stack[stack.size() - 2] : std::string();
                if (n == "coordinates") ParseKmlCoords(text, coords);
                else if (n == "name")
                {
                    if (inPlacemark && parent == "Placemark") pmAttrs.emplace_back("name", Trim(text));
                    else if (inOverlay && parent == "GroundOverlay") ovName = Trim(text);
                }
                else if (n == "description" && inPlacemark && parent == "Placemark") { const std::string d = Trim(text); if (d.size() < 200) pmAttrs.emplace_back("description", d); }
                else if (n == "SimpleData" && inPlacemark) { if (!dataName.empty()) pmAttrs.emplace_back(dataName, Trim(text)); }
                else if (n == "value" && inPlacemark && parent == "Data") { if (!dataName.empty()) pmAttrs.emplace_back(dataName, Trim(text)); }
                else if (n == "Point") { if (!coords.empty()) pm.points.push_back(coords[0]); }
                else if (n == "LineString") { if (coords.size() >= 2) pm.lines.push_back(coords); }
                else if (n == "LinearRing") { if (coords.size() >= 3) { if (innerRing && !poly.rings.empty()) poly.rings.push_back(coords); else if (!innerRing) poly.rings.insert(poly.rings.begin(), coords); } }
                else if (n == "Polygon") { if (!poly.rings.empty()) pm.polys.push_back(poly); poly = GeoPoly(); }
                else if (n == "when") whens.push_back(Trim(text));
                else if (n == "coord")
                {
                    GeoPt g; double v[3] = { 0, 0, 0 }; int k = 0; size_t i = 0; const std::string t = Trim(text);
                    while (i < t.size() && k < 3)
                    {
                        size_t used = 0; bool ok = false;
                        v[k] = ParseNumber(std::string_view(t).substr(i), used, ok);
                        if (!ok) break;
                        ++k; i += used;
                        while (i < t.size() && t[i] == ' ') ++i;
                    }
                    if (k >= 2) { g.x = v[0]; g.y = v[1]; g.z = v[2]; g.hasZ = k >= 3; trackCoords.push_back(g); }
                }
                else if (n == "Track")
                {
                    // gx:Track: parallel <when> / <gx:coord> lists -> a timed GPS track
                    ImportedTrack tr; tr.name = pmAttrs.empty() ? BaseName(c.name) : pmAttrs[0].second;
                    GeoLine ln;
                    for (size_t i = 0; i < trackCoords.size(); ++i)
                    {
                        TrackSample s; s.lon = trackCoords[i].x; s.lat = trackCoords[i].y; s.hasEle = trackCoords[i].hasZ; s.ele = static_cast<float>(trackCoords[i].z);
                        double t; if (i < whens.size() && ParseIsoTime(whens[i], t)) s.time = t;
                        tr.samples.push_back(s); ln.push_back(trackCoords[i]);
                    }
                    EmitTrack(c, std::move(tr));
                }
                else if (n == "href" && inOverlay) ovHref = Trim(text);
                else if (n == "north") ovN = ParseDouble(Trim(text)), ovBox = true;
                else if (n == "south") ovS = ParseDouble(Trim(text));
                else if (n == "east")  ovE = ParseDouble(Trim(text));
                else if (n == "west")  ovW = ParseDouble(Trim(text));
                else if (n == "Placemark")
                {
                    pm.attrs = pmAttrs;
                    if (!pm.Empty()) EmitFeature(c, pm, crs, hintBase);
                    inPlacemark = false;
                }
                else if (n == "GroundOverlay")
                {
                    inOverlay = false;
                    std::vector<uint8_t> img;
                    if (ovBox && !ovHref.empty() && ovHref.compare(0, 4, "http") != 0 && c.resolve && c.resolve(ovHref, img))
                    {
                        GeoRaster r;
                        r.name = ovName.empty() ? ovHref : ovName;
                        if (DecodeImageData(img.data(), img.size(), c.decoder, r.width, r.height, r.rgba) && r.width > 0 && r.height > 0)
                        {
                            r.geo[0] = (ovE - ovW) / r.width; r.geo[1] = 0.0; r.geo[2] = ovW;
                            r.geo[3] = 0.0; r.geo[4] = -(ovN - ovS) / r.height; r.geo[5] = ovN;
                            r.crs.kind = CrsDef::Kind::Geographic;
                            if (r.Prepare()) { c.rasters.push_back(std::move(r)); ++c.features; }
                        }
                        else c.msgs.push_back(c.name + ": ground overlay image " + ovHref + " could not be decoded");
                    }
                    else if (ovBox && !ovHref.empty()) c.msgs.push_back(c.name + ": ground overlay " + ovHref + " not found (online imagery is not downloaded)");
                }
                if (!stack.empty()) stack.pop_back();
                collect = false;
            };
            XMLParser parser;
            parser.SetNamespaceProcessing(false);
            const XMLParseResult res = parser.ParseMemorySAX(data, size, cb);
            if (!res) { c.msgs.push_back(c.name + ": KML: " + res.description + " (line " + std::to_string(res.line) + ")"); return false; }
            return c.features > 0;
        }

        // ---- delimited text (CSV / TSV) and WKT lists ----------------------------------------------------------------------------------
        void SplitCsvLine(const std::string& line, char delim, std::vector<std::string>& out)
        {
            out.clear();
            std::string cur; bool q = false;
            for (size_t i = 0; i < line.size(); ++i)
            {
                const char ch = line[i];
                if (q) { if (ch == '"') { if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; ++i; } else q = false; } else cur += ch; }
                else if (ch == '"') q = true;
                else if (ch == delim) { out.push_back(cur); cur.clear(); }
                else cur += ch;
            }
            out.push_back(cur);
        }
        // Splits the buffer into logical rows (a quoted field may contain line breaks).
        void CsvRows(const uint8_t* d, size_t n, std::vector<std::string>& rows)
        {
            std::string cur; bool q = false;
            size_t i = (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) ? 3 : 0;
            for (; i < n; ++i)
            {
                const char ch = static_cast<char>(d[i]);
                if (ch == '"') q = !q;
                if (!q && (ch == '\n' || ch == '\r')) { if (!cur.empty()) rows.push_back(cur); cur.clear(); continue; }
                cur += ch;
            }
            if (!cur.empty()) rows.push_back(cur);
        }
        bool LoadCsv(const uint8_t* data, size_t size, LoadCtx& c)
        {
            std::vector<std::string> rows;
            CsvRows(data, size, rows);
            if (rows.size() < 2) return false;
            const size_t commas = static_cast<size_t>(std::count(rows[0].begin(), rows[0].end(), ',')), semis = static_cast<size_t>(std::count(rows[0].begin(), rows[0].end(), ';')),
                         tabs = static_cast<size_t>(std::count(rows[0].begin(), rows[0].end(), '\t'));
            const char delim = tabs > commas && tabs > semis ? '\t' : (semis > commas ? ';' : ',');
            std::vector<std::string> head, cell;
            SplitCsvLine(rows[0], delim, head);
            int ix = -1, iy = -1, iw = -1;
            for (size_t i = 0; i < head.size(); ++i)
            {
                const std::string h = LowerAscii(Trim(head[i]));
                if (iw < 0 && (h == "wkt" || h == "geom" || h == "the_geom" || h == "geometry" || h == "wkt_geom" || h == "shape")) iw = static_cast<int>(i);
                else if (ix < 0 && (h == "lon" || h == "long" || h == "lng" || h == "longitude" || h == "x" || h == "easting" || h == "x_coord" || h == "xcoord" || h == "lon_dd" || h == "x_long")) ix = static_cast<int>(i);
                else if (iy < 0 && (h == "lat" || h == "latitude" || h == "y" || h == "northing" || h == "y_coord" || h == "ycoord" || h == "lat_dd" || h == "y_lat")) iy = static_cast<int>(i);
            }
            if (iw < 0 && (ix < 0 || iy < 0)) { c.msgs.push_back(c.name + ": CSV needs lon / lat columns (lon, lng, longitude, x ... / lat, latitude, y ...) or a WKT column"); return false; }
            const std::string hint = HintOf(c);
            CrsDef crs = ChooseCrs(c, CrsDef(), false);
            bool checkedRange = false;
            for (size_t r = 1; r < rows.size(); ++r)
            {
                SplitCsvLine(rows[r], delim, cell);
                GeoFeature f;
                if (iw >= 0 && static_cast<size_t>(iw) < cell.size()) { if (!ParseWkt(cell[static_cast<size_t>(iw)], f)) continue; }
                else
                {
                    if (static_cast<size_t>(ix) >= cell.size() || static_cast<size_t>(iy) >= cell.size()) continue;
                    GeoPt g; g.x = ParseDouble(Trim(cell[static_cast<size_t>(ix)]), 1e30); g.y = ParseDouble(Trim(cell[static_cast<size_t>(iy)]), 1e30);
                    if (g.x > 1e29 || g.y > 1e29) continue;
                    f.points.push_back(g);
                }
                if (!checkedRange && crs.kind == CrsDef::Kind::Geographic && c.opt.crs.empty())
                {
                    checkedRange = true;
                    const GeoPt& g = !f.points.empty() ? f.points[0] : (!f.lines.empty() ? f.lines[0][0] : f.polys[0].rings[0][0]);
                    if (std::fabs(g.x) > 360.0 || std::fabs(g.y) > 90.0) { c.msgs.push_back(c.name + ": coordinates are not degrees; set SourceOptions::crs (for example \"EPSG:32755\")"); return false; }
                }
                for (size_t i = 0; i < head.size() && i < cell.size(); ++i)
                    if (static_cast<int>(i) != ix && static_cast<int>(i) != iy && static_cast<int>(i) != iw) f.attrs.emplace_back(Trim(head[i]), Trim(cell[i]));
                EmitFeature(c, f, crs, hint);
            }
            return c.features > 0;
        }
        bool LoadWktList(const uint8_t* data, size_t size, LoadCtx& c)
        {
            const std::string hint = HintOf(c);
            CrsDef crs = ChooseCrs(c, CrsDef(), false);
            size_t i = 0;
            while (i < size)
            {
                size_t e = i;
                while (e < size && data[e] != '\n') ++e;
                GeoFeature f;
                if (ParseWkt(std::string_view(reinterpret_cast<const char*>(data + i), e - i), f)) EmitFeature(c, f, crs, hint);
                i = e + 1;
            }
            return c.features > 0;
        }

        // ---- GPS logs: NMEA 0183, OziExplorer waypoints, RTKLIB solutions ---------------------------------------------------------------
        double NmeaAngle(const std::string& v, const std::string& hemi)         // ddmm.mmmm / dddmm.mmmm -> degrees
        {
            if (v.size() < 4) return 1e30;
            const size_t dot = v.find('.');
            const size_t degDigits = (dot == std::string::npos ? v.size() : dot) - 2;
            const double deg = ParseDouble(v.substr(0, degDigits)), minutes = ParseDouble(v.substr(degDigits));
            const double r = deg + minutes / 60.0;
            return (hemi == "S" || hemi == "W") ? -r : r;
        }
        bool LoadNmea(const uint8_t* data, size_t size, LoadCtx& c)
        {
            const std::string all(reinterpret_cast<const char*>(data), size);
            const bool haveRmc = all.find("RMC,") != std::string::npos;
            ImportedTrack tr; tr.name = BaseName(c.name);
            double dayEpoch = -1.0;                                              // from the last RMC date
            std::vector<std::string> f;
            size_t i = 0;
            while (i < all.size())
            {
                size_t e = all.find('\n', i);
                if (e == std::string::npos) e = all.size();
                std::string line = all.substr(i, e - i);
                i = e + 1;
                const size_t dollar = line.find('$');
                if (dollar == std::string::npos) continue;
                line = line.substr(dollar);
                const size_t star = line.find('*');
                if (star != std::string::npos) line.resize(star);
                SplitCsvLine(line, ',', f);
                if (f.empty() || f[0].size() < 6) continue;
                const std::string type = f[0].substr(f[0].size() - 3);
                auto hms = [&](const std::string& t) -> double { return t.size() >= 6 ? ParseDouble(t.substr(0, 2)) * 3600.0 + ParseDouble(t.substr(2, 2)) * 60.0 + ParseDouble(t.substr(4)) : -1.0; };
                TrackSample s;
                if (type == "RMC" && f.size() >= 10 && f[2] == "A")
                {
                    s.lat = NmeaAngle(f[3], f[4]); s.lon = NmeaAngle(f[5], f[6]);
                    const double sod = hms(f[1]);
                    if (f[9].size() == 6)
                    {
                        const int d = static_cast<int>(ParseDouble(f[9].substr(0, 2))), m = static_cast<int>(ParseDouble(f[9].substr(2, 2))), y = 2000 + static_cast<int>(ParseDouble(f[9].substr(4, 2)));
                        dayEpoch = static_cast<double>(DaysFromCivil(y, m, d)) * 86400.0;
                    }
                    s.time = (dayEpoch >= 0.0 && sod >= 0.0) ? dayEpoch + sod : sod;
                }
                else if (!haveRmc && type == "GGA" && f.size() >= 10 && ParseDouble(f[6]) > 0.0)
                {
                    s.lat = NmeaAngle(f[2], f[3]); s.lon = NmeaAngle(f[4], f[5]);
                    s.time = hms(f[1]);
                    if (f.size() > 9 && !f[9].empty()) { s.ele = static_cast<float>(ParseDouble(f[9])); s.hasEle = true; }
                }
                else continue;
                if (!InGeoRange(s.lat, s.lon)) continue;
                tr.samples.push_back(s);
            }
            EmitTrack(c, std::move(tr));
            return c.features > 0;
        }
        bool LoadOziWpt(const uint8_t* data, size_t size, LoadCtx& c)
        {
            const std::string all(reinterpret_cast<const char*>(data), size);
            std::vector<std::string> f;
            size_t i = 0; int lineNo = 0;
            while (i < all.size())
            {
                size_t e = all.find('\n', i);
                if (e == std::string::npos) e = all.size();
                const std::string line = Trim(all.substr(i, e - i));
                i = e + 1;
                if (++lineNo <= 4 || line.empty()) continue;                    // 4 header lines
                SplitCsvLine(line, ',', f);
                if (f.size() < 4) continue;
                const double alt = f.size() > 14 ? ParseDouble(Trim(f[14]), -777.0) : -777.0;     // feet; -777 = none
                EmitWaypoint(c, ParseDouble(Trim(f[2]), 1e30), ParseDouble(Trim(f[3]), 1e30), Trim(f[1]), alt > -700.0, alt * 0.3048, f.size() > 10 ? Trim(f[10]) : std::string());
            }
            return c.features > 0;
        }
        bool LoadRtkLibPos(const uint8_t* data, size_t size, LoadCtx& c)
        {
            const std::string all(reinterpret_cast<const char*>(data), size);
            ImportedTrack tr; tr.name = BaseName(c.name);
            const bool gpst = all.find("GPST") != std::string::npos && all.find("UTC") == std::string::npos;
            size_t i = 0;
            while (i < all.size())
            {
                size_t e = all.find('\n', i);
                if (e == std::string::npos) e = all.size();
                const std::string line = Trim(all.substr(i, e - i));
                i = e + 1;
                if (line.empty() || line[0] == '%') continue;
                // "2024/05/17 08:30:12.000   -33.868800  151.209300   45.123   1   8 ..."  (latitude / longitude / height columns)
                if (line.size() < 22) continue;
                double t = -1.0;
                std::string ts = line.substr(0, 23);
                if (!ParseIsoTime(ts, t)) continue;
                if (gpst) t -= 18.0;                                              // GPS time runs ahead of UTC by the leap seconds (18 s since 2017)
                size_t p = line.find_first_of(" \t", 20);
                if (p == std::string::npos) continue;
                TrackSample s; s.time = t;
                size_t used = 0; bool ok = false;
                s.lat = ParseNumber(std::string_view(line).substr(p), used, ok); if (!ok) continue; p += used;
                s.lon = ParseNumber(std::string_view(line).substr(p), used, ok); if (!ok) continue; p += used;
                const double h = ParseNumber(std::string_view(line).substr(p), used, ok);
                if (ok) { s.ele = static_cast<float>(h); s.hasEle = true; }
                if (!InGeoRange(s.lat, s.lon)) continue;
                tr.samples.push_back(s);
            }
            EmitTrack(c, std::move(tr));
            return c.features > 0;
        }
    }

    namespace
    {
        // ---- text encoding -------------------------------------------------------------------------------------------------------------
        bool IsValidUtf8(const std::string& s)
        {
            size_t i = 0;
            while (i < s.size())
            {
                const uint8_t b = static_cast<uint8_t>(s[i]);
                size_t extra = b < 0x80 ? 0 : (b >= 0xC2 && b < 0xE0 ? 1 : (b >= 0xE0 && b < 0xF0 ? 2 : (b >= 0xF0 && b < 0xF5 ? 3 : 99)));
                if (extra == 99 || i + extra >= s.size() + (extra ? 0 : 1)) { if (extra) return false; }
                for (size_t k = 1; k <= extra; ++k) if (i + k >= s.size() || (static_cast<uint8_t>(s[i + k]) & 0xC0) != 0x80) return false;
                i += extra + 1;
            }
            return true;
        }
        std::string Latin1ToUtf8(const std::string& s)
        {
            std::string r; r.reserve(s.size() + 8);
            for (char ch : s)
            {
                const uint8_t b = static_cast<uint8_t>(ch);
                if (b < 0x80) r += ch; else { r += static_cast<char>(0xC0 | (b >> 6)); r += static_cast<char>(0x80 | (b & 0x3F)); }
            }
            return r;
        }
        // dBASE text is in the file's code page (see the .cpg): UTF-8 is kept, anything else is read as Latin-1 / Windows-1252.
        std::string DbfText(const std::string& s, bool forceLatin1)
        {
            if (!forceLatin1 && IsValidUtf8(s)) return s;
            return Latin1ToUtf8(s);
        }

        // ---- dBASE (.dbf) ----------------------------------------------------------------------------------------------------------------
        struct DbfTable
        {
            std::vector<std::string> names; std::vector<char> types; std::vector<uint32_t> lens;
            const uint8_t* rec = nullptr; uint32_t count = 0; size_t recLen = 0; size_t dataEnd = 0; bool latin1 = false;
            bool Open(const uint8_t* d, size_t n)
            {
                if (n < 33) return false;
                count = Le32(d + 4);
                const size_t headLen = Le16(d + 8);
                recLen = Le16(d + 10);
                if (headLen < 33 || headLen > n || recLen == 0) return false;
                for (size_t p = 32; p + 32 <= headLen && d[p] != 0x0D; p += 32)
                {
                    char name[12]; std::memcpy(name, d + p, 11); name[11] = 0;
                    names.emplace_back(name);
                    types.push_back(static_cast<char>(d[p + 11]));
                    lens.push_back(d[p + 16]);
                }
                rec = d + headLen;
                if (static_cast<uint64_t>(count) * recLen > n - headLen) count = static_cast<uint32_t>((n - headLen) / recLen);   // truncated file
                dataEnd = headLen + static_cast<size_t>(count) * recLen;
                return !names.empty();
            }
            bool Row(uint32_t i, TagList& out) const
            {
                out.clear();
                if (i >= count) return false;
                const uint8_t* r = rec + static_cast<size_t>(i) * recLen;
                if (r[0] == 0x2A) return false;                                           // deleted record
                size_t off = 1;
                for (size_t f = 0; f < names.size(); ++f)
                {
                    const size_t len = lens[f];
                    if (off + len > recLen) break;
                    std::string v(reinterpret_cast<const char*>(r + off), len);
                    off += len;
                    size_t e = v.size();
                    while (e > 0 && (v[e - 1] == ' ' || v[e - 1] == '\0')) --e;
                    size_t b = 0;
                    while (b < e && v[b] == ' ') ++b;
                    v = v.substr(b, e - b);
                    if (v.empty()) continue;
                    if (types[f] == 'L') { out.emplace_back(names[f], (v[0] == 'T' || v[0] == 't' || v[0] == 'Y' || v[0] == 'y') ? "yes" : "no"); continue; }
                    if ((types[f] == 'N' || types[f] == 'F') && v.find('.') != std::string::npos)         // 12.500000 -> 12.5
                    {
                        while (!v.empty() && v.back() == '0') v.pop_back();
                        if (!v.empty() && v.back() == '.') v.pop_back();
                        if (v.empty() || v == "-") v = "0";
                    }
                    out.emplace_back(names[f], types[f] == 'C' ? DbfText(v, latin1) : v);
                }
                return true;
            }
        };

        // ---- shapefile (.shp) --------------------------------------------------------------------------------------------------------------
        double RingArea2(const GeoLine& r)                                                   // signed 2 * area; < 0 = clockwise (y up)
        {
            double a = 0.0;
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) a += (r[j].x * r[i].y) - (r[i].x * r[j].y);
            return a;
        }
        bool GeoPointInRing(const GeoLine& r, double x, double y)
        {
            bool in = false;
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                if (((r[i].y > y) != (r[j].y > y)) && (x < (r[j].x - r[i].x) * (y - r[i].y) / (r[j].y - r[i].y) + r[i].x)) in = !in;
            return in;
        }
        bool LoadShapefile(const uint8_t* d, size_t n, LoadCtx& c)
        {
            if (n < 100 || Be32(d) != 9994u) { c.msgs.push_back(c.name + ": not a shapefile"); return false; }
            const std::string base = BaseName(c.name);
            // sidecars
            std::vector<uint8_t> dbfBytes, prjBytes, cpgBytes;
            DbfTable dbf; bool haveDbf = false;
            if (c.resolve && c.resolve(base + ".dbf", dbfBytes)) haveDbf = dbf.Open(dbfBytes.data(), dbfBytes.size());
            else c.msgs.push_back(c.name + ": no .dbf next to the shapefile: features get no attributes (names, heights, classes)");
            if (haveDbf && c.resolve && c.resolve(base + ".cpg", cpgBytes))
            {
                const std::string cp = LowerAscii(std::string(cpgBytes.begin(), cpgBytes.end()));
                dbf.latin1 = cp.find("8859") != std::string::npos || cp.find("1252") != std::string::npos || cp.find("latin") != std::string::npos;
            }
            CrsDef fileCrs; bool haveCrs = false;
            if (c.resolve && c.resolve(base + ".prj", prjBytes))
            {
                haveCrs = fileCrs.Parse(std::string(prjBytes.begin(), prjBytes.end()));
                if (!haveCrs && c.opt.crs.empty())
                {
                    c.msgs.push_back(c.name + ": the .prj describes a projection the importer cannot convert (supported: geographic, Web Mercator, UTM / Transverse Mercator); "
                                              "reproject the layer to EPSG:4326 in QGIS or set SourceOptions::crs");
                    return false;
                }
            }
            const CrsDef crs = ChooseCrs(c, fileCrs, haveCrs);
            if (!crs.IsValid()) { c.msgs.push_back(c.name + ": unsupported CRS override"); return false; }
            const std::string hint = HintOf(c);

            const int32_t shapeType = static_cast<int32_t>(Le32(d + 32));
            (void)shapeType;
            size_t pos = 100;
            uint32_t recIndex = 0;
            bool rangeChecked = false;
            TagList attrs;
            while (pos + 12 <= n)
            {
                const size_t bytes = static_cast<size_t>(Be32(d + pos + 4)) * 2;
                const uint8_t* r = d + pos + 8;
                pos += 8 + bytes;
                if (pos > n || bytes < 4) break;
                const uint32_t idx = recIndex++;
                const int32_t t = static_cast<int32_t>(Le32(r));
                GeoFeature f;
                auto pt = [&](size_t off, GeoPt& g) -> bool { if (off + 16 > bytes) return false; g.x = LeF64(r + off); g.y = LeF64(r + off + 8); return g.x == g.x && g.y == g.y; };
                switch (t)
                {
                    case 1: case 11: case 21:
                    {
                        GeoPt g;
                        if (!pt(4, g)) continue;
                        if (t == 11 && 28 <= bytes) { g.z = LeF64(r + 20); g.hasZ = true; }
                        f.points.push_back(g);
                        break;
                    }
                    case 8: case 18: case 28:
                    {
                        if (bytes < 40) continue;
                        const uint32_t np = Le32(r + 36);
                        if (np > (bytes - 40) / 16) continue;
                        for (uint32_t i = 0; i < np; ++i) { GeoPt g; if (pt(40 + static_cast<size_t>(i) * 16, g)) f.points.push_back(g); }
                        break;
                    }
                    case 3: case 13: case 23: case 5: case 15: case 25:
                    {
                        if (bytes < 44) continue;
                        const uint32_t np = Le32(r + 36 + 0 + 4), nparts = Le32(r + 36);
                        if (nparts > bytes / 4 || np > bytes / 16 || 44 + static_cast<size_t>(nparts) * 4 + static_cast<size_t>(np) * 16 > bytes) continue;
                        const size_t ptsOff = 44 + static_cast<size_t>(nparts) * 4;
                        const bool hasZ = (t == 13 || t == 15) && ptsOff + static_cast<size_t>(np) * 16 + 16 + static_cast<size_t>(np) * 8 <= bytes;
                        std::vector<GeoLine> parts;
                        for (uint32_t pI = 0; pI < nparts; ++pI)
                        {
                            const uint32_t a = Le32(r + 44 + static_cast<size_t>(pI) * 4), b = pI + 1 < nparts ? Le32(r + 44 + static_cast<size_t>(pI + 1) * 4) : np;
                            if (a >= b || b > np) continue;
                            GeoLine l; l.reserve(b - a);
                            for (uint32_t i = a; i < b; ++i)
                            {
                                GeoPt g; pt(ptsOff + static_cast<size_t>(i) * 16, g);
                                if (hasZ) { g.z = LeF64(r + ptsOff + static_cast<size_t>(np) * 16 + 16 + static_cast<size_t>(i) * 8); g.hasZ = true; }
                                l.push_back(g);
                            }
                            parts.push_back(std::move(l));
                        }
                        if (t == 3 || t == 13 || t == 23) { for (auto& l : parts) if (l.size() >= 2) f.lines.push_back(std::move(l)); }
                        else
                        {
                            // clockwise rings are outer boundaries, counter-clockwise rings are holes of the outer ring that contains them
                            for (auto& l : parts)
                            {
                                if (l.size() < 4) continue;
                                if (RingArea2(l) <= 0.0 || f.polys.empty()) { GeoPoly pg; pg.rings.push_back(std::move(l)); f.polys.push_back(std::move(pg)); }
                                else
                                {
                                    GeoPoly* owner = &f.polys.back();
                                    for (size_t k = f.polys.size(); k-- > 0;) if (GeoPointInRing(f.polys[k].rings[0], l[0].x, l[0].y)) { owner = &f.polys[k]; break; }
                                    owner->rings.push_back(std::move(l));
                                }
                            }
                        }
                        break;
                    }
                    default: continue;                                                  // null shape, MultiPatch
                }
                if (f.Empty()) continue;
                if (!rangeChecked && crs.kind == CrsDef::Kind::Geographic)
                {
                    rangeChecked = true;
                    const GeoPt& g = !f.points.empty() ? f.points[0] : (!f.lines.empty() ? f.lines[0][0] : f.polys[0].rings[0][0]);
                    if (std::fabs(g.x) > 360.0 || std::fabs(g.y) > 90.0)
                    { c.msgs.push_back(c.name + ": coordinates are not degrees but there is no usable .prj; set SourceOptions::crs (for example \"EPSG:32755\")"); return false; }
                }
                if (haveDbf) { if (!dbf.Row(idx, attrs)) continue; f.attrs = attrs; }
                EmitFeature(c, f, crs, hint);
            }
            return c.features > 0;
        }

        // ---- SQLite reader (just enough for GeoPackage: read-only table b-trees) ---------------------------------------------------------
        struct SqlCell { int type = 0; int64_t i = 0; double r = 0.0; std::string s; };      // 0 null, 1 int, 2 real, 3 text, 4 blob
        struct SqlValue { int type = 0; int64_t i = 0; double r = 0.0; const uint8_t* p = nullptr; size_t len = 0; };

        class SqliteDb
        {
        public:
            struct Table { std::string name, sql; uint32_t root = 0; };
            std::vector<Table> tables;

            bool Open(const uint8_t* d, size_t n)
            {
                if (n < 100 || std::memcmp(d, "SQLite format 3", 15) != 0) return false;
                m_d = d; m_n = n;
                m_page = Be16(d + 16); if (m_page == 1) m_page = 65536;
                m_usable = m_page - d[20];
                m_utf8 = Be32(d + 56) == 1 || Be32(d + 56) == 0;
                if (m_page < 512 || m_usable < 480 || !m_utf8) return false;
                // sqlite_master lives on page 1: type, name, tbl_name, rootpage, sql
                return Walk(1, [&](int64_t, const SqlValue* v, size_t cnt) -> bool
                {
                    if (cnt >= 5 && v[0].type == 3 && std::string(reinterpret_cast<const char*>(v[0].p), v[0].len) == "table")
                    {
                        Table t;
                        t.name.assign(reinterpret_cast<const char*>(v[1].p), v[1].len);
                        t.root = static_cast<uint32_t>(v[3].i);
                        if (v[4].type == 3) t.sql.assign(reinterpret_cast<const char*>(v[4].p), v[4].len);
                        tables.push_back(std::move(t));
                    }
                    return true;
                });
            }
            const Table* Find(const std::string& name) const
            {
                const std::string low = LowerAscii(name);
                for (const Table& t : tables) if (LowerAscii(t.name) == low) return &t;
                return nullptr;
            }
            using RowFn = std::function<bool(int64_t rowid, const SqlValue* vals, size_t count)>;       // return false to stop
            bool Walk(uint32_t root, const RowFn& fn) const { std::vector<uint8_t> scratch; bool go = true; return WalkPage(root, fn, 0, scratch, go); }

            // Column names of a table from its CREATE TABLE text; `rowidCol` = index of the INTEGER PRIMARY KEY column (stored as NULL
            // in the record, its value is the rowid) or -1.
            static void Columns(const std::string& sql, std::vector<std::string>& cols, int& rowidCol)
            {
                cols.clear(); rowidCol = -1;
                size_t i = sql.find('(');
                if (i == std::string::npos) return;
                ++i;
                int depth = 1; char quote = 0; std::string part;
                auto flush = [&]()
                {
                    size_t b = 0;
                    while (b < part.size() && (part[b] == ' ' || part[b] == '\n' || part[b] == '\r' || part[b] == '\t')) ++b;
                    std::string p = part.substr(b);
                    part.clear();
                    if (p.empty()) return;
                    const std::string low = LowerAscii(p);
                    if (low.compare(0, 10, "constraint") == 0 || low.compare(0, 11, "primary key") == 0 || low.compare(0, 6, "unique") == 0 || low.compare(0, 7, "foreign") == 0 || low.compare(0, 5, "check") == 0) return;
                    std::string name;
                    size_t k = 0;
                    if (p[0] == '"' || p[0] == '`' || p[0] == '[' || p[0] == '\'') { const char close = p[0] == '[' ? ']' : p[0]; k = 1; while (k < p.size() && p[k] != close) name += p[k++]; ++k; }
                    else { while (k < p.size() && p[k] != ' ' && p[k] != '\t' && p[k] != '\n') name += p[k++]; }
                    if (low.find("integer") != std::string::npos && low.find("primary key") != std::string::npos) rowidCol = static_cast<int>(cols.size());
                    cols.push_back(name);
                };
                for (; i < sql.size() && depth > 0; ++i)
                {
                    const char ch = sql[i];
                    if (quote) { part += ch; if (ch == quote) quote = 0; continue; }
                    if (ch == '"' || ch == '\'' || ch == '`') { quote = ch; part += ch; continue; }
                    if (ch == '[') { quote = ']'; part += ch; continue; }
                    if (ch == '(') { ++depth; part += ch; continue; }
                    if (ch == ')') { if (--depth == 0) break; part += ch; continue; }
                    if (ch == ',' && depth == 1) { flush(); continue; }
                    part += ch;
                }
                flush();
            }
            // Whole (small) table into memory; blobs are copied too, so use it for metadata tables only.
            bool ReadAll(const std::string& table, std::vector<std::string>& cols, std::vector<std::vector<SqlCell>>& rows) const
            {
                const Table* t = Find(table);
                if (!t) return false;
                int rowidCol;
                Columns(t->sql, cols, rowidCol);
                rows.clear();
                Walk(t->root, [&](int64_t rowid, const SqlValue* v, size_t cnt) -> bool
                {
                    std::vector<SqlCell> row(cnt);
                    for (size_t k = 0; k < cnt; ++k)
                    {
                        row[k].type = v[k].type; row[k].i = v[k].i; row[k].r = v[k].r;
                        if (v[k].type == 3 || v[k].type == 4) row[k].s.assign(reinterpret_cast<const char*>(v[k].p), v[k].len);
                        if (static_cast<int>(k) == rowidCol && v[k].type == 0) { row[k].type = 1; row[k].i = rowid; }
                    }
                    rows.push_back(std::move(row));
                    return true;
                });
                return true;
            }

        private:
            static size_t Varint(const uint8_t* p, const uint8_t* end, uint64_t& v)
            {
                v = 0;
                for (int i = 0; i < 9 && p + i < end; ++i)
                {
                    if (i == 8) { v = (v << 8) | p[i]; return 9; }
                    v = (v << 7) | (p[i] & 0x7F);
                    if (!(p[i] & 0x80)) return static_cast<size_t>(i) + 1;
                }
                return 0;
            }
            const uint8_t* Page(uint32_t no) const
            {
                if (no == 0 || static_cast<uint64_t>(no) * m_page > m_n) return nullptr;
                return m_d + static_cast<size_t>(no - 1) * m_page;
            }
            bool WalkPage(uint32_t no, const RowFn& fn, int depth, std::vector<uint8_t>& scratch, bool& go) const
            {
                const uint8_t* pg = Page(no);
                if (!pg || depth > 24) return false;
                const size_t h = no == 1 ? 100 : 0;
                const uint8_t type = pg[h];
                const size_t cells = Be16(pg + h + 3);
                if (type == 0x05)                                                           // interior table page: children
                {
                    const size_t ptrs = h + 12;
                    for (size_t i = 0; i < cells && go; ++i)
                    {
                        const size_t off = Be16(pg + ptrs + i * 2);
                        if (off + 4 > m_page) return false;
                        if (!WalkPage(Be32(pg + off), fn, depth + 1, scratch, go)) return false;
                    }
                    return !go || WalkPage(Be32(pg + h + 8), fn, depth + 1, scratch, go);
                }
                if (type != 0x0D) return false;                                              // index pages are never visited
                const size_t ptrs = h + 8;
                const uint32_t U = static_cast<uint32_t>(m_usable), X = U - 35, M = ((U - 12) * 32 / 255) - 23;
                std::vector<SqlValue> vals;
                for (size_t i = 0; i < cells && go; ++i)
                {
                    const size_t off = Be16(pg + ptrs + i * 2);
                    if (off >= m_page) return false;
                    const uint8_t* p = pg + off; const uint8_t* end = pg + m_page;
                    uint64_t psize, rowid;
                    size_t a = Varint(p, end, psize); if (!a) return false;
                    size_t b = Varint(p + a, end, rowid); if (!b) return false;
                    p += a + b;
                    const uint8_t* payload = p; size_t plen = static_cast<size_t>(psize);
                    if (psize > X)                                                            // spills onto overflow pages
                    {
                        uint32_t K = M + static_cast<uint32_t>((psize - M) % (U - 4));
                        const uint32_t local = K <= X ? K : M;
                        if (p + local + 4 > end) return false;
                        scratch.assign(p, p + local);
                        uint32_t next = Be32(p + local);
                        size_t remaining = static_cast<size_t>(psize) - local;
                        while (remaining > 0 && next)
                        {
                            const uint8_t* op = Page(next);
                            if (!op) return false;
                            const size_t take = (std::min)(remaining, static_cast<size_t>(U - 4));
                            scratch.insert(scratch.end(), op + 4, op + 4 + take);
                            remaining -= take;
                            next = Be32(op);
                        }
                        payload = scratch.data(); plen = scratch.size();
                    }
                    else if (p + plen > end) return false;
                    // record: header size, serial types, values
                    const uint8_t* rend = payload + plen;
                    uint64_t hs;
                    const size_t hl = Varint(payload, rend, hs);
                    if (!hl || hs > plen) return false;
                    const uint8_t* hp = payload + hl; const uint8_t* hend = payload + hs; const uint8_t* vp = payload + hs;
                    vals.clear();
                    while (hp < hend)
                    {
                        uint64_t st;
                        const size_t sl = Varint(hp, hend, st); if (!sl) return false;
                        hp += sl;
                        SqlValue v;
                        size_t len = 0;
                        if (st == 0) v.type = 0;
                        else if (st >= 1 && st <= 6) { static const size_t kLen[7] = { 0, 1, 2, 3, 4, 6, 8 }; len = kLen[st]; v.type = 1; }
                        else if (st == 7) { len = 8; v.type = 2; }
                        else if (st == 8) { v.type = 1; v.i = 0; }
                        else if (st == 9) { v.type = 1; v.i = 1; }
                        else if (st >= 12) { len = static_cast<size_t>((st - 12) / 2) + (st & 1 ? 0 : 0); len = static_cast<size_t>(st & 1 ? (st - 13) / 2 : (st - 12) / 2); v.type = (st & 1) ? 3 : 4; }
                        else return false;
                        if (vp + len > rend) return false;
                        if (v.type == 1 && len)
                        {
                            int64_t x = (vp[0] & 0x80) ? -1 : 0;
                            for (size_t k = 0; k < len; ++k) x = (x << 8) | vp[k];
                            v.i = x;
                        }
                        else if (v.type == 2) { uint8_t t8[8]; for (int k = 0; k < 8; ++k) t8[k] = vp[7 - k]; std::memcpy(&v.r, t8, 8); }
                        else if (v.type == 3 || v.type == 4) { v.p = vp; v.len = len; }
                        vp += len;
                        vals.push_back(v);
                    }
                    if (!fn(static_cast<int64_t>(rowid), vals.data(), vals.size())) { go = false; return true; }
                }
                return true;
            }
            const uint8_t* m_d = nullptr; size_t m_n = 0; size_t m_page = 0, m_usable = 0; bool m_utf8 = true;
        };

        std::string CellText(const SqlCell& c)
        {
            if (c.type == 1) return std::to_string(c.i);
            if (c.type == 2) { char b[40]; std::snprintf(b, sizeof b, "%.10g", c.r); return b; }
            return c.s;
        }
        int ColIndex(const std::vector<std::string>& cols, const char* name)
        {
            const std::string low = LowerAscii(name);
            for (size_t i = 0; i < cols.size(); ++i) if (LowerAscii(cols[i]) == low) return static_cast<int>(i);
            return -1;
        }
        // CRS of a GeoPackage srs_id: the stored definition when it is usable, else the EPSG code.
        CrsDef GpkgCrs(const SqliteDb& db, int64_t srsId)
        {
            CrsDef crs;
            std::vector<std::string> cols; std::vector<std::vector<SqlCell>> rows;
            if (db.ReadAll("gpkg_spatial_ref_sys", cols, rows))
            {
                const int iId = ColIndex(cols, "srs_id"), iDef = ColIndex(cols, "definition"), iOrg = ColIndex(cols, "organization"), iCode = ColIndex(cols, "organization_coordsys_id");
                for (const auto& r : rows)
                    if (iId >= 0 && static_cast<size_t>(iId) < r.size() && r[static_cast<size_t>(iId)].i == srsId)
                    {
                        if (iOrg >= 0 && iCode >= 0 && LowerAscii(r[static_cast<size_t>(iOrg)].s) == "epsg" && crs.FromEpsg(static_cast<int>(r[static_cast<size_t>(iCode)].i))) return crs;
                        if (iDef >= 0 && crs.Parse(r[static_cast<size_t>(iDef)].s) && crs.IsValid()) return crs;
                    }
            }
            if (srsId == 4326 || crs.FromEpsg(static_cast<int>(srsId))) return crs;
            crs = CrsDef(); crs.kind = CrsDef::Kind::Unknown;
            return crs;
        }

        bool LoadGeoPackage(const uint8_t* d, size_t n, LoadCtx& c)
        {
            SqliteDb db;
            if (!db.Open(d, n)) { c.msgs.push_back(c.name + ": not a readable GeoPackage (SQLite 3, UTF-8)"); return false; }
            std::vector<std::string> cc; std::vector<std::vector<SqlCell>> contents;
            if (!db.ReadAll("gpkg_contents", cc, contents)) { c.msgs.push_back(c.name + ": no gpkg_contents table (not a GeoPackage)"); return false; }
            const int cName = ColIndex(cc, "table_name"), cType = ColIndex(cc, "data_type"), cSrs = ColIndex(cc, "srs_id");
            std::vector<std::string> gc; std::vector<std::vector<SqlCell>> geoCols;
            db.ReadAll("gpkg_geometry_columns", gc, geoCols);
            const int gTable = ColIndex(gc, "table_name"), gCol = ColIndex(gc, "column_name"), gSrs = ColIndex(gc, "srs_id");
            const std::string wanted = LowerAscii(c.opt.layerName);
            int tablesRead = 0;

            for (const auto& row : contents)
            {
                if (cName < 0 || cType < 0) break;
                const std::string table = row[static_cast<size_t>(cName)].s, dtype = LowerAscii(row[static_cast<size_t>(cType)].s);
                if (!wanted.empty() && LowerAscii(table) != wanted) continue;
                const int64_t srs = cSrs >= 0 ? row[static_cast<size_t>(cSrs)].i : 4326;
                const SqliteDb::Table* tb = db.Find(table);
                if (!tb) continue;

                if (dtype == "features")
                {
                    std::string geomCol = "geom"; int64_t gs = srs;
                    for (const auto& g : geoCols) if (gTable >= 0 && LowerAscii(g[static_cast<size_t>(gTable)].s) == LowerAscii(table)) { if (gCol >= 0) geomCol = g[static_cast<size_t>(gCol)].s; if (gSrs >= 0) gs = g[static_cast<size_t>(gSrs)].i; }
                    CrsDef fileCrs = GpkgCrs(db, gs);
                    const CrsDef crs = c.opt.crs.empty() ? fileCrs : ChooseCrs(c, fileCrs, true);
                    if (!crs.IsValid()) { c.msgs.push_back(c.name + ": table " + table + " uses a CRS the importer cannot convert (srs_id " + std::to_string(gs) + "); reproject it to EPSG:4326 in QGIS"); continue; }
                    std::vector<std::string> cols; int rowidCol;
                    SqliteDb::Columns(tb->sql, cols, rowidCol);
                    const int gi = ColIndex(cols, geomCol.c_str());
                    if (gi < 0) { c.msgs.push_back(c.name + ": table " + table + " has no geometry column"); continue; }
                    const std::string hint = HintOf(c, table);
                    int before = c.features;
                    db.Walk(tb->root, [&](int64_t rowid, const SqlValue* v, size_t cnt) -> bool
                    {
                        if (static_cast<size_t>(gi) >= cnt || v[gi].type != 4) return true;
                        GeoFeature f; int hdrSrs = 0;
                        if (!ParseGpkgGeometry(v[gi].p, v[gi].len, f, hdrSrs) || f.Empty()) return true;
                        for (size_t k = 0; k < cnt && k < cols.size(); ++k)
                        {
                            if (static_cast<int>(k) == gi || v[k].type == 4) continue;
                            std::string s;
                            if (v[k].type == 1) s = std::to_string(static_cast<int>(k) == rowidCol && v[k].i == 0 ? rowid : v[k].i);
                            else if (v[k].type == 0) { if (static_cast<int>(k) == rowidCol) s = std::to_string(rowid); else continue; }
                            else if (v[k].type == 2) { char b[40]; std::snprintf(b, sizeof b, "%.10g", v[k].r); s = b; }
                            else s.assign(reinterpret_cast<const char*>(v[k].p), v[k].len);
                            f.attrs.emplace_back(cols[k], std::move(s));
                        }
                        EmitFeature(c, f, crs, hint);
                        return true;
                    });
                    ++tablesRead;
                    if (c.features == before) c.msgs.push_back(c.name + ": table " + table + " produced no usable features");
                }
                else if (dtype == "tiles")
                {
                    // Map tiles (imagery): the best zoom level that still fits a sane image becomes one GeoRaster.
                    std::vector<std::string> mc, tc; std::vector<std::vector<SqlCell>> sets, mats;
                    db.ReadAll("gpkg_tile_matrix_set", mc, sets); db.ReadAll("gpkg_tile_matrix", tc, mats);
                    const int sT = ColIndex(mc, "table_name"), sX0 = ColIndex(mc, "min_x"), sY1 = ColIndex(mc, "max_y"), sSrs = ColIndex(mc, "srs_id");
                    const int tT = ColIndex(tc, "table_name"), tZ = ColIndex(tc, "zoom_level"), tTw = ColIndex(tc, "tile_width"), tTh = ColIndex(tc, "tile_height"),
                              tPx = ColIndex(tc, "pixel_x_size"), tPy = ColIndex(tc, "pixel_y_size");
                    if (sT < 0 || tT < 0) continue;
                    double minX = 0, maxY = 0; int64_t tileSrs = srs;
                    for (const auto& s : sets) if (LowerAscii(s[static_cast<size_t>(sT)].s) == LowerAscii(table)) { minX = s[static_cast<size_t>(sX0)].type == 2 ? s[static_cast<size_t>(sX0)].r : static_cast<double>(s[static_cast<size_t>(sX0)].i); maxY = s[static_cast<size_t>(sY1)].type == 2 ? s[static_cast<size_t>(sY1)].r : static_cast<double>(s[static_cast<size_t>(sY1)].i); if (sSrs >= 0) tileSrs = s[static_cast<size_t>(sSrs)].i; }
                    struct Zoom { int z; int tw, th; double px, py; int64_t n = 0, c0 = 1 << 30, c1 = -1, r0 = 1 << 30, r1 = -1; };
                    std::vector<Zoom> zooms;
                    for (const auto& m : mats)
                        if (LowerAscii(m[static_cast<size_t>(tT)].s) == LowerAscii(table))
                        {
                            Zoom z; z.z = static_cast<int>(m[static_cast<size_t>(tZ)].i); z.tw = static_cast<int>(m[static_cast<size_t>(tTw)].i); z.th = static_cast<int>(m[static_cast<size_t>(tTh)].i);
                            z.px = m[static_cast<size_t>(tPx)].type == 2 ? m[static_cast<size_t>(tPx)].r : static_cast<double>(m[static_cast<size_t>(tPx)].i);
                            z.py = m[static_cast<size_t>(tPy)].type == 2 ? m[static_cast<size_t>(tPy)].r : static_cast<double>(m[static_cast<size_t>(tPy)].i);
                            zooms.push_back(z);
                        }
                    std::vector<std::string> cols; int rowidCol;
                    SqliteDb::Columns(tb->sql, cols, rowidCol);
                    const int iz = ColIndex(cols, "zoom_level"), icol = ColIndex(cols, "tile_column"), irow = ColIndex(cols, "tile_row"), idat = ColIndex(cols, "tile_data");
                    if (zooms.empty() || iz < 0 || icol < 0 || irow < 0 || idat < 0) continue;
                    db.Walk(tb->root, [&](int64_t, const SqlValue* v, size_t cnt) -> bool            // pass 1: which tiles exist
                    {
                        if (static_cast<size_t>((std::max)((std::max)(iz, icol), (std::max)(irow, idat))) >= cnt) return true;
                        for (Zoom& z : zooms) if (z.z == v[iz].i) { ++z.n; z.c0 = (std::min)(z.c0, v[icol].i); z.c1 = (std::max)(z.c1, v[icol].i); z.r0 = (std::min)(z.r0, v[irow].i); z.r1 = (std::max)(z.r1, v[irow].i); }
                        return true;
                    });
                    const Zoom* best = nullptr;
                    for (const Zoom& z : zooms)
                    {
                        if (z.n == 0) continue;
                        const int64_t px = (z.c1 - z.c0 + 1) * z.tw * (z.r1 - z.r0 + 1) * z.th;
                        if (px <= 24ll * 1024 * 1024 && (!best || z.z > best->z)) best = &z;
                    }
                    if (!best) { c.msgs.push_back(c.name + ": tile table " + table + " has no zoom level small enough to import"); continue; }
                    GeoRaster ras;
                    ras.name = table;
                    ras.width = static_cast<int>((best->c1 - best->c0 + 1) * best->tw); ras.height = static_cast<int>((best->r1 - best->r0 + 1) * best->th);
                    ras.rgba.assign(static_cast<size_t>(ras.width) * ras.height * 4, 0);                 // transparent where a tile is missing
                    const Zoom zb = *best;
                    std::vector<uint8_t> tile; int tw, th;
                    db.Walk(tb->root, [&](int64_t, const SqlValue* v, size_t cnt) -> bool            // pass 2: decode into the mosaic
                    {
                        if (static_cast<size_t>((std::max)((std::max)(iz, icol), (std::max)(irow, idat))) >= cnt || v[iz].i != zb.z || v[idat].type != 4) return true;
                        if (!DecodeImageData(v[idat].p, v[idat].len, c.decoder, tw, th, tile) || tw <= 0 || th <= 0) return true;
                        const int ox = static_cast<int>((v[icol].i - zb.c0) * zb.tw), oy = static_cast<int>((v[irow].i - zb.r0) * zb.th);
                        for (int y = 0; y < (std::min)(th, zb.th); ++y)
                            std::memcpy(&ras.rgba[(static_cast<size_t>(oy + y) * ras.width + ox) * 4], &tile[static_cast<size_t>(y) * tw * 4], static_cast<size_t>((std::min)(tw, zb.tw)) * 4);
                        return true;
                    });
                    ras.geo[0] = zb.px; ras.geo[2] = minX + static_cast<double>(zb.c0) * zb.tw * zb.px;
                    ras.geo[4] = -zb.py; ras.geo[5] = maxY - static_cast<double>(zb.r0) * zb.th * zb.py;
                    ras.crs = GpkgCrs(db, tileSrs);
                    if (!ras.crs.IsValid() || !ras.Prepare()) { c.msgs.push_back(c.name + ": tile table " + table + " uses an unsupported CRS"); continue; }
                    c.rasters.push_back(std::move(ras));
                    ++c.features; ++tablesRead;
                }
                else if (dtype != "attributes") c.msgs.push_back(c.name + ": table " + table + " (" + dtype + ") is not imported");
            }
            if (!tablesRead) c.msgs.push_back(c.name + ": the GeoPackage holds no importable feature or tile table");
            return c.features > 0;
        }
    }

    namespace
    {
        // ---- raster loaders (QGIS: GeoTIFF, image + world file, ESRI ASCII grid, SRTM .hgt) -------------------------------------------------
        std::string FileName(const std::string& path) { const size_t s = path.find_last_of("/\\"); return s == std::string::npos ? path : path.substr(s + 1); }

        // CRS of a world-file image / ASCII grid: option, then .prj, then GDAL's .aux.xml (QGIS writes it next to exported images), then
        // "the numbers look like degrees".
        bool RasterCrs(LoadCtx& c, const double geo[6], int w, int h, CrsDef& out)
        {
            if (!c.opt.crs.empty()) return out.Parse(c.opt.crs) && out.IsValid();
            std::vector<uint8_t> b;
            const std::string base = BaseName(c.name), file = FileName(c.name);
            if (c.resolve && c.resolve(base + ".prj", b) && out.Parse(std::string(b.begin(), b.end())) && out.IsValid()) return true;
            if (c.resolve && c.resolve(file + ".aux.xml", b))
            {
                const std::string x(b.begin(), b.end());
                const size_t s = x.find("<SRS");
                if (s != std::string::npos)
                {
                    const size_t gt = x.find('>', s), e = x.find("</SRS>", s);
                    if (gt != std::string::npos && e != std::string::npos && e > gt)
                    {
                        std::string w2 = x.substr(gt + 1, e - gt - 1);
                        for (size_t p; (p = w2.find("&quot;")) != std::string::npos;) w2.replace(p, 6, "\"");
                        for (size_t p; (p = w2.find("&amp;")) != std::string::npos;) w2.replace(p, 5, "&");
                        if (out.Parse(w2) && out.IsValid()) return true;
                    }
                }
            }
            const double x1 = geo[0] * w + geo[2], y1 = geo[4] * h + geo[5];
            if (std::fabs(geo[2]) <= 180.0 && std::fabs(geo[5]) <= 90.0 && std::fabs(x1) <= 180.0 && std::fabs(y1) <= 90.0) { out = CrsDef(); return true; }
            return false;
        }
        bool ReadWorldFile(LoadCtx& c, const char* const* exts, double geo[6])
        {
            std::vector<uint8_t> b;
            const std::string base = BaseName(c.name);
            for (; *exts; ++exts)
            {
                if (!c.resolve || !c.resolve(base + *exts, b)) continue;
                const std::string t(b.begin(), b.end());
                double v[6]; int k = 0; size_t i = 0;
                while (i < t.size() && k < 6)
                {
                    size_t used = 0; bool ok = false;
                    const double x = ParseNumber(std::string_view(t).substr(i), used, ok);
                    if (!ok) { ++i; continue; }
                    v[k++] = x; i += used;
                }
                if (k < 6) continue;
                // A, D, B, E, C, F: centre of the first pixel -> pixel-edge convention
                geo[0] = v[0]; geo[1] = v[2]; geo[2] = v[4] - 0.5 * v[0] - 0.5 * v[2];
                geo[3] = v[1]; geo[4] = v[3]; geo[5] = v[5] - 0.5 * v[1] - 0.5 * v[3];
                return true;
            }
            return false;
        }
        void FinishRaster(LoadCtx& c, GeoRaster&& r)
        {
            if (!r.Prepare()) { c.msgs.push_back(c.name + ": degenerate georeferencing"); return; }
            c.rasters.push_back(std::move(r));
            ++c.features;
        }

        bool LoadRasterImage(const uint8_t* d, size_t n, LoadCtx& c, FileFormat fmt)
        {
            GeoRaster r;
            r.name = BaseName(c.name);
            bool haveGeo = false, haveCrs = false;
            if (fmt == FileFormat::TiffImage)
            {
                TiffImage t;
                if (!DecodeTiff(d, n, t, true))
                {
                    int w, h; std::vector<uint8_t> px;
                    if (!(c.decoder && c.decoder(d, n, w, h, px))) { c.msgs.push_back(c.name + ": TIFF variant not supported (BigTIFF, planar, JPEG-compressed ...); export it from QGIS as an LZW / deflate GeoTIFF or install an ImageDecoder"); return false; }
                    t.width = w; t.height = h; t.rgba = std::move(px);
                }
                r.width = t.width; r.height = t.height; r.rgba = std::move(t.rgba); r.elevation = std::move(t.elevation);
                r.hasNoData = t.hasNoData; r.noData = t.noData;
                if (t.hasGeo) { std::memcpy(r.geo, t.geo, sizeof r.geo); haveGeo = true; }
                if (t.hasCrs) { r.crs = t.crs; haveCrs = true; }
                if (!haveGeo)
                {
                    static const char* const kTfw[] = { ".tfw", ".tifw", ".tiffw", ".wld", nullptr };
                    haveGeo = ReadWorldFile(c, kTfw, r.geo);
                }
            }
            else
            {
                int w = 0, h = 0;
                if (!DecodeImageData(d, n, c.decoder, w, h, r.rgba)) { c.msgs.push_back(c.name + ": image could not be decoded (progressive / interlaced files need an ImageDecoder, see SetImageDecoder)"); return false; }
                r.width = w; r.height = h;
                static const char* const kPng[] = { ".pgw", ".pngw", ".wld", nullptr };
                static const char* const kJpg[] = { ".jgw", ".jpgw", ".jpegw", ".wld", nullptr };
                haveGeo = ReadWorldFile(c, fmt == FileFormat::PngImage ? kPng : kJpg, r.geo);
            }
            if (!haveGeo) { c.msgs.push_back(c.name + ": no georeferencing (GeoTIFF tags or a world file .pgw / .jgw / .tfw / .wld next to the image); the image was skipped"); return false; }
            if (!c.opt.crs.empty()) { haveCrs = r.crs.Parse(c.opt.crs) && r.crs.IsValid(); }
            if (!haveCrs) haveCrs = RasterCrs(c, r.geo, r.width, r.height, r.crs);
            if (!haveCrs || !r.crs.IsValid())
            { c.msgs.push_back(c.name + ": raster CRS unknown or unsupported (add a .prj, or set SourceOptions::crs, for example \"EPSG:32755\")"); return false; }
            FinishRaster(c, std::move(r));
            return c.features > 0;
        }

        bool LoadAsciiGrid(const uint8_t* d, size_t n, LoadCtx& c)
        {
            const char* p = reinterpret_cast<const char*>(d); const char* e = p + n;
            int cols = 0, rows = 0; double xll = 0, yll = 0, cell = 0, dx = 0, dy = 0, nodata = -9999.0; bool corner = true, haveNodata = false;
            auto line = [&](std::string& key, double& v) -> bool
            {
                while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
                const char* q = p;
                while (q < e && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '_')) ++q;
                if (q == p) return false;
                key = LowerAscii(std::string_view(p, static_cast<size_t>(q - p)));
                p = q;
                size_t used = 0; bool ok = false;
                v = ParseNumber(std::string_view(p, static_cast<size_t>(e - p)), used, ok);
                if (!ok) return false;
                p += used;
                return true;
            };
            std::string key; double v;
            for (int i = 0; i < 12; ++i)
            {
                const char* save = p;
                if (!line(key, v)) { p = save; break; }
                if (key == "ncols") cols = static_cast<int>(v); else if (key == "nrows") rows = static_cast<int>(v);
                else if (key == "xllcorner") { xll = v; corner = true; } else if (key == "yllcorner") yll = v;
                else if (key == "xllcenter") { xll = v; corner = false; } else if (key == "yllcenter") yll = v;
                else if (key == "cellsize") cell = v; else if (key == "dx") dx = v; else if (key == "dy") dy = v;
                else if (key == "nodata_value") { nodata = v; haveNodata = true; }
                else { p = save; break; }
            }
            if (cell <= 0.0) { cell = dx > 0.0 ? dx : 0.0; }
            if (cols <= 0 || rows <= 0 || cell <= 0.0 || static_cast<int64_t>(cols) * rows > 120ll * 1000 * 1000) { c.msgs.push_back(c.name + ": bad ESRI ASCII grid header"); return false; }
            GeoRaster r; r.name = BaseName(c.name); r.width = cols; r.height = rows;
            r.elevation.assign(static_cast<size_t>(cols) * rows, 0.0f);
            r.hasNoData = haveNodata; r.noData = static_cast<float>(nodata);
            for (size_t i = 0; i < r.elevation.size(); ++i)
            {
                size_t used = 0; bool ok = false;
                const double x = ParseNumber(std::string_view(p, static_cast<size_t>(e - p)), used, ok);
                if (!ok) { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; if (p >= e) break; ++p; --i; continue; }
                p += used;
                r.elevation[i] = static_cast<float>(x);
            }
            const double cy = dy > 0.0 ? dy : cell;
            r.geo[0] = cell; r.geo[2] = corner ? xll : xll - 0.5 * cell;
            r.geo[4] = -cy;  r.geo[5] = (corner ? yll : yll - 0.5 * cy) + cy * rows;
            double geo6[6]; std::memcpy(geo6, r.geo, sizeof geo6);
            if (!RasterCrs(c, geo6, cols, rows, r.crs)) { c.msgs.push_back(c.name + ": grid CRS unknown (add a .prj or set SourceOptions::crs)"); return false; }
            FinishRaster(c, std::move(r));
            return true;
        }

        bool LoadSrtmHgt(const uint8_t* d, size_t n, LoadCtx& c)
        {
            const int side = static_cast<int>(std::lround(std::sqrt(static_cast<double>(n / 2))));
            if (side < 2 || static_cast<size_t>(side) * side * 2 != n) { c.msgs.push_back(c.name + ": .hgt size is not a square of 16-bit samples"); return false; }
            // file name N35E138.hgt = south-west corner
            const std::string nm = LowerAscii(BaseName(c.name));
            if (nm.size() < 7 || (nm[0] != 'n' && nm[0] != 's')) { c.msgs.push_back(c.name + ": .hgt tiles must keep their original name (N35E138.hgt)"); return false; }
            const double lat = (nm[0] == 's' ? -1.0 : 1.0) * ParseDouble(nm.substr(1, 2)), lon = (nm[3] == 'w' ? -1.0 : 1.0) * ParseDouble(nm.substr(4, 3));
            GeoRaster r; r.name = BaseName(c.name); r.width = r.height = side;
            r.elevation.resize(static_cast<size_t>(side) * side);
            for (size_t i = 0; i < r.elevation.size(); ++i) r.elevation[i] = static_cast<float>(static_cast<int16_t>(Be16(d + i * 2)));
            r.hasNoData = true; r.noData = -32768.0f;
            const double px = 1.0 / (side - 1);                                              // samples sit ON the grid lines: the first / last are half a pixel outside
            r.geo[0] = px; r.geo[2] = lon - 0.5 * px; r.geo[4] = -px; r.geo[5] = lat + 1.0 + 0.5 * px;
            r.crs = CrsDef();
            FinishRaster(c, std::move(r));
            return true;
        }
    }

    // ================================================================================================================================
    //  14. PROJECTS, SESSIONS AND THE ADD* ORCHESTRATION
    // ================================================================================================================================
    namespace
    {
        // ---- magic bytes / text sniffing -------------------------------------------------------------------------------------------------
        FileFormat ByExtension(const std::string& ext, const std::string& name)
        {
            if (ext == ".osm" || ext == ".xml" || ext == ".osc") return FileFormat::Xml;
            if (ext == ".pbf") return FileFormat::Pbf;
            if (ext == ".gz") return FileFormat::Gzip;
            if (ext == ".bz2") return FileFormat::Bzip2;
            if (ext == ".zip" || ext == ".kmz" || ext == ".joz" || ext == ".qgz") return FileFormat::Zip;
            if (ext == ".geojson") return FileFormat::GeoJson;
            if (ext == ".json") return FileFormat::OsmJson;
            if (ext == ".geojsonl" || ext == ".geojsons" || ext == ".jsonl" || ext == ".ndjson") return FileFormat::GeoJsonSeq;
            if (ext == ".gpx") return FileFormat::Gpx;
            if (ext == ".kml") return FileFormat::Kml;
            if (ext == ".shp") return FileFormat::Shapefile;
            if (ext == ".gpkg") return FileFormat::GeoPackage;
            if (ext == ".csv" || ext == ".tsv" || ext == ".txt") return FileFormat::Csv;
            if (ext == ".wkt") return FileFormat::Wkt;
            if (ext == ".nmea" || ext == ".nme" || ext == ".nma" || ext == ".log" || ext == ".gps") return FileFormat::Nmea;
            if (ext == ".wpt") return FileFormat::OziWpt;
            if (ext == ".pos") return FileFormat::RtkLibPos;
            if (ext == ".png") return FileFormat::PngImage;
            if (ext == ".jpg" || ext == ".jpeg") return FileFormat::JpegImage;
            if (ext == ".tif" || ext == ".tiff" || ext == ".gtif") return FileFormat::TiffImage;
            if (ext == ".asc") return FileFormat::AsciiGrid;
            if (ext == ".hgt") return FileFormat::SrtmHgt;
            if (ext == ".jos") return FileFormat::JosmSession;
            if (ext == ".qgs") return FileFormat::QgisProject;
            (void)name;
            return FileFormat::Unknown;
        }
    }

    FileFormat OSMImporter::DetectFormat(const uint8_t* d, size_t n, const std::string& nameHint)
    {
        const std::string name = LowerAscii(nameHint);
        // a double extension such as .osm.bz2 is judged by its content once unwrapped; here only the outermost container matters
        const std::string ext = Extension(name);
        if (n >= 4)
        {
            if (d[0] == 0x1F && d[1] == 0x8B) return FileFormat::Gzip;
            if (d[0] == 'B' && d[1] == 'Z' && d[2] == 'h') return FileFormat::Bzip2;
            if (d[0] == 'P' && d[1] == 'K' && (d[2] == 3 || d[2] == 5) && (d[3] == 4 || d[3] == 6)) return FileFormat::Zip;
            if (d[0] == 0x89 && d[1] == 'P' && d[2] == 'N') return FileFormat::PngImage;
            if (d[0] == 0xFF && d[1] == 0xD8) return FileFormat::JpegImage;
            if ((d[0] == 'I' && d[1] == 'I' && (d[2] == 42 || d[2] == 43)) || (d[0] == 'M' && d[1] == 'M' && d[2] == 0)) return FileFormat::TiffImage;
            if (n >= 16 && std::memcmp(d, "SQLite format 3", 15) == 0) return FileFormat::GeoPackage;
            if (d[0] == 0x00 && d[1] == 0x00 && d[2] == 0x27 && d[3] == 0x0A) return FileFormat::Shapefile;
        }
        const FileFormat osm = DetectFormat(d, n);                                          // PBF / XML with <osm>
        if (osm == FileFormat::Pbf) return osm;
        // text formats: skip BOM / blanks, then look at the beginning
        size_t i = (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) ? 3 : 0;
        while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) ++i;
        const std::string head = LowerAscii(std::string_view(reinterpret_cast<const char*>(d + i), (std::min)(n - i, static_cast<size_t>(8192))));
        if (head.empty()) return ByExtension(ext, name);
        auto has = [&](const char* w) { return head.find(w) != std::string::npos; };
        if (head[0] == '<')
        {
            if (has("<osmchange") || has("<osm")) return FileFormat::Xml;
            if (has("<gpx")) return FileFormat::Gpx;
            if (has("<kml") || has("<placemark") || has("<groundoverlay")) return FileFormat::Kml;
            if (has("<josm-session")) return FileFormat::JosmSession;
            if (has("<qgis")) return FileFormat::QgisProject;
            return ByExtension(ext, name);
        }
        if (head[0] == '{' || head[0] == '[' || head[0] == 0x1E)
        {
            const bool seqExt = ext == ".geojsonl" || ext == ".geojsons" || ext == ".jsonl" || ext == ".ndjson";
            if (seqExt) return FileFormat::GeoJsonSeq;
            if (has("\"featurecollection\"") || (has("\"type\"") && has("\"feature\"") && has("\"geometry\""))) return FileFormat::GeoJson;
            if (has("\"elements\"") || has("\"version\"")) return FileFormat::OsmJson;
            const size_t nl = head.find('\n');
            if (nl != std::string::npos && nl + 1 < head.size() && head.find('{', nl) != std::string::npos && has("\"geometry\"")) return FileFormat::GeoJsonSeq;
            return ByExtension(ext, name) == FileFormat::OsmJson ? FileFormat::OsmJson : FileFormat::GeoJson;
        }
        if (head.compare(0, 11, "oziexplorer") == 0 && has("waypoint")) return FileFormat::OziWpt;
        if (head[0] == '$' && head.size() > 3 && (head[1] == 'g' || head[1] == 'p')) return FileFormat::Nmea;
        if (head.compare(0, 5, "ncols") == 0) return FileFormat::AsciiGrid;
        if (head[0] == '%' && (ext == ".pos" || has("rtklib") || has("gpst") || has("utc"))) return FileFormat::RtkLibPos;
        if (ext == ".hgt") return FileFormat::SrtmHgt;
        static const char* const kWkt[] = { "point", "linestring", "polygon", "multipoint", "multilinestring", "multipolygon", "geometrycollection" };
        for (const char* w : kWkt) if (head.compare(0, std::strlen(w), w) == 0) return FileFormat::Wkt;
        const FileFormat byExt = ByExtension(ext, name);
        if (byExt == FileFormat::Nmea && head.find("\n$g") != std::string::npos) return FileFormat::Nmea;
        return byExt;
    }

    const char* OSMImporter::SupportedFormats()
    {
        return
            "JOSM (build 19700) exports and sessions:\n"
            "  .osm .xml .osc (OsmChange) .osm.pbf .osm.gz .osm.bz2 .osm.zip   OpenStreetMap data (.osm.xz is not supported)\n"
            "  .json  OSM JSON / Overpass         .geojson  GeoJSON            .gpx  GPS traces / waypoints\n"
            "  .nmea .nme .log  NMEA logs         .wpt  OziExplorer waypoints  .pos  RTKLIB solutions\n"
            "  .jos / .joz  sessions (every OSM, GPX and GeoJSON layer file inside)\n"
            "QGIS 4.4 / GDAL 3.13 exports and projects:\n"
            "  .shp (+ .dbf .prj .cpg, also inside a .zip)   .gpkg (vector and tile tables)   .geojson .geojsonl   .gpx   .kml .kmz\n"
            "  .csv .tsv .txt (lon / lat or WKT column)   .wkt   .tif .tiff (GeoTIFF imagery and elevation)   .png .jpg + world file\n"
            "  .asc (ESRI ASCII grid)   .hgt (SRTM)   .qgs / .qgz projects (every file layer)\n"
            "CRS: geographic, Web Mercator, UTM / MGA / NZTM and any Transverse Mercator.  Unsupported: progressive JPEG, Adam7 PNG,\n"
            "BigTIFF, online (WMS / XYZ) layers, database layers, Lambert / Albers projections (reproject to EPSG:4326 in QGIS first).";
    }

    void OSMImporter::Clear()
    {
        m_data.Clear();
        m_rasters.clear();
        m_tracks.clear();
        m_messages.clear();
        m_sources = 0;
        m_error.clear();
    }

    // Copies `src` into m_data: strings are re-interned, negative (JOSM "new object") ids are spaced per source, and an element that
    // already exists (same id) is replaced by the newer one.
    void OSMImporter::MergeData(OSMDataSet& src)
    {
        const int64_t shift = static_cast<int64_t>(m_sources) * 1000000000000ll;           // keeps negative ids of different files apart
        auto mapId = [&](int64_t id) { return id < 0 ? id - shift : id; };
        std::vector<uint32_t> smap(src.StringCount());
        for (uint32_t i = 0; i < smap.size(); ++i) smap[i] = m_data.Intern(src.Str(i));

        // drop what the new source replaces (orphaned tag / ref pool entries stay: tiny)
        auto dropReplaced = [](auto& vec, const auto& incoming, auto idOf)
        {
            if (vec.empty() || incoming.empty()) return;
            std::unordered_set<int64_t> ids;
            ids.reserve(incoming.size());
            for (const auto& e : incoming) ids.insert(idOf(e));
            vec.erase(std::remove_if(vec.begin(), vec.end(), [&](const auto& e) { return ids.count(idOf(e)) != 0; }), vec.end());
        };
        auto nodeId = [&](const Node& n) { return mapId(n.id); };
        auto wayId  = [&](const Way& w) { return mapId(w.id); };
        auto relId  = [&](const Relation& r) { return mapId(r.id); };
        {
            // ids in the existing data are already final: compare them unmapped against the mapped incoming ids
            std::unordered_set<int64_t> nIds, wIds, rIds;
            for (const Node& n : src.nodes) nIds.insert(nodeId(n));
            for (const Way& w : src.ways) wIds.insert(wayId(w));
            for (const Relation& r : src.relations) rIds.insert(relId(r));
            if (!nIds.empty() && !m_data.nodes.empty()) m_data.nodes.erase(std::remove_if(m_data.nodes.begin(), m_data.nodes.end(), [&](const Node& n) { return nIds.count(n.id) != 0; }), m_data.nodes.end());
            if (!wIds.empty() && !m_data.ways.empty()) m_data.ways.erase(std::remove_if(m_data.ways.begin(), m_data.ways.end(), [&](const Way& w) { return wIds.count(w.id) != 0; }), m_data.ways.end());
            if (!rIds.empty() && !m_data.relations.empty()) m_data.relations.erase(std::remove_if(m_data.relations.begin(), m_data.relations.end(), [&](const Relation& r) { return rIds.count(r.id) != 0; }), m_data.relations.end());
        }
        (void)dropReplaced;
        auto copyTags = [&](uint32_t first, uint32_t count) -> uint32_t
        {
            const uint32_t at = static_cast<uint32_t>(m_data.tags.size());
            for (uint32_t i = 0; i < count; ++i) m_data.tags.push_back({ smap[src.tags[first + i].key], smap[src.tags[first + i].value] });
            return at;
        };
        m_data.nodes.reserve(m_data.nodes.size() + src.nodes.size());
        for (const Node& n : src.nodes) { Node o = n; o.id = mapId(n.id); o.tagFirst = copyTags(n.tagFirst, n.tagCount); m_data.nodes.push_back(o); }
        for (const Way& w : src.ways)
        {
            Way o = w; o.id = mapId(w.id); o.tagFirst = copyTags(w.tagFirst, w.tagCount);
            o.refFirst = static_cast<uint32_t>(m_data.wayRefs.size());
            for (uint32_t i = 0; i < w.refCount; ++i) m_data.wayRefs.push_back(mapId(src.wayRefs[w.refFirst + i]));
            m_data.ways.push_back(o);
        }
        for (const Relation& r : src.relations)
        {
            Relation o = r; o.id = mapId(r.id); o.tagFirst = copyTags(r.tagFirst, r.tagCount);
            o.memberFirst = static_cast<uint32_t>(m_data.members.size());
            for (uint32_t i = 0; i < r.memberCount; ++i) { Member m = src.members[r.memberFirst + i]; m.ref = mapId(m.ref); m.role = smap[m.role]; m_data.members.push_back(m); }
            m_data.relations.push_back(o);
        }
        if (src.bounds.valid)
        {
            m_data.bounds.Expand(src.bounds.minLat, src.bounds.minLon);
            m_data.bounds.Expand(src.bounds.maxLat, src.bounds.maxLon);
        }
        else for (const Node& n : src.nodes) m_data.bounds.Expand(n.lat, n.lon);
        m_data.FinalizeIndex();
    }

    bool OSMImporter::AddFile(const std::string& path, const SourceOptions& options)
    {
        std::vector<uint8_t> buf;
        if (!ReadWholeFile(path, buf) || buf.empty()) { m_error = "cannot read " + path; m_messages.push_back(m_error); return false; }
        return AddFromMemory(buf.data(), buf.size(), path, options);
    }

    bool OSMImporter::AddFromMemory(const uint8_t* data, size_t size, const std::string& nameHint, const SourceOptions& options)
    {
        m_error.clear();
        if (!data || !size) return Fail("no data");
        return AddDecoded(data, size, nameHint, options, 0);
    }

    bool OSMImporter::LoadFile(const std::string& path)
    {
        Clear();
        return AddFile(path);
    }
    bool OSMImporter::LoadFromMemory(const uint8_t* data, size_t size)
    {
        Clear();
        return AddFromMemory(data, size, std::string());
    }

    // Recursive: containers (gz / bz2 / zip / projects) call back into this with their members.  depth stops zip bombs and cyclic projects.
    bool OSMImporter::AddDecoded(const uint8_t* data, size_t size, const std::string& name, const SourceOptions& opt, int depth)
    {
        if (depth > 4) { Note(name + ": containers nested too deeply"); return false; }
        const FileFormat fmt = DetectFormat(data, size, name);
        const std::string ext = Extension(name);
        auto stripped = [&](const char* suffix) -> std::string                            // "a.osm.bz2" -> "a.osm"
        {
            std::string n = name;
            if (EndsWithNoCase(n, suffix)) n.resize(n.size() - std::strlen(suffix));
            return n;
        };
        switch (fmt)
        {
            case FileFormat::Gzip:
            {
                std::vector<uint8_t> plain; std::string err;
                if (!Gunzip(data, size, plain, &err)) { Note(name + ": " + err); return Fail(err); }
                return AddDecoded(plain.data(), plain.size(), stripped(".gz"), opt, depth + 1);
            }
            case FileFormat::Bzip2:
            {
                std::vector<uint8_t> plain; std::string err;
                if (!Bunzip2(data, size, plain, &err)) { Note(name + ": " + err); return Fail(err); }
                return AddDecoded(plain.data(), plain.size(), stripped(".bz2"), opt, depth + 1);
            }
            case FileFormat::Zip:
            {
                std::vector<ZipEntry> list;
                if (!ZipList(data, size, list)) { Note(name + ": not a readable zip archive"); return Fail("not a readable zip archive"); }
                // .qgz = project + data, .joz = session + layer files, .kmz = doc.kml + images: those need the whole archive as context
                for (const ZipEntry& e : list)
                {
                    const std::string le = Extension(e.name);
                    if (le == ".qgs" || le == ".jos")
                    {
                        std::vector<uint8_t> proj;
                        if (!ZipRead(data, size, e, proj)) continue;
                        return AddProject(proj.data(), proj.size(), name, DirOf(name), le == ".qgs" ? FileFormat::QgisProject : FileFormat::JosmSession, opt, depth, data, size, &list);
                    }
                }
                // plain archive: load every supported member (shapefiles find their .dbf / .prj inside the same archive)
                int loaded = 0;
                for (const ZipEntry& e : list)
                {
                    if (!e.size && !e.compSize) continue;
                    const std::string le = Extension(e.name);
                    if (le == ".dbf" || le == ".prj" || le == ".cpg" || le == ".shx" || le == ".qix" || le == ".sbn" || le == ".sbx" || EndsWithNoCase(e.name, ".aux.xml") || le == ".qpj" || le == ".qmd" || le == ".qml") continue;
                    if (e.name.size() && (e.name.back() == '/' || e.name.back() == '\\')) continue;
                    // KMZ: only the main document (images are fetched by the overlay)
                    if (EndsWithNoCase(name, ".kmz") && le != ".kml") continue;
                    if (le == ".png" || le == ".jpg" || le == ".jpeg" || le == ".tif" || le == ".tiff") { if (!EndsWithNoCase(name, ".zip")) continue; }
                    std::vector<uint8_t> member;
                    if (!ZipRead(data, size, e, member)) { Note(name + ": cannot read " + e.name); continue; }
                    const std::string memberName = e.name;
                    // sibling lookup inside the archive (same folder, case-insensitive)
                    const std::string folder = DirOf(e.name);
                    SourceOptions o = opt;
                    if (AddMember(member.data(), member.size(), memberName, o, depth + 1, [&](const std::string& rel, std::vector<uint8_t>& out) -> bool
                    {
                        const ZipEntry* z = ZipFind(list, folder + rel);
                        return z && ZipRead(data, size, *z, out);
                    })) ++loaded;
                }
                if (!loaded) { Note(name + ": the archive holds nothing importable"); return Fail("the archive holds nothing importable"); }
                return true;
            }
            case FileFormat::JosmSession: case FileFormat::QgisProject:
                return AddProject(data, size, name, DirOf(name), fmt, opt, depth, nullptr, 0, nullptr);
            default: break;
        }
        (void)ext;
        return AddMember(data, size, name, opt, depth, [&](const std::string& rel, std::vector<uint8_t>& out) -> bool
        {
            // sidecar next to a file on disk: same folder, name as given, then lower / upper case of the extension
            const std::string dir = DirOf(name);
            if (ReadWholeFile(dir + rel, out)) return true;
            const std::string ex = Extension(rel);
            if (ex.empty()) return false;
            const std::string stem = rel.substr(0, rel.size() - ex.size());
            std::string up = ex; for (char& ch : up) if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
            return ReadWholeFile(dir + stem + up, out);
        });
    }

    // Loads one decoded file (not a gz / bz2 / zip / project container: those go through AddDecoded).  `resolve` finds sidecar files.
    bool OSMImporter::AddMember(const uint8_t* data, size_t size, const std::string& name, const SourceOptions& opt, int depth,
                                const std::function<bool(const std::string&, std::vector<uint8_t>&)>& resolve)
    {
        const FileFormat fmt = DetectFormat(data, size, name);
        switch (fmt)
        {
            case FileFormat::Gzip: case FileFormat::Bzip2: case FileFormat::Zip: case FileFormat::JosmSession: case FileFormat::QgisProject:
                return AddDecoded(data, size, name, opt, depth);
            case FileFormat::Xml: case FileFormat::Pbf:
            {
                const bool empty = m_data.nodes.empty() && m_data.ways.empty() && m_data.relations.empty();
                bool ok;
                if (empty) ok = fmt == FileFormat::Xml ? LoadXml(data, size) : LoadPbf(data, size);          // fast path: parsed straight into place
                else
                {
                    // parse into a fresh set, then merge: the loaders always start from an empty m_data
                    OSMDataSet old = std::move(m_data);
                    m_data = OSMDataSet();
                    ok = fmt == FileFormat::Xml ? LoadXml(data, size) : LoadPbf(data, size);
                    OSMDataSet fresh = std::move(m_data);
                    m_data = std::move(old);
                    if (ok) MergeData(fresh);
                }
                if (!ok) { Note(name + ": " + m_error); return false; }
                ++m_sources;
                return true;
            }
            case FileFormat::PngImage: case FileFormat::JpegImage: case FileFormat::TiffImage: case FileFormat::AsciiGrid: case FileFormat::SrtmHgt: default: break;
        }
        OSMDataSet ds;
        LoadCtx ctx{ ds, opt, m_messages, m_tracks, m_rasters, m_imageDecoder, name, resolve, 5000000000000000000ll + static_cast<int64_t>(m_sources) * 1000000000000ll, 0, {} };
        bool ok = false;
        const size_t rasters0 = m_rasters.size();
        switch (fmt)
        {
            case FileFormat::OsmJson:    ok = LoadOsmJson(data, size, ctx); break;
            case FileFormat::GeoJson:    ok = LoadGeoJson(data, size, ctx); break;
            case FileFormat::GeoJsonSeq: ok = LoadGeoJsonSeq(data, size, ctx); break;
            case FileFormat::Gpx:        ok = LoadGpx(data, size, ctx); break;
            case FileFormat::Kml:        ok = LoadKml(data, size, ctx); break;
            case FileFormat::Shapefile:  ok = LoadShapefile(data, size, ctx); break;
            case FileFormat::GeoPackage: ok = LoadGeoPackage(data, size, ctx); break;
            case FileFormat::Csv:        ok = LoadCsv(data, size, ctx); break;
            case FileFormat::Wkt:        ok = LoadWktList(data, size, ctx); break;
            case FileFormat::Nmea:       ok = LoadNmea(data, size, ctx); break;
            case FileFormat::OziWpt:     ok = LoadOziWpt(data, size, ctx); break;
            case FileFormat::RtkLibPos:  ok = LoadRtkLibPos(data, size, ctx); break;
            case FileFormat::PngImage: case FileFormat::JpegImage: case FileFormat::TiffImage: ok = LoadRasterImage(data, size, ctx, fmt); break;
            case FileFormat::AsciiGrid:  ok = LoadAsciiGrid(data, size, ctx); break;
            case FileFormat::SrtmHgt:    ok = LoadSrtmHgt(data, size, ctx); break;
            default:
                Note(name + ": unrecognised format (see OSMImporter::SupportedFormats())");
                return Fail("unrecognised format: " + name);
        }
        const bool addedRaster = m_rasters.size() > rasters0;
        const bool haveElements = !ds.nodes.empty() || !ds.ways.empty() || !ds.relations.empty();
        if (haveElements)
        {
            if (m_data.nodes.empty() && m_data.ways.empty() && m_data.relations.empty()) { m_data = std::move(ds); m_data.FinalizeIndex(); }
            else MergeData(ds);
            ++m_sources;
        }
        if (!ok && !addedRaster && !haveElements && ctx.features == 0)
        {
            Note(name + ": nothing importable found");
            return Fail("nothing importable in " + name);
        }
        return ok || addedRaster || haveElements;
    }

    // JOSM session (.jos / .joz) or QGIS project (.qgs / .qgz): loads every file layer.  `zipData` / `zipList` = the archive the project
    // came from (layer paths are looked up in it first, then on disk relative to `baseDir`).
    bool OSMImporter::AddProject(const uint8_t* data, size_t size, const std::string& name, const std::string& baseDir, FileFormat fmt,
                                 const SourceOptions& opt, int depth, const uint8_t* zipData, size_t zipSize, const void* zipList)
    {
        struct Layer { std::string type, name, file, provider, id, visible = "true"; };
        std::vector<Layer> layers;
        std::unordered_set<std::string> unchecked;
        {
            Layer cur; bool inLayer = false; std::string text; std::vector<std::string> stack;
            XMLSAXCallbacks cb;
            cb.onStartElement = [&](const std::string& q, const std::string&, const std::string&, const std::vector<XMLAttribute>& attrs)
            {
                const std::string n = LocalName(q);
                stack.push_back(n); text.clear();
                if (n == "layer" || n == "maplayer") { cur = Layer(); cur.type = AttrOf(attrs, "type"); cur.name = AttrOf(attrs, "name"); inLayer = true; }
                else if (n == "layer-tree-layer") { if (AttrOf(attrs, "checked") == "Qt::Unchecked") unchecked.insert(AttrOf(attrs, "id")); }
            };
            cb.onCharacters = [&](const std::string& t, bool) { text += t; };
            cb.onEndElement = [&](const std::string& q, const std::string&, const std::string&)
            {
                const std::string n = LocalName(q);
                if (inLayer)
                {
                    const std::string parent = stack.size() >= 2 ? stack[stack.size() - 2] : std::string();
                    const bool direct = parent == "layer" || parent == "maplayer";
                    if (direct && (n == "file" || n == "datasource")) cur.file = Trim(text);
                    else if (direct && n == "provider") cur.provider = LowerAscii(Trim(text));
                    else if (direct && n == "id") cur.id = Trim(text);
                    else if (direct && n == "layername") cur.name = Trim(text);
                    else if (direct && n == "visible") cur.visible = LowerAscii(Trim(text));
                    else if (n == "layer" || n == "maplayer") { layers.push_back(cur); inLayer = false; }
                }
                if (!stack.empty()) stack.pop_back();
            };
            XMLParser parser;
            parser.SetNamespaceProcessing(false);
            const XMLParseResult res = parser.ParseMemorySAX(data, size, cb);
            if (!res) { Note(name + ": project file: " + res.description + " (line " + std::to_string(res.line) + ")"); return Fail("cannot read the project file"); }
        }
        const std::vector<ZipEntry>* list = static_cast<const std::vector<ZipEntry>*>(zipList);
        auto isAbsolute = [](const std::string& p) { return !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 2 && p[1] == ':')); };
        // path inside the archive, then on disk next to the project
        auto readRel = [&](const std::string& relIn, std::vector<uint8_t>& out, std::string& fullName) -> bool
        {
            std::string rel = relIn;
            if (rel.compare(0, 2, "./") == 0) rel.erase(0, 2);
            if (list)
            {
                const ZipEntry* z = ZipFind(*list, rel);
                if (z && ZipRead(zipData, zipSize, *z, out)) { fullName = rel; return true; }
            }
            fullName = isAbsolute(rel) ? rel : baseDir + rel;
            if (ReadWholeFile(fullName, out)) return true;
            fullName = baseDir + FileName(rel);                                          // the project moved: look for the file next to it
            return ReadWholeFile(fullName, out);
        };
        int loaded = 0;
        for (const Layer& L : layers)
        {
            if (L.visible == "false" || (!L.id.empty() && unchecked.count(L.id))) { Note(name + ": hidden layer \"" + L.name + "\" skipped"); continue; }
            SourceOptions o = opt;
            if (o.layerHint.empty()) o.layerHint = L.name;
            std::string path = L.file;
            if (fmt == FileFormat::QgisProject)
            {
                if (L.provider == "wms" || L.provider == "wmts" || L.provider == "wfs" || L.provider == "arcgismapserver" || L.provider == "arcgisfeatureserver" || L.provider == "vectortile" ||
                    L.provider == "postgres" || L.provider == "postgresraster" || L.provider == "spatialite" || L.provider == "mssql" || L.provider == "oracle" || L.provider == "virtual" || L.provider == "memory" || L.provider == "wcs")
                { Note(name + ": layer \"" + L.name + "\" (" + L.provider + ") is online / a database layer and cannot be imported: export it to a file in QGIS"); continue; }
                // "file:///C:/data/a.csv?delimiter=,&xField=x&crs=epsg:4326" (delimited text)
                if (L.provider == "delimitedtext")
                {
                    size_t q = path.find('?');
                    std::string q2 = q == std::string::npos ? std::string() : path.substr(q + 1);
                    path = path.substr(0, q);
                    if (path.compare(0, 8, "file:///") == 0) path = path.substr(8);
                    for (size_t p; (p = path.find("%20")) != std::string::npos;) path.replace(p, 3, " ");
                    const size_t c = LowerAscii(q2).find("crs=");
                    if (c != std::string::npos && o.crs.empty()) { size_t e = q2.find('&', c); o.crs = q2.substr(c + 4, e == std::string::npos ? std::string::npos : e - c - 4); }
                }
                // "path/to/file.gpkg|layername=roads|geometrytype=Line"
                const size_t bar = path.find('|');
                if (bar != std::string::npos)
                {
                    const std::string opts = path.substr(bar + 1);
                    path = path.substr(0, bar);
                    const size_t ln = opts.find("layername=");
                    if (ln != std::string::npos && o.layerName.empty()) { size_t e = opts.find('|', ln); o.layerName = opts.substr(ln + 10, e == std::string::npos ? std::string::npos : e - ln - 10); }
                }
            }
            else if (L.type == "imagery" || L.type == "geoimage" || L.type == "notes" || L.type.empty()) { if (path.empty()) { Note(name + ": layer \"" + L.name + "\" (" + L.type + ") has no file and is skipped"); continue; } }
            if (path.empty()) continue;
            std::vector<uint8_t> bytes; std::string full;
            if (!readRel(path, bytes, full)) { Note(name + ": layer file not found: " + path); continue; }
            const std::string folder = DirOf(full);
            const bool fromZip = list && ZipFind(*list, full) != nullptr;
            auto resolve = [&, fromZip, folder](const std::string& rel, std::vector<uint8_t>& out) -> bool
            {
                std::string dummy;
                if (fromZip) { const ZipEntry* z = ZipFind(*list, folder + rel); if (z && ZipRead(zipData, zipSize, *z, out)) return true; }
                return ReadWholeFile(folder + rel, out);
            };
            if (AddMember(bytes.data(), bytes.size(), full, o, depth + 1, resolve)) ++loaded;
        }
        if (!loaded) { Note(name + ": the project holds no importable file layer"); return Fail("the project holds no importable file layer"); }
        return true;
    }

    int OSMImporter::AddFolder(const std::string& folder, bool recursive, const SourceOptions& options)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::vector<std::string> files;
        auto consider = [&](const fs::path& p)
        {
            std::string path = p.string();
            const std::string ext = Extension(path), low = LowerAscii(path);
            static const char* const kOk[] = { ".osm", ".osc", ".pbf", ".json", ".geojson", ".geojsonl", ".gpx", ".kml", ".kmz", ".shp", ".gpkg", ".csv", ".wkt", ".nmea", ".nme",
                                               ".wpt", ".pos", ".tif", ".tiff", ".asc", ".hgt", ".zip", ".joz", nullptr };
            for (const char* const* e = kOk; *e; ++e) if (ext == *e) { files.push_back(path); return; }
            if (ext == ".gz" || ext == ".bz2") { if (low.find(".osm.") != std::string::npos) files.push_back(path); return; }
            if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")                       // only georeferenced images (a world file beside them)
            {
                const std::string stem = path.substr(0, path.size() - ext.size());
                static const char* const kW[] = { ".pgw", ".pngw", ".jgw", ".jpgw", ".jpegw", ".wld", nullptr };
                for (const char* const* w = kW; *w; ++w) if (fs::exists(stem + *w, ec)) { files.push_back(path); return; }
            }
        };
        if (recursive) { for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) if (it->is_regular_file(ec)) consider(it->path()); }
        else           { for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) if (it->is_regular_file(ec)) consider(it->path()); }
        std::sort(files.begin(), files.end());
        int ok = 0;
        for (const std::string& f : files) if (AddFile(f, options)) ++ok;
        if (files.empty()) Note(folder + ": no supported files found");
        return ok;
    }

    // ================================================================================================================================
    //  16. RASTERS IN THE WORLD: DEM heights, imagery texture, procedural map texture
    //      Called by WorldBuilder (forward-declared before it).  All three work on the finished OSMWorld / Terrain grid.
    // ================================================================================================================================
    namespace
    {
        // Bilinear RGBA of a raster at pixel-edge coordinates; false outside or on a transparent texel.
        bool RasterBilinear(const GeoRaster& r, double col, double row, uint32_t& out)
        {
            if (col < 0.0 || row < 0.0 || col >= r.width || row >= r.height) return false;
            const double c = col - 0.5, rr = row - 0.5;
            int x0 = static_cast<int>(std::floor(c)), y0 = static_cast<int>(std::floor(rr));
            const float fx = static_cast<float>(c - x0), fy = static_cast<float>(rr - y0);
            const int x1 = Clampi(x0 + 1, 0, r.width - 1), y1 = Clampi(y0 + 1, 0, r.height - 1);
            x0 = Clampi(x0, 0, r.width - 1); y0 = Clampi(y0, 0, r.height - 1);
            const uint8_t* a = &r.rgba[(static_cast<size_t>(y0) * r.width + x0) * 4];
            const uint8_t* b = &r.rgba[(static_cast<size_t>(y0) * r.width + x1) * 4];
            const uint8_t* c2 = &r.rgba[(static_cast<size_t>(y1) * r.width + x0) * 4];
            const uint8_t* d = &r.rgba[(static_cast<size_t>(y1) * r.width + x1) * 4];
            if (a[3] == 0 && b[3] == 0 && c2[3] == 0 && d[3] == 0) return false;
            int ch[4];
            for (int i = 0; i < 4; ++i)
            {
                const float top = a[i] + (b[i] - a[i]) * fx, bot = c2[i] + (d[i] - c2[i]) * fx;
                ch[i] = static_cast<int>(top + (bot - top) * fy + 0.5f);
            }
            out = Rgba(ch[0], ch[1], ch[2], ch[3]);
            return true;
        }
        // Alpha-blends `c` over `dst` with coverage `a` (0..1).
        inline void BlendPixel(uint32_t& dst, uint32_t c, float a)
        {
            if (a <= 0.0f) return;
            dst = a >= 0.999f ? c : MixRgba(dst, c, a);
        }

        // Allocates world.texture over the terrain extent.  `metresPerPixel` out: the ground resolution of one texel.
        void AllocTexture(OSMWorld& w, const ImportSettings& s)
        {
            const Terrain& T = w.terrain;
            MapTexture& tx = w.texture;
            tx = MapTexture();
            tx.minX = T.originX; tx.minZ = T.originZ;
            tx.maxX = T.originX + static_cast<float>(T.cols - 1) * T.cell; tx.maxZ = T.originZ + static_cast<float>(T.rows - 1) * T.cell;
            const float ex = (std::max)(1.0f, tx.maxX - tx.minX), ez = (std::max)(1.0f, tx.maxZ - tx.minZ);
            const int maxSide = Clampi(s.maxTextureSize, 64, 8192);
            float mpp = s.textureMetresPerPixel > 0.0f ? s.textureMetresPerPixel : (std::max)(ex, ez) / static_cast<float>(maxSide);
            mpp = (std::max)(mpp, (std::max)(ex, ez) / static_cast<float>(maxSide));          // never above maxTextureSize
            tx.width  = Clampi(static_cast<int>(std::ceil(ex / mpp)), 2, maxSide);
            tx.height = Clampi(static_cast<int>(std::ceil(ez / mpp)), 2, maxSide);
            tx.rgba.assign(static_cast<size_t>(tx.width) * tx.height, 0u);
        }
        // Fills the texture from the terrain's ground colours (bilinear between nodes).
        void FillTextureFromTerrain(OSMWorld& w)
        {
            const Terrain& T = w.terrain;
            MapTexture& tx = w.texture;
            const float sx = (tx.maxX - tx.minX) / static_cast<float>(tx.width), sz = (tx.maxZ - tx.minZ) / static_cast<float>(tx.height);
            for (int y = 0; y < tx.height; ++y)
            {
                const float gz = (tx.maxZ - (static_cast<float>(y) + 0.5f) * sz - T.originZ) / T.cell;
                const int j0 = Clampi(static_cast<int>(std::floor(gz)), 0, T.rows - 2);
                const float fz = Clampf(gz - static_cast<float>(j0), 0.0f, 1.0f);
                for (int x = 0; x < tx.width; ++x)
                {
                    const float gx = (tx.minX + (static_cast<float>(x) + 0.5f) * sx - T.originX) / T.cell;
                    const int i0 = Clampi(static_cast<int>(std::floor(gx)), 0, T.cols - 2);
                    const float fx = Clampf(gx - static_cast<float>(i0), 0.0f, 1.0f);
                    const size_t k = static_cast<size_t>(j0) * T.cols + i0;
                    tx.rgba[static_cast<size_t>(y) * tx.width + x] = MixRgba(MixRgba(T.rgba[k], T.rgba[k + 1], fx), MixRgba(T.rgba[k + T.cols], T.rgba[k + T.cols + 1], fx), fz);
                }
            }
        }

        // DEM rasters -> terrain heights (unscaled metres; BuildTerrain runs before FinishTerrain applies verticalScale).
        bool ApplyDemToTerrain(OSMWorld& w, const std::vector<GeoRaster>& rasters, float& lowest)
        {
            Terrain& T = w.terrain;
            std::vector<const GeoRaster*> dems;
            for (const GeoRaster& r : rasters) if (r.IsDem()) dems.push_back(&r);
            if (dems.empty()) return false;
            std::vector<std::array<double, 4>> box(dems.size());
            for (size_t i = 0; i < dems.size(); ++i) dems[i]->Bounds(box[i][0], box[i][1], box[i][2], box[i][3]);       // minLat, minLon, maxLat, maxLon
            bool any = false;
            lowest = (std::numeric_limits<float>::max)();
            for (int j = 0; j < T.rows; ++j)
                for (int i = 0; i < T.cols; ++i)
                {
                    double lat, lon;
                    w.projection.ToGeo(T.originX + static_cast<float>(i) * T.cell, T.originZ + static_cast<float>(j) * T.cell, lat, lon);
                    for (size_t d = 0; d < dems.size(); ++d)                                    // later rasters (usually finer) win
                    {
                        const size_t di = dems.size() - 1 - d;
                        if (lat < box[di][0] || lat > box[di][2] || lon < box[di][1] || lon > box[di][3]) continue;
                        float h;
                        if (!dems[di]->SampleElevation(lat, lon, h)) continue;
                        T.height[static_cast<size_t>(j) * T.cols + i] = h;
                        lowest = (std::min)(lowest, h);
                        any = true;
                        break;
                    }
                }
            return any;
        }

        // Imagery rasters -> world.texture, then the terrain node colours are taken from it.
        void CompositeImagery(OSMWorld& w, const ImportSettings& s, const std::vector<GeoRaster>& rasters)
        {
            std::vector<const GeoRaster*> imgs;
            for (const GeoRaster& r : rasters) if (!r.IsDem() && !r.rgba.empty()) imgs.push_back(&r);
            if (imgs.empty()) return;
            Terrain& T = w.terrain;
            AllocTexture(w, s);
            MapTexture& tx = w.texture;
            FillTextureFromTerrain(w);                                                       // where no imagery covers: the ground colours
            const float sx = (tx.maxX - tx.minX) / static_cast<float>(tx.width), sz = (tx.maxZ - tx.minZ) / static_cast<float>(tx.height);
            constexpr int kBlock = 8;                                                        // CRS conversion every 8 texels, bilinear in between
            const int gw = tx.width / kBlock + 2, gh = tx.height / kBlock + 2;
            std::vector<float> gc(static_cast<size_t>(gw) * gh), gr(static_cast<size_t>(gw) * gh);
            std::vector<uint8_t> gv(static_cast<size_t>(gw) * gh);
            bool used = false;
            for (const GeoRaster* r : imgs)
            {
                double minLat, minLon, maxLat, maxLon;
                r->Bounds(minLat, minLon, maxLat, maxLon);
                for (int by = 0; by < gh; ++by)
                    for (int bx = 0; bx < gw; ++bx)
                    {
                        const float x = tx.minX + static_cast<float>(bx * kBlock) * sx, z = tx.maxZ - static_cast<float>(by * kBlock) * sz;
                        double lat, lon, col, row;
                        w.projection.ToGeo(x, z, lat, lon);
                        double X, Y;
                        r->crs.FromGeo(lat, lon, X, Y);
                        col = r->inv[0] * X + r->inv[1] * Y + r->inv[2];
                        row = r->inv[3] * X + r->inv[4] * Y + r->inv[5];
                        const size_t k = static_cast<size_t>(by) * gw + bx;
                        gc[k] = static_cast<float>(col); gr[k] = static_cast<float>(row);
                        gv[k] = (lat >= minLat - 1e-3 && lat <= maxLat + 1e-3 && lon >= minLon - 1e-3 && lon <= maxLon + 1e-3) ? 1 : 0;
                    }
                for (int y = 0; y < tx.height; ++y)
                {
                    const int by = y / kBlock; const float fy = static_cast<float>(y % kBlock) / kBlock;
                    for (int x = 0; x < tx.width; ++x)
                    {
                        const int bx = x / kBlock; const float fx = static_cast<float>(x % kBlock) / kBlock;
                        const size_t k00 = static_cast<size_t>(by) * gw + bx, k10 = k00 + 1, k01 = k00 + gw, k11 = k01 + 1;
                        if (!(gv[k00] | gv[k10] | gv[k01] | gv[k11])) continue;
                        const float c0 = gc[k00] + (gc[k10] - gc[k00]) * fx, c1 = gc[k01] + (gc[k11] - gc[k01]) * fx;
                        const float r0 = gr[k00] + (gr[k10] - gr[k00]) * fx, r1 = gr[k01] + (gr[k11] - gr[k01]) * fx;
                        uint32_t px;
                        if (!RasterBilinear(*r, c0 + (c1 - c0) * fy, r0 + (r1 - r0) * fy, px)) continue;
                        uint32_t& dst = tx.rgba[static_cast<size_t>(y) * tx.width + x];
                        const uint32_t a = px >> 24;
                        dst = a >= 250 ? (px | 0xFF000000u) : MixRgba(dst, px | 0xFF000000u, static_cast<float>(a) / 255.0f);
                        used = true;
                    }
                }
            }
            if (!used) { tx = MapTexture(); return; }                                      // imagery outside the map: keep the ground colours
            tx.fromImagery = true;
            // Terrain node colours = average of the texture under the node's cell (a 5-tap pattern is plenty for a 2D / vertex-colour map).
            for (int j = 0; j < T.rows; ++j)
                for (int i = 0; i < T.cols; ++i)
                {
                    const float x = T.originX + static_cast<float>(i) * T.cell, z = T.originZ + static_cast<float>(j) * T.cell, h = T.cell * 0.35f;
                    const float tap[5][2] = { { 0, 0 }, { -h, -h }, { h, -h }, { -h, h }, { h, h } };
                    int sum[3] = { 0, 0, 0 };
                    for (const auto& t : tap)
                    {
                        uint32_t c = 0;
                        tx.Sample(x + t[0], z + t[1], c);
                        sum[0] += static_cast<int>(c & 0xFF); sum[1] += static_cast<int>((c >> 8) & 0xFF); sum[2] += static_cast<int>((c >> 16) & 0xFF);
                    }
                    T.rgba[static_cast<size_t>(j) * T.cols + i] = Rgba(sum[0] / 5, sum[1] / 5, sum[2] / 5);
                }
        }

        // Procedural texture (also used as an overlay on imagery): ground colours + roads / rails / waterways + building footprints.
        void BakeProceduralTexture(OSMWorld& w, const ImportSettings& s, bool overlayOnly)
        {
            if (w.terrain.rgba.empty()) return;
            if (!overlayOnly) { AllocTexture(w, s); FillTextureFromTerrain(w); }
            MapTexture& tx = w.texture;
            if (tx.Empty()) return;
            const float sx = static_cast<float>(tx.width) / (tx.maxX - tx.minX), sz = static_cast<float>(tx.height) / (tx.maxZ - tx.minZ);      // texels per metre
            auto toPx = [&](float x, float z, float& px, float& py) { px = (x - tx.minX) * sx; py = (tx.maxZ - z) * sz; };

            // roads etc.: lowest z-order first so bridges / motorways end up on top
            std::vector<uint32_t> order;
            order.reserve(w.lines.size());
            for (uint32_t i = 0; i < w.lines.size(); ++i)
            {
                const MapLine& l = w.lines[i];
                if (l.tunnel || l.count < 2) continue;
                if (l.width <= 0.0f && l.cls != LineClass::GpsTrack) continue;               // coastlines / contours / boundaries are not part of the texture
                order.push_back(i);
            }
            std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return w.lines[a].zOrder < w.lines[b].zOrder; });
            for (uint32_t li : order)
            {
                const MapLine& l = w.lines[li];
                const uint32_t col = w.lineRgba[static_cast<int>(l.cls)];
                const float halfW = (std::max)(0.7f, (l.cls == LineClass::GpsTrack ? 3.0f : l.width) * 0.5f * (std::min)(sx, sz));
                for (uint32_t k = 0; k + 1 < l.count; ++k)
                {
                    float ax, ay, bx, by;
                    toPx(w.linePoints[l.first + k].x, w.linePoints[l.first + k].z, ax, ay);
                    toPx(w.linePoints[l.first + k + 1].x, w.linePoints[l.first + k + 1].z, bx, by);
                    const int x0 = (std::max)(0, static_cast<int>(std::floor((std::min)(ax, bx) - halfW - 1.0f))), x1 = (std::min)(tx.width - 1, static_cast<int>(std::ceil((std::max)(ax, bx) + halfW + 1.0f)));
                    const int y0 = (std::max)(0, static_cast<int>(std::floor((std::min)(ay, by) - halfW - 1.0f))), y1 = (std::min)(tx.height - 1, static_cast<int>(std::ceil((std::max)(ay, by) + halfW + 1.0f)));
                    if (x0 > x1 || y0 > y1) continue;
                    const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
                    for (int y = y0; y <= y1; ++y)
                        for (int x = x0; x <= x1; ++x)
                        {
                            const float px = static_cast<float>(x) + 0.5f - ax, py = static_cast<float>(y) + 0.5f - ay;
                            const float t = len2 > 1e-9f ? Clampf((px * dx + py * dy) / len2, 0.0f, 1.0f) : 0.0f;
                            const float ex = px - dx * t, ey = py - dy * t;
                            const float d = std::sqrt(ex * ex + ey * ey);
                            BlendPixel(tx.rgba[static_cast<size_t>(y) * tx.width + x], col, Clampf(halfW + 0.5f - d, 0.0f, 1.0f));
                        }
                }
            }
            // buildings: even-odd scanline over all rings of the building (holes stay open)
            std::vector<float> xs;
            for (const Building& b : w.buildings)
            {
                const uint32_t col = b.roofRgba ? b.roofRgba : (b.wallRgba ? b.wallRgba : Rgba(190, 176, 166));
                float minY = 1e30f, maxY = -1e30f;
                for (uint32_t r = 0; r < b.ringCount; ++r)
                {
                    const Ring& ring = w.rings[b.ringFirst + r];
                    for (uint32_t k = 0; k < ring.count; ++k) { float px, py; toPx(w.areaPoints[ring.first + k].x, w.areaPoints[ring.first + k].z, px, py); minY = (std::min)(minY, py); maxY = (std::max)(maxY, py); }
                }
                const int y0 = (std::max)(0, static_cast<int>(std::floor(minY))), y1 = (std::min)(tx.height - 1, static_cast<int>(std::ceil(maxY)));
                for (int y = y0; y <= y1; ++y)
                {
                    const float yc = static_cast<float>(y) + 0.5f;
                    xs.clear();
                    for (uint32_t r = 0; r < b.ringCount; ++r)
                    {
                        const Ring& ring = w.rings[b.ringFirst + r];
                        for (uint32_t k = 0; k < ring.count; ++k)
                        {
                            float ax, ay, bx, by;
                            toPx(w.areaPoints[ring.first + k].x, w.areaPoints[ring.first + k].z, ax, ay);
                            const uint32_t k2 = (k + 1) % ring.count;
                            toPx(w.areaPoints[ring.first + k2].x, w.areaPoints[ring.first + k2].z, bx, by);
                            if ((ay <= yc) == (by <= yc)) continue;
                            xs.push_back(ax + (yc - ay) / (by - ay) * (bx - ax));
                        }
                    }
                    std::sort(xs.begin(), xs.end());
                    for (size_t k = 0; k + 1 < xs.size(); k += 2)
                    {
                        const int xa = (std::max)(0, static_cast<int>(std::ceil(xs[k] - 0.5f))), xb = (std::min)(tx.width - 1, static_cast<int>(std::floor(xs[k + 1] - 0.5f)));
                        for (int x = xa; x <= xb; ++x) tx.rgba[static_cast<size_t>(y) * tx.width + x] = col;
                    }
                }
            }
        }
    }
}
