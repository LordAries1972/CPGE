// ================================================================================================
//  GPSTracking.cpp  -  NMEA decoding, GPX loading / playback, Kalman smoothing and track history.  See GPSTracking.h.
//
//  Layout
//    1. Helpers          locale-free number parsing, civil-date maths
//    2. Geodesy          haversine, bearing, destination, local projection (same series as CPGEOsm::LocalProjection)
//    3. NMEA decoder     GGA / RMC / GLL / VTG / GSA, checksum, one fix per receiver epoch
//    4. GPX              XMLParser SAX reader (track points, route points, waypoints)
//    5. Tracker          Kalman filter, dead reckoning, history ring, odometer, playback
// ================================================================================================
#include "XMLParser.h"                   // engine XML parser (pulls in Includes.h first, as engine headers require)
#include "GPSTracking.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <string_view>

namespace CPGEGps
{
    namespace
    {
        // ============================================================================================================================
        //  1. HELPERS
        // ============================================================================================================================
        constexpr double kPi  = 3.14159265358979323846;
        constexpr double kDeg = kPi / 180.0;

        // Locale-independent decimal parser ("-12.345", "123", "1e3").  Returns false when there is no digit.
        bool ParseNum(std::string_view s, double& out)
        {
            size_t i = 0;
            while (i < s.size() && s[i] == ' ') ++i;
            bool neg = false;
            if (i < s.size() && (s[i] == '-' || s[i] == '+')) { neg = s[i] == '-'; ++i; }
            double v = 0.0, scale = 1.0;
            bool any = false;
            for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) { v = v * 10.0 + (s[i] - '0'); any = true; }
            if (i < s.size() && s[i] == '.')
                for (++i; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) { scale *= 0.1; v += (s[i] - '0') * scale; any = true; }
            if (any && i < s.size() && (s[i] == 'e' || s[i] == 'E'))
            {
                ++i;
                bool eneg = false;
                if (i < s.size() && (s[i] == '-' || s[i] == '+')) { eneg = s[i] == '-'; ++i; }
                int e = 0;
                for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) if (e < 400) e = e * 10 + (s[i] - '0');
                v *= std::pow(10.0, eneg ? -e : e);
            }
            if (!any) return false;
            out = neg ? -v : v;
            return true;
        }
        inline int Digits(std::string_view s, size_t at, size_t count)
        {
            int v = 0;
            for (size_t i = at; i < at + count; ++i)
            {
                if (i >= s.size() || s[i] < '0' || s[i] > '9') return -1;
                v = v * 10 + (s[i] - '0');
            }
            return v;
        }

        // Days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's algorithm: exact, branch-light).
        int64_t DaysFromCivil(int y, int m, int d)
        {
            y -= m <= 2 ? 1 : 0;
            const int64_t era = (y >= 0 ? y : y - 399) / 400;
            const int64_t yoe = y - era * 400;
            const int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
            const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + doe - 719468;
        }
    }

    // ================================================================================================================================
    //  2. GEODESY
    // ================================================================================================================================
    double HaversineMetres(double lat1, double lon1, double lat2, double lon2)
    {
        const double p1 = lat1 * kDeg, p2 = lat2 * kDeg;
        const double dp = (lat2 - lat1) * kDeg, dl = (lon2 - lon1) * kDeg;
        const double a = std::sin(dp * 0.5) * std::sin(dp * 0.5) + std::cos(p1) * std::cos(p2) * std::sin(dl * 0.5) * std::sin(dl * 0.5);
        return 2.0 * kEarthRadiusM * std::atan2(std::sqrt(a), std::sqrt((std::max)(0.0, 1.0 - a)));
    }

    double InitialBearingDeg(double lat1, double lon1, double lat2, double lon2)
    {
        const double p1 = lat1 * kDeg, p2 = lat2 * kDeg, dl = (lon2 - lon1) * kDeg;
        const double y = std::sin(dl) * std::cos(p2);
        const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
        double b = std::atan2(y, x) / kDeg;
        if (b < 0.0) b += 360.0;
        return b;
    }

    void DestinationPoint(double lat, double lon, double bearingDeg, double distanceM, double& outLat, double& outLon)
    {
        const double d = distanceM / kEarthRadiusM, b = bearingDeg * kDeg, p1 = lat * kDeg, l1 = lon * kDeg;
        const double p2 = std::asin(std::sin(p1) * std::cos(d) + std::cos(p1) * std::sin(d) * std::cos(b));
        const double l2 = l1 + std::atan2(std::sin(b) * std::sin(d) * std::cos(p1), std::cos(d) - std::sin(p1) * std::sin(p2));
        outLat = p2 / kDeg;
        outLon = std::fmod(l2 / kDeg + 540.0, 360.0) - 180.0;
    }

    // Same WGS84 series as CPGEOsm::LocalProjection::SetOrigin: both modules map a lat / lon to the same metre.
    void GeoProjection::SetOrigin(double lat, double lon)
    {
        OriginLat = lat;
        OriginLon = lon;
        const double p = lat * kDeg;
        MetresPerDegLat = 111132.92 - 559.82 * std::cos(2.0 * p) + 1.175 * std::cos(4.0 * p) - 0.0023 * std::cos(6.0 * p);
        MetresPerDegLon = 111412.84 * std::cos(p) - 93.5 * std::cos(3.0 * p) + 0.118 * std::cos(5.0 * p);
        if (MetresPerDegLon < 1.0) MetresPerDegLon = 1.0;
        valid = true;
    }

    void GeoProjection::ToLocal(double lat, double lon, float& east, float& north) const
    {
        double dLon = lon - OriginLon;
        if (dLon > 180.0) dLon -= 360.0; else if (dLon < -180.0) dLon += 360.0;
        east  = static_cast<float>(dLon * MetresPerDegLon);
        north = static_cast<float>((lat - OriginLat) * MetresPerDegLat);
    }

    void GeoProjection::ToGeo(float east, float north, double& lat, double& lon) const
    {
        lat = OriginLat + north / MetresPerDegLat;
        lon = OriginLon + east / MetresPerDegLon;
    }

    // ================================================================================================================================
    //  3. NMEA 0183
    // ================================================================================================================================
    namespace
    {
        // "hhmmss.ss" -> seconds of the day (-1 when empty / malformed).
        double TimeOfDay(std::string_view f)
        {
            const int h = Digits(f, 0, 2), m = Digits(f, 2, 2), s = Digits(f, 4, 2);
            if (h < 0 || m < 0 || s < 0) return -1.0;
            double frac = 0.0;
            if (f.size() > 6 && f[6] == '.') { double v = 0.0; if (ParseNum(f.substr(6), v)) frac = v; }
            return h * 3600.0 + m * 60.0 + s + frac;
        }
        // "ddmm.mmmm" / "dddmm.mmmm" + hemisphere -> signed degrees.
        bool Coordinate(std::string_view value, std::string_view hemi, double& out)
        {
            double v = 0.0;
            if (!ParseNum(value, v) || hemi.empty()) return false;
            const double deg = std::floor(v / 100.0);
            out = deg + (v - deg * 100.0) / 60.0;
            if (hemi[0] == 'S' || hemi[0] == 'W') out = -out;
            return true;
        }
        inline int HexVal(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        }
    }

    void NmeaDecoder::Reset()
    {
        m_len = 0; m_overflow = false;
        m_acc = GpsFix();
        m_epochTime = -1.0; m_lastEmitTime = -2.0; m_dateDays = -1;
        m_ok = m_badChecksum = 0;
    }

    size_t NmeaDecoder::Feed(const char* data, size_t n, std::vector<GpsFix>& out)
    {
        const size_t before = out.size();
        for (size_t i = 0; i < n; ++i)
        {
            const char c = data[i];
            if (c == '$')                                           // a new sentence always restarts the line (resynchronises after noise)
            {
                m_len = 0; m_overflow = false;
                m_line[m_len++] = c;
            }
            else if (c == '\n' || c == '\r')
            {
                if (m_len > 1 && !m_overflow && m_line[0] == '$') Sentence(m_line, m_len, out);
                m_len = 0; m_overflow = false;
            }
            else if (m_len > 0)
            {
                if (m_len < sizeof(m_line) - 1) m_line[m_len++] = c; else m_overflow = true;
            }
        }
        return out.size() - before;
    }

    void NmeaDecoder::Sentence(const char* s, size_t n, std::vector<GpsFix>& out)
    {
        // Checksum: XOR of every character between '$' and '*'.  Sentences without one are accepted (some loggers strip it).
        size_t end = n;
        for (size_t i = 1; i < n; ++i)
            if (s[i] == '*')
            {
                end = i;
                const int hi = i + 1 < n ? HexVal(s[i + 1]) : -1, lo = i + 2 < n ? HexVal(s[i + 2]) : -1;
                if (hi >= 0 && lo >= 0)
                {
                    uint8_t x = 0;
                    for (size_t k = 1; k < i; ++k) x ^= static_cast<uint8_t>(s[k]);
                    if (x != static_cast<uint8_t>(hi * 16 + lo)) { ++m_badChecksum; return; }
                }
                break;
            }
        // Split the fields (in place, as views).
        std::string_view f[24];
        int nf = 0;
        size_t start = 1;
        for (size_t i = 1; i <= end && nf < 24; ++i)
            if (i == end || s[i] == ',') { f[nf++] = std::string_view(s + start, i - start); start = i + 1; }
        if (nf < 1 || f[0].size() < 5) return;
        const std::string_view type = f[0].substr(f[0].size() - 3);     // talker (GP, GN, GL, GA, BD ...) ignored
        auto field = [&](int k) -> std::string_view { return k < nf ? f[k] : std::string_view(); };
        ++m_ok;

        // Starts a new epoch when a sentence carries a different time of day.  Position validity is per epoch; the slowly
        // changing extras (altitude, satellites, HDOP) carry over so a GGA-less receiver still reports them.
        auto beginEpoch = [&](double t)
        {
            if (t >= 0.0 && t != m_epochTime) { m_epochTime = t; }
        };
        auto emit = [&](double t)
        {
            if (t >= 0.0 && t == m_lastEmitTime) return;                // GGA and RMC of one second: one fix
            GpsFix fix = m_acc;
            fix.source = FixSource::Nmea;
            fix.utcSeconds = (m_dateDays >= 0 && t >= 0.0) ? static_cast<double>(m_dateDays) * 86400.0 + t : -1.0;
            out.push_back(fix);
            m_lastEmitTime = t;
        };
        double v = 0.0;

        if (type == "GGA")
        {
            const double t = TimeOfDay(field(1));
            beginEpoch(t);
            const int q = static_cast<int>(ParseNum(field(6), v) ? v : 0.0);
            if (q <= 0) return;                                            // no fix
            double lat, lon;
            if (!Coordinate(field(2), field(3), lat) || !Coordinate(field(4), field(5), lon)) return;
            m_acc.lat = lat; m_acc.lon = lon;
            m_acc.quality = q <= 8 ? static_cast<FixQuality>(q) : FixQuality::Gps;
            if (ParseNum(field(7), v)) m_acc.satellites = static_cast<int>(v);
            if (ParseNum(field(8), v)) m_acc.hdop = static_cast<float>(v);
            if (ParseNum(field(9), v)) { m_acc.altitude = static_cast<float>(v); m_acc.hasAltitude = true; }
            emit(t);
        }
        else if (type == "RMC")
        {
            const double t = TimeOfDay(field(1));
            beginEpoch(t);
            const std::string_view date = field(9);
            const int dd = Digits(date, 0, 2), mm = Digits(date, 2, 2), yy = Digits(date, 4, 2);
            if (dd > 0 && mm > 0) m_dateDays = static_cast<int>(DaysFromCivil(2000 + yy, mm, dd));   // two-digit years: 2000-2099
            if (field(2) != "A") return;                                   // 'V' = receiver warning, no valid position
            double lat, lon;
            if (!Coordinate(field(3), field(4), lat) || !Coordinate(field(5), field(6), lon)) return;
            m_acc.lat = lat; m_acc.lon = lon;
            if (ParseNum(field(7), v)) { m_acc.speedMps = static_cast<float>(v * 0.514444); m_acc.hasSpeed = true; }
            if (ParseNum(field(8), v)) { m_acc.courseDeg = static_cast<float>(v); m_acc.hasCourse = true; }
            else m_acc.hasCourse = false;
            emit(t);
        }
        else if (type == "GLL")
        {
            const double t = TimeOfDay(field(5));
            beginEpoch(t);
            if (field(6) != "A") return;
            double lat, lon;
            if (!Coordinate(field(1), field(2), lat) || !Coordinate(field(3), field(4), lon)) return;
            m_acc.lat = lat; m_acc.lon = lon;
            emit(t);
        }
        else if (type == "VTG")
        {
            if (ParseNum(field(1), v)) { m_acc.courseDeg = static_cast<float>(v); m_acc.hasCourse = true; }
            if (ParseNum(field(7), v)) { m_acc.speedMps = static_cast<float>(v / 3.6); m_acc.hasSpeed = true; }
        }
        else if (type == "GSA")
        {
            if (ParseNum(field(16), v)) m_acc.hdop = static_cast<float>(v);
        }
    }

    // ================================================================================================================================
    //  4. GPX
    // ================================================================================================================================
    double ParseIso8601(const std::string& str)
    {
        const std::string_view s(str);
        const int y = Digits(s, 0, 4), mo = Digits(s, 5, 2), d = Digits(s, 8, 2);
        if (y < 0 || mo < 1 || d < 1 || s.size() < 10) return -1.0;
        double t = static_cast<double>(DaysFromCivil(y, mo, d)) * 86400.0;
        if (s.size() >= 19 && (s[10] == 'T' || s[10] == ' '))
        {
            const int h = Digits(s, 11, 2), mi = Digits(s, 14, 2), se = Digits(s, 17, 2);
            if (h < 0 || mi < 0 || se < 0) return -1.0;
            t += h * 3600.0 + mi * 60.0 + se;
            size_t i = 19;
            if (i < s.size() && (s[i] == '.' || s[i] == ','))
            {
                double scale = 0.1;
                for (++i; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) { t += (s[i] - '0') * scale; scale *= 0.1; }
            }
            if (i < s.size() && (s[i] == '+' || s[i] == '-'))              // zone offset: local = UTC + offset
            {
                const int oh = Digits(s, i + 1, 2);
                const int om = (i + 3 < s.size() && s[i + 3] == ':') ? Digits(s, i + 4, 2) : Digits(s, i + 3, 2);
                const double off = (oh < 0 ? 0 : oh) * 3600.0 + (om < 0 ? 0 : om) * 60.0;
                t += s[i] == '+' ? -off : off;
            }
        }
        return t;
    }

    bool LoadGpxMemory(const uint8_t* data, size_t size, GpxData& out, std::string* error)
    {
        out = GpxData();
        std::vector<GpxPoint> route;
        GpxPoint cur;
        enum class Kind { None, Track, Route, Waypoint } kind = Kind::None;
        enum class Field { None, Ele, Time, Name } field = Field::None;
        std::string text, name;

        XMLSAXCallbacks cb;
        cb.onStartElement = [&](const std::string&, const std::string&, const std::string& local, const std::vector<XMLAttribute>& attrs)
        {
            if (local == "trkpt" || local == "rtept" || local == "wpt")
            {
                cur = GpxPoint();
                name.clear();
                for (const XMLAttribute& a : attrs)
                {
                    if (a.localName == "lat") ParseNum(a.value, cur.lat);
                    else if (a.localName == "lon") ParseNum(a.value, cur.lon);
                }
                kind = local == "trkpt" ? Kind::Track : (local == "rtept" ? Kind::Route : Kind::Waypoint);
            }
            else if (kind != Kind::None)
            {
                field = local == "ele" ? Field::Ele : (local == "time" ? Field::Time : (local == "name" ? Field::Name : Field::None));
                text.clear();
            }
        };
        cb.onCharacters = [&](const std::string& t, bool) { if (field != Field::None) text += t; };
        cb.onEndElement = [&](const std::string&, const std::string&, const std::string& local)
        {
            if (field != Field::None && (local == "ele" || local == "time" || local == "name"))
            {
                double v = 0.0;
                if (field == Field::Ele && ParseNum(text, v)) { cur.ele = static_cast<float>(v); cur.hasEle = true; }
                else if (field == Field::Time) cur.time = ParseIso8601(text);
                else if (field == Field::Name) name = text;
                field = Field::None;
                return;
            }
            if (local == "trkpt" && kind == Kind::Track)      out.track.push_back(cur);
            else if (local == "rtept" && kind == Kind::Route) route.push_back(cur);
            else if (local == "wpt" && kind == Kind::Waypoint) { out.waypoints.push_back(cur); out.waypointNames.push_back(name); }
            else return;
            kind = Kind::None;
        };

        XMLParser parser;
        const XMLParseResult res = parser.ParseMemorySAX(data, size, cb);
        if (!res)
        {
            if (error) *error = "GPX: " + res.description + " (line " + std::to_string(res.line) + ")";
            return false;
        }
        if (out.track.empty()) out.track.swap(route);                       // a route-only file plays its route
        if (out.track.empty() && out.waypoints.empty())
        {
            if (error) *error = "GPX: no track, route or waypoints";
            return false;
        }
        return true;
    }

    bool LoadGpxFile(const std::string& path, GpxData& out, std::string* error)
    {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) { if (error) *error = "cannot open " + path; return false; }
        const std::streamoff len = f.tellg();
        if (len <= 0) { if (error) *error = "empty file " + path; return false; }
        std::vector<uint8_t> buf(static_cast<size_t>(len));
        f.seekg(0);
        if (!f.read(reinterpret_cast<char*>(buf.data()), len)) { if (error) *error = "cannot read " + path; return false; }
        return LoadGpxMemory(buf.data(), buf.size(), out, error);
    }

    // ================================================================================================================================
    //  5. TRACKER
    // ================================================================================================================================
    GPSTracking::GPSTracking(const TrackingSettings& settings)
    {
        SetSettings(settings);
    }

    void GPSTracking::SetSettings(const TrackingSettings& s)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_set = s;
        if (m_set.trackCapacity < 2) m_set.trackCapacity = 2;
        m_track.assign(m_set.trackCapacity, TrackPoint{});                // the only history allocation
        m_trackHead = m_trackCount = 0;
        m_lastTrackTime = -1e30;
    }

    void GPSTracking::SetOrigin(double lat, double lon)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_proj.SetOrigin(lat, lon);
        m_hasFilter = false;                                                // filter state is in the old frame
    }

    bool GPSTracking::GetOrigin(double& lat, double& lon) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        lat = m_proj.OriginLat; lon = m_proj.OriginLon;
        return m_proj.valid;
    }

    void GPSTracking::Reset()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_hasFilter = false;
        m_state = GpsState();
        m_heading = 0.0f;
        m_trackHead = m_trackCount = 0;
        m_lastTrackTime = -1e30;
        m_nmea.Reset();
    }

    // Constant-velocity model, white acceleration noise of density q^2:  F = [1 dt; 0 1],  Q = q^2 [dt^3/3 dt^2/2; dt^2/2 dt].
    void GPSTracking::Predict(Axis& a, float dt, float q)
    {
        const float q2 = q * q;
        a.p += a.v * dt;
        const float P00 = a.P00 + dt * (a.P01 + a.P10) + dt * dt * a.P11 + q2 * dt * dt * dt / 3.0f;
        const float P01 = a.P01 + dt * a.P11 + q2 * dt * dt * 0.5f;
        const float P10 = a.P10 + dt * a.P11 + q2 * dt * dt * 0.5f;
        const float P11 = a.P11 + q2 * dt;
        a.P00 = P00; a.P01 = P01; a.P10 = P10; a.P11 = P11;
    }

    // Position measurement z with variance r (H = [1 0]).
    void GPSTracking::UpdatePos(Axis& a, float z, float r)
    {
        const float S = a.P00 + r;
        if (S <= 0.0f) return;
        const float K0 = a.P00 / S, K1 = a.P10 / S, y = z - a.p;
        a.p += K0 * y;
        a.v += K1 * y;
        const float P00 = (1.0f - K0) * a.P00, P01 = (1.0f - K0) * a.P01;
        const float P10 = a.P10 - K1 * a.P00, P11 = a.P11 - K1 * a.P01;
        a.P00 = P00; a.P01 = P01; a.P10 = P10; a.P11 = P11;
    }

    // Velocity measurement z with variance r (H = [0 1]): receivers measure speed from Doppler, far better than differencing.
    void GPSTracking::UpdateVel(Axis& a, float z, float r)
    {
        const float S = a.P11 + r;
        if (S <= 0.0f) return;
        const float K0 = a.P01 / S, K1 = a.P11 / S, y = z - a.v;
        a.p += K0 * y;
        a.v += K1 * y;
        const float P00 = a.P00 - K0 * a.P10, P01 = a.P01 - K0 * a.P11;
        const float P10 = (1.0f - K1) * a.P10, P11 = (1.0f - K1) * a.P11;
        a.P00 = P00; a.P01 = P01; a.P10 = P10; a.P11 = P11;
    }

    void GPSTracking::PushFix(const GpsFix& fix, double now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ApplyFixLocked(fix, now);
    }

    void GPSTracking::FeedNmea(const char* data, size_t n, double now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_nmeaOut.clear();
        m_nmea.Feed(data, n, m_nmeaOut);
        for (const GpsFix& f : m_nmeaOut) ApplyFixLocked(f, now);
    }

    void GPSTracking::ApplyFixLocked(const GpsFix& fix, double now)
    {
        if (!std::isfinite(fix.lat) || !std::isfinite(fix.lon) || std::fabs(fix.lat) > 90.0 || std::fabs(fix.lon) > 180.0) return;
        if (!m_proj.valid) m_proj.SetOrigin(fix.lat, fix.lon);
        float e, n;
        m_proj.ToLocal(fix.lat, fix.lon, e, n);

        // Measurement uncertainty: the receiver's own figure, else HDOP x UERE, refined by the fix quality.
        float sigma = fix.accuracyM;
        if (sigma <= 0.0f)
        {
            sigma = fix.hdop > 0.0f ? fix.hdop * m_set.uere : 2.5f * m_set.uere;
            if (fix.quality == FixQuality::RtkFixed)      sigma = 0.05f;
            else if (fix.quality == FixQuality::RtkFloat) sigma = 0.5f;
            else if (fix.quality == FixQuality::Dgps)     sigma *= 0.5f;
        }
        sigma = (std::max)(sigma, 0.01f);
        const float r = sigma * sigma;
        const float q = m_set.processNoise;

        const bool haveVel = fix.hasSpeed && fix.hasCourse;
        const float ve = haveVel ? fix.speedMps * static_cast<float>(std::sin(fix.courseDeg * kDeg)) : 0.0f;
        const float vn = haveVel ? fix.speedMps * static_cast<float>(std::cos(fix.courseDeg * kDeg)) : 0.0f;

        const double dt = now - m_lastFixTime;
        bool restart = !m_hasFilter || dt < 0.0 || dt > m_set.resetGapSeconds;
        if (!restart)
        {
            const float step = static_cast<float>((std::max)(dt, 1e-3));
            Predict(m_e, step, q);
            Predict(m_n, step, q);
            const float jx = e - m_e.p, jz = n - m_n.p;
            restart = std::sqrt(jx * jx + jz * jz) > (std::max)(m_set.resetJumpMetres, 6.0f * sigma);
        }
        if (restart)
        {
            // Fresh start at the measurement; velocity from the receiver when it has one, else unknown (wide variance).
            m_e = Axis(); m_n = Axis();
            m_e.p = e; m_n.p = n;
            m_e.v = ve; m_n.v = vn;
            m_e.P00 = m_n.P00 = r;
            m_e.P11 = m_n.P11 = haveVel ? 0.25f : 25.0f;
            m_hasFilter = true;
            m_prevE = e; m_prevN = n;
        }
        else
        {
            UpdatePos(m_e, e, r);
            UpdatePos(m_n, n, r);
            if (haveVel) { UpdateVel(m_e, ve, 0.09f); UpdateVel(m_n, vn, 0.09f); }
        }
        m_lastFixTime = now;

        GpsState& s = m_state;
        s.valid = true;
        s.east = m_e.p; s.north = m_n.p;
        m_proj.ToGeo(s.east, s.north, s.lat, s.lon);
        s.velEast = m_e.v; s.velNorth = m_n.v;
        s.speedMps = std::sqrt(s.velEast * s.velEast + s.velNorth * s.velNorth);
        if (s.speedMps > m_set.stationarySpeed)
        {
            float h = static_cast<float>(std::atan2(s.velEast, s.velNorth) / kDeg);
            if (h < 0.0f) h += 360.0f;
            m_heading = h;
            // Odometer: filtered movement only (GPS jitter while standing still never accumulates).
            const float dx = s.east - m_prevE, dz = s.north - m_prevN;
            s.odometerM += std::sqrt(dx * dx + dz * dz);
        }
        else if (fix.hasCourse && fix.hasSpeed && fix.speedMps > m_set.stationarySpeed) m_heading = fix.courseDeg;
        m_prevE = s.east; m_prevN = s.north;
        s.headingDeg = m_heading;
        s.accuracyM  = std::sqrt((std::max)(m_e.P00, m_n.P00));
        if (fix.hasAltitude) s.altitude = fix.altitude;
        s.satellites = fix.satellites;
        s.quality    = fix.quality;
        s.source     = fix.source;
        s.utcSeconds = fix.utcSeconds;
        ++s.fixCount;
        AppendTrackLocked(now);
    }

    void GPSTracking::AppendTrackLocked(double now)
    {
        const GpsState& s = m_state;
        const float dx = s.east - m_lastTrackE, dz = s.north - m_lastTrackN;
        if (m_trackCount > 0 && now - m_lastTrackTime < m_set.trackSpacingSeconds && dx * dx + dz * dz < m_set.trackSpacingMetres * m_set.trackSpacingMetres)
            return;
        TrackPoint& tp = m_track[m_trackHead];
        tp.lat = s.lat; tp.lon = s.lon; tp.east = s.east; tp.north = s.north;
        tp.altitude = s.altitude; tp.speedMps = s.speedMps; tp.time = s.utcSeconds >= 0.0 ? s.utcSeconds : now;
        m_trackHead = (m_trackHead + 1) % m_track.size();
        if (m_trackCount < m_track.size()) ++m_trackCount;
        m_lastTrackTime = now;
        m_lastTrackE = s.east; m_lastTrackN = s.north;
    }

    bool GPSTracking::GetState(double now, GpsState& out) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        out = m_state;
        if (!m_state.valid) return false;
        const double age = now - m_lastFixTime;
        out.fixAge = static_cast<float>(age);
        // Dead reckoning to the frame time, capped: beyond maxPredictSeconds the marker waits rather than drifting off.
        const float t = static_cast<float>((std::min)((std::max)(age, 0.0), static_cast<double>(m_set.maxPredictSeconds)));
        out.predEast  = m_state.east + m_state.velEast * t;
        out.predNorth = m_state.north + m_state.velNorth * t;
        m_proj.ToGeo(out.predEast, out.predNorth, out.predLat, out.predLon);
        return true;
    }

    void GPSTracking::GetTrack(std::vector<TrackPoint>& out) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        out.clear();
        out.reserve(m_trackCount);
        const size_t cap = m_track.size();
        const size_t first = (m_trackHead + cap - m_trackCount) % cap;
        for (size_t i = 0; i < m_trackCount; ++i) out.push_back(m_track[(first + i) % cap]);
    }

    // ---- GPX playback ------------------------------------------------------------------------------------------------------------
    bool GPSTracking::LoadGpx(const std::string& path)
    {
        GpxData data;
        std::string err;
        if (!LoadGpxFile(path, data, &err)) { std::lock_guard<std::mutex> lock(m_mutex); m_error = err; return false; }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_gpx = std::move(data);
        m_playing = false;
        return true;
    }

    bool GPSTracking::LoadGpxFromMemory(const uint8_t* data, size_t size)
    {
        GpxData gpx;
        std::string err;
        if (!LoadGpxMemory(data, size, gpx, &err)) { std::lock_guard<std::mutex> lock(m_mutex); m_error = err; return false; }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_gpx = std::move(gpx);
        m_playing = false;
        return true;
    }

    bool GPSTracking::SetTrack(const std::vector<GpxPoint>& track, const std::vector<GpxPoint>& waypoints, const std::vector<std::string>& waypointNames)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (track.size() < 2) { m_error = "a track needs at least two points"; return false; }
        m_gpx.track = track;
        m_gpx.waypoints = waypoints;
        m_gpx.waypointNames = waypointNames;
        m_playing = false;                                           // StartPlayback() begins the replay
        return true;
    }

    void GPSTracking::StartPlayback(double now, float speed, bool loop)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::vector<GpxPoint>& tr = m_gpx.track;
        if (tr.size() < 2) { m_error = "GPX playback needs at least two track points"; m_playing = false; return; }
        // Per-point times from the file (made monotonic), or 1 s apart when the track has none.
        bool timed = true;
        for (const GpxPoint& p : tr) if (p.time < 0.0) { timed = false; break; }
        m_playTimes.resize(tr.size());
        for (size_t i = 0; i < tr.size(); ++i)
        {
            m_playTimes[i] = timed ? tr[i].time - tr[0].time : static_cast<double>(i);
            if (i > 0 && m_playTimes[i] < m_playTimes[i - 1]) m_playTimes[i] = m_playTimes[i - 1];
        }
        if (m_playTimes.back() <= 0.0) for (size_t i = 0; i < tr.size(); ++i) m_playTimes[i] = static_cast<double>(i);
        m_playing = true;
        m_loop = loop;
        m_speed = speed > 0.0f ? speed : 1.0f;
        m_playStart = now;
        m_playClock = 0.0;
        m_lastPlayNow = now;
        m_lastPlayFix = -1e30;
        m_playSeg = 0;
        m_hasFilter = false;
    }

    void GPSTracking::StopPlayback()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_playing = false;
    }

    bool GPSTracking::IsPlaying() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_playing;
    }

    void GPSTracking::Update(double now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_playing) return;
        const double dtReal = (std::max)(0.0, now - m_lastPlayNow);
        m_lastPlayNow = now;
        m_playClock += dtReal * m_speed;
        const double total = m_playTimes.back();
        if (m_playClock >= total)
        {
            if (!m_loop) { m_playing = false; return; }
            m_playClock = std::fmod(m_playClock, total);
            m_playSeg = 0;
            m_hasFilter = false;                                            // the jump back to the start is not motion
        }
        // Real receivers report at 1-10 Hz: synthesise fixes at playbackRateHz so the filter and prediction behave as live.
        const double period = 1.0 / static_cast<double>((std::max)(0.5f, m_set.playbackRateHz));
        if (now - m_lastPlayFix < period) return;
        m_lastPlayFix = now;

        const std::vector<GpxPoint>& tr = m_gpx.track;
        while (m_playSeg + 2 < tr.size() && m_playTimes[m_playSeg + 1] <= m_playClock) ++m_playSeg;
        const GpxPoint& a = tr[m_playSeg];
        const GpxPoint& b = tr[m_playSeg + 1];
        const double segT = m_playTimes[m_playSeg + 1] - m_playTimes[m_playSeg];
        const double u = segT > 0.0 ? (std::min)(1.0, (std::max)(0.0, (m_playClock - m_playTimes[m_playSeg]) / segT)) : 1.0;

        GpsFix fix;
        fix.lat = a.lat + (b.lat - a.lat) * u;
        fix.lon = a.lon + (b.lon - a.lon) * u;
        if (a.hasEle && b.hasEle) { fix.altitude = static_cast<float>(a.ele + (b.ele - a.ele) * u); fix.hasAltitude = true; }
        if (segT > 0.0)
        {
            // Speed as seen on the caller's clock (recording speed x playback multiplier), so the filter's velocity matches how
            // fast the fixes actually move and the dead-reckoned marker neither lags nor overshoots.
            fix.speedMps  = static_cast<float>(HaversineMetres(a.lat, a.lon, b.lat, b.lon) / segT) * m_speed;
            fix.courseDeg = static_cast<float>(InitialBearingDeg(a.lat, a.lon, b.lat, b.lon));
            fix.hasSpeed = fix.hasCourse = true;
        }
        fix.accuracyM = 1.0f;
        fix.quality = FixQuality::Simulated;
        fix.source = FixSource::GpxPlayback;
        fix.utcSeconds = a.time >= 0.0 ? a.time + segT * u : -1.0;
        ApplyFixLocked(fix, now);
    }
}
