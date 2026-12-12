// ================================================================================================
//  GPSTracking.h  -  GPS position tracking for real-time maps (NMEA receivers, platform location services, GPX playback)
//
//  STANDALONE ENGINE MODULE
//    Depends on the C++17 standard library, plus the engine's XMLParser in GPSTracking.cpp (GPX files).  No renderer, no game
//    code and no platform location API inside: the platform layer (Android LocationManager, Windows.Devices.Geolocation,
//    CoreLocation, gpsd on Linux) simply calls PushFix(), and serial / Bluetooth receivers feed their raw bytes to FeedNmea().
//    The Master CPGE project can use these files unchanged.
//
//  WHAT IT DOES
//    * Decodes NMEA 0183 streams (GGA, RMC, GLL, VTG, GSA from any talker: GP, GN, GL, GA, GB, BD, GQ) with checksum checking.
//    * Accepts ready-made fixes from OS location services.
//    * Loads GPX tracks / routes / waypoints and plays them back in real time (testing, demos, replays) at any speed.
//    * Smooths the noisy fixes with a constant-velocity Kalman filter in local metres and derives speed and heading.
//    * Predicts the position to the current frame time (dead reckoning, capped) so a map marker glides at 60 fps between
//      1-10 Hz fixes instead of jumping.
//    * Keeps a fixed-size track history (ring buffer: no allocation after start-up) and an odometer.
//    * Geodesy helpers: haversine distance, bearing, destination point.
//
//  COORDINATES
//    Local metres about an origin: east, north (and altitude in metres above sea level).  The projection is identical to
//    CPGEOsm::LocalProjection (OSMImporter.h).  To overlay GPS on an imported map:
//        tracker.SetOrigin(world.projection.OriginLat, world.projection.OriginLon);
//    then state.east / state.north are directly the map's x / z.  If no origin is set, the first fix becomes the origin.
//
//  THREADING
//    PushFix / FeedNmea / Update / GetState / GetTrack may be called from different threads (a serial reader thread, the game
//    thread, the render thread): all state is behind one mutex, held only for a few microseconds per call.  Callers pass their
//    own monotonic clock in seconds (`now`), so the module never reads a clock itself (deterministic and testable).
//
//  USAGE
//      CPGEGps::GPSTracking gps;
//      gps.SetOrigin(world.projection.OriginLat, world.projection.OriginLon);
//      gps.FeedNmea(bytes, count, now);                 // or gps.PushFix(fixFromOS, now), or gps.LoadGpx(...) + StartPlayback()
//      gps.Update(now);                                 // once a frame (drives GPX playback)
//      CPGEGps::GpsState s;
//      if (gps.GetState(now, s)) DrawMarker(s.predEast, s.predNorth, s.headingDeg);
// ================================================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace CPGEGps
{
    enum class FixQuality : uint8_t { NoFix = 0, Gps = 1, Dgps = 2, Pps = 3, RtkFixed = 4, RtkFloat = 5, Estimated = 6, Manual = 7, Simulated = 8 };
    enum class FixSource  : uint8_t { Nmea = 0, Platform, GpxPlayback, Manual };

    // One position report.  Fill what you have; the has... flags say which optional fields are valid.
    struct GpsFix
    {
        double     lat = 0.0, lon = 0.0;              // WGS84 degrees
        float      altitude   = 0.0f;  bool hasAltitude = false;   // metres above mean sea level
        float      speedMps   = 0.0f;  bool hasSpeed    = false;   // ground speed from the receiver (Doppler: better than differencing)
        float      courseDeg  = 0.0f;  bool hasCourse   = false;   // true course over ground, 0 = north, 90 = east
        float      accuracyM  = 0.0f;                 // horizontal 1-sigma metres (0 = unknown: estimated from HDOP / quality)
        float      hdop       = 0.0f;
        int        satellites = 0;
        FixQuality quality    = FixQuality::Gps;
        FixSource  source     = FixSource::Platform;
        double     utcSeconds = -1.0;                 // seconds since 1970-01-01 UTC when known (RMC date + time, GPX time), else < 0
    };

    struct TrackPoint { double lat, lon; float east, north, altitude, speedMps; double time; };

    // Smoothed state at a moment in time.
    struct GpsState
    {
        bool       valid      = false;
        double     lat = 0.0, lon = 0.0;              // filtered position (at the last fix)
        float      east = 0.0f, north = 0.0f;         // same, local metres
        float      predEast = 0.0f, predNorth = 0.0f; // predicted to the time asked for in GetState (use this for drawing)
        double     predLat = 0.0, predLon = 0.0;
        float      altitude   = 0.0f;
        float      velEast = 0.0f, velNorth = 0.0f;   // m/s
        float      speedMps   = 0.0f;
        float      headingDeg = 0.0f;                 // direction of travel (held while stationary)
        float      accuracyM  = 0.0f;                 // filter's 1-sigma position uncertainty
        float      fixAge     = 0.0f;                 // seconds since the last fix (stale above a few seconds)
        int        satellites = 0;
        FixQuality quality    = FixQuality::NoFix;
        FixSource  source     = FixSource::Platform;
        double     utcSeconds = -1.0;
        double     odometerM  = 0.0;                  // distance travelled since Reset (filtered positions, jitter ignored)
        uint32_t   fixCount   = 0;
    };

    struct TrackingSettings
    {
        float  processNoise       = 1.5f;     // m/s^2: how quickly the filter believes velocity can change (vehicles ~1-3, walkers ~0.5)
        float  uere               = 4.0f;     // metres per unit of HDOP when the receiver reports no accuracy
        float  maxPredictSeconds  = 2.0f;     // dead reckoning beyond this is not trusted: the marker waits for the next fix
        float  resetJumpMetres    = 250.0f;   // a fix this far from the prediction restarts the filter (tunnel exit, new GPX)
        float  resetGapSeconds    = 15.0f;    // ... as does a gap this long
        float  stationarySpeed    = 0.4f;     // below this the heading is held and the odometer does not advance
        float  trackSpacingMetres = 2.0f;     // a history point is kept every this many metres (or every trackSpacingSeconds)
        float  trackSpacingSeconds = 5.0f;
        size_t trackCapacity      = 8192;     // history ring size (allocated once)
        float  playbackRateHz     = 5.0f;     // fixes synthesised per second during GPX playback
    };

    // ---- geodesy (spherical Earth for distances / bearings; ellipsoidal series for the local projection) -----------------------
    constexpr double kEarthRadiusM = 6371008.8;                       // IUGG mean radius
    double HaversineMetres(double lat1, double lon1, double lat2, double lon2);
    double InitialBearingDeg(double lat1, double lon1, double lat2, double lon2);
    void   DestinationPoint(double lat, double lon, double bearingDeg, double distanceM, double& outLat, double& outLon);

    // Equirectangular tangent plane, numerically identical to CPGEOsm::LocalProjection.
    struct GeoProjection
    {
        double OriginLat = 0.0, OriginLon = 0.0;
        double MetresPerDegLat = 111320.0, MetresPerDegLon = 111320.0;
        bool   valid = false;

        void SetOrigin(double lat, double lon);
        void ToLocal(double lat, double lon, float& east, float& north) const;
        void ToGeo(float east, float north, double& lat, double& lon) const;
    };

    // ---- NMEA 0183 ------------------------------------------------------------------------------------------------------------
    // Incremental decoder: feed any chunk of bytes (partial sentences are kept until the line ends).  At most one fix is produced
    // per receiver epoch (the GGA / RMC / GLL of the same second merge, carrying the latest altitude, satellites, speed, course).
    class NmeaDecoder
    {
    public:
        // Returns the number of fixes written to `out` (appended).
        size_t Feed(const char* data, size_t n, std::vector<GpsFix>& out);
        void   Reset();

        uint32_t SentencesOk()  const { return m_ok; }
        uint32_t ChecksumErrors() const { return m_badChecksum; }

    private:
        void Sentence(const char* s, size_t n, std::vector<GpsFix>& out);

        char     m_line[128] = {};        // NMEA sentences are at most 82 characters; longer lines are discarded
        size_t   m_len = 0;
        bool     m_overflow = false;
        GpsFix   m_acc;                   // fields gathered for the current epoch
        double   m_epochTime = -1.0;      // time of day (s) of m_acc
        double   m_lastEmitTime = -2.0;
        int      m_dateDays = -1;         // days since 1970 from the last RMC date
        uint32_t m_ok = 0, m_badChecksum = 0;
    };

    // ---- GPX ------------------------------------------------------------------------------------------------------------------
    struct GpxPoint { double lat = 0.0, lon = 0.0; float ele = 0.0f; bool hasEle = false; double time = -1.0; };   // time: UTC epoch s

    struct GpxData
    {
        std::vector<GpxPoint> track;       // every <trkpt> of every <trkseg> in order, else the <rtept> route
        std::vector<GpxPoint> waypoints;   // <wpt>
        std::vector<std::string> waypointNames;
    };

    // Parses GPX 1.0 / 1.1 with the engine XMLParser (SAX: no DOM is built).  Returns false and fills `error` on failure.
    bool LoadGpxFile(const std::string& path, GpxData& out, std::string* error = nullptr);
    bool LoadGpxMemory(const uint8_t* data, size_t size, GpxData& out, std::string* error = nullptr);
    // ISO 8601 "2026-12-06T10:15:30Z" / "+10:00" / fractional seconds -> seconds since 1970 UTC (-1 when unparseable).
    double ParseIso8601(const std::string& s);

    // ---- tracker --------------------------------------------------------------------------------------------------------------
    class GPSTracking
    {
    public:
        explicit GPSTracking(const TrackingSettings& settings = TrackingSettings());

        void SetSettings(const TrackingSettings& s);
        // Origin of the local frame (normally the imported map's origin).  Changing it re-projects nothing already in the history.
        void SetOrigin(double lat, double lon);
        bool GetOrigin(double& lat, double& lon) const;

        // Clears the filter, history, odometer and decoder (keeps the origin and settings).
        void Reset();

        // Inputs.  `now` is the caller's monotonic clock in seconds.
        void PushFix(const GpsFix& fix, double now);
        void FeedNmea(const char* data, size_t n, double now);

        // GPX playback: replays the loaded track along its own timestamps (1 s spacing where it has none).
        bool LoadGpx(const std::string& path);
        bool LoadGpxFromMemory(const uint8_t* data, size_t size);
        // Replaces the playback track with already-parsed points (waypoints optional).  Use it for every GPS format OSMImporter reads
        // (GPX, NMEA logs, KML tracks, OziExplorer .wpt, RTKLIB .pos): see SetTrackFromSamples.
        bool SetTrack(const std::vector<GpxPoint>& track, const std::vector<GpxPoint>& waypoints = std::vector<GpxPoint>(),
                      const std::vector<std::string>& waypointNames = std::vector<std::string>());
        // Same from any container of structs with lat / lon / ele / hasEle / time members, e.g. CPGEOsm::OSMImporter::Tracks()[i].samples
        // (TrackSample).  No dependency on OSMImporter.h: this header stays standalone.
        template <class SampleVector>
        bool SetTrackFromSamples(const SampleVector& samples)
        {
            std::vector<GpxPoint> pts;
            pts.reserve(samples.size());
            for (const auto& s : samples) { GpxPoint p; p.lat = s.lat; p.lon = s.lon; p.ele = s.ele; p.hasEle = s.hasEle; p.time = s.time; pts.push_back(p); }
            return SetTrack(pts);
        }
        void StartPlayback(double now, float speed = 1.0f, bool loop = true);
        void StopPlayback();
        bool IsPlaying() const;
        const GpxData& Gpx() const { return m_gpx; }               // read on the loading thread only (not mutex-guarded)

        // Advances GPX playback (call once a frame; cheap when nothing plays).
        void Update(double now);

        // Smoothed state; the pred... fields are extrapolated to `now`.  Returns false before the first fix.
        bool GetState(double now, GpsState& out) const;
        // Copies the history oldest-first into `out` (reuse the vector to avoid allocation).
        void GetTrack(std::vector<TrackPoint>& out) const;

        const std::string& LastError() const { return m_error; }

    private:
        // 1D constant-velocity Kalman filter (one per axis).
        struct Axis { float p = 0.0f, v = 0.0f, P00 = 0.0f, P01 = 0.0f, P10 = 0.0f, P11 = 0.0f; };
        static void Predict(Axis& a, float dt, float q);
        static void UpdatePos(Axis& a, float z, float r);
        static void UpdateVel(Axis& a, float z, float r);

        void ApplyFixLocked(const GpsFix& fix, double now);
        void AppendTrackLocked(double now);

        TrackingSettings      m_set;
        mutable std::mutex    m_mutex;
        GeoProjection         m_proj;
        NmeaDecoder           m_nmea;
        std::vector<GpsFix>   m_nmeaOut;                  // scratch for FeedNmea (reused)

        Axis                  m_e, m_n;
        bool                  m_hasFilter = false;
        double                m_lastFixTime = 0.0;        // caller clock
        GpsState              m_state;
        float                 m_heading = 0.0f;
        float                 m_prevE = 0.0f, m_prevN = 0.0f;

        std::vector<TrackPoint> m_track;                  // ring buffer
        size_t                m_trackHead = 0, m_trackCount = 0;
        double                m_lastTrackTime = -1e30;
        float                 m_lastTrackE = 0.0f, m_lastTrackN = 0.0f;

        GpxData               m_gpx;
        bool                  m_playing = false, m_loop = true;
        float                 m_speed = 1.0f;
        double                m_playStart = 0.0, m_playClock = 0.0, m_lastPlayNow = 0.0, m_lastPlayFix = -1e30;
        size_t                m_playSeg = 0;
        std::vector<double>   m_playTimes;                // per track point, seconds from the start of the track

        std::string           m_error;
    };
}
