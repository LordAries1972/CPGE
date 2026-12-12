# GPSTracking — GPS Position Tracking

`GPSTracking.h / .cpp` track a GPS position for real-time maps. Inputs can be NMEA 0183 receivers (serial, USB,
Bluetooth), the operating system's location service, or GPX playback. It smooths the fixes, derives speed and
heading, predicts the position to each frame, and keeps a track history.

**Standalone:** C++17 standard library + the engine's `XMLParser` (GPX). It contains no platform location API: the
platform layer calls `PushFix`. The Master CPGE project can use it unchanged.

## Coordinates

Local metres (`east`, `north`) about an origin, using the same WGS84 series as `CPGEOsm::LocalProjection`.
To overlay on an imported OSM map:

```cpp
gps.SetOrigin(world.projection.OriginLat, world.projection.OriginLon);   // state.east/north == map x/z
```

If no origin is set, the first fix becomes the origin.

## Feeding fixes

```cpp
#include "GPSTracking.h"

CPGEGps::GPSTracking gps;                                   // TrackingSettings defaults suit vehicles

// 1. NMEA bytes from a receiver (any chunking; GGA, RMC, GLL, VTG, GSA from any talker; checksums verified)
gps.FeedNmea(buffer, bytesRead, nowSeconds);

// 2. A fix from the OS (Android LocationManager, Windows.Devices.Geolocation, CoreLocation, gpsd ...)
CPGEGps::GpsFix f;
f.lat = lat; f.lon = lon;
f.altitude = alt;          f.hasAltitude = true;
f.speedMps = speed;        f.hasSpeed = true;
f.courseDeg = bearing;     f.hasCourse = true;
f.accuracyM = horizontalAccuracy;
gps.PushFix(f, nowSeconds);

// 3. GPX playback (testing, demos, replays)
if (gps.LoadGpx("Assets/Maps/drive.gpx")) gps.StartPlayback(nowSeconds, 4.0f /*x speed*/, true /*loop*/);
```

`now` is your monotonic clock in seconds. The module never reads a clock, so it is deterministic and replayable.

## Per frame

```cpp
gps.Update(now);                                            // drives GPX playback only
CPGEGps::GpsState s;
if (gps.GetState(now, s) && s.fixAge < 5.0f)
{
    // s.predEast / s.predNorth : position extrapolated to `now` (smooth 60 fps marker between 1-10 Hz fixes)
    // s.headingDeg, s.speedMps, s.accuracyM, s.altitude, s.odometerM, s.satellites, s.quality
}
std::vector<CPGEGps::TrackPoint> trail;                     // reuse to avoid allocation
gps.GetTrack(trail);                                        // oldest first
```

Draw it on the OSM map with `CPGEOsm::DrawPositionMarker2D(...)`, or snap it to roads with `world.SnapToLine(...)`.

## Filtering

* Constant-velocity Kalman filter per axis. Measurement noise comes from the receiver accuracy, else HDOP × UERE,
  refined by fix quality (RTK fixed 5 cm, RTK float 50 cm, DGPS half).
* Receiver Doppler speed and course (RMC / VTG / OS) also update the velocity, which beats differencing positions.
* The filter restarts after a jump larger than `resetJumpMetres` (e.g. leaving a tunnel) or a gap longer than `resetGapSeconds`.
* Heading is held while slower than `stationarySpeed`; the odometer only counts filtered movement, so jitter never accumulates.
* Prediction is capped at `maxPredictSeconds`, so a lost signal does not let the marker drift away.

## Threading

Every public call takes one internal mutex for a few microseconds. A serial-reader thread can call `FeedNmea` while the
game thread calls `Update` and the render thread calls `GetState`.

## Utilities

```cpp
double d = CPGEGps::HaversineMetres(lat1, lon1, lat2, lon2);
double b = CPGEGps::InitialBearingDeg(lat1, lon1, lat2, lon2);
CPGEGps::DestinationPoint(lat, lon, bearingDeg, metres, outLat, outLon);
double t = CPGEGps::ParseIso8601("2026-12-06T10:15:30+10:00");      // UTC epoch seconds
CPGEGps::GpxData gpx;  CPGEGps::LoadGpxFile("track.gpx", gpx);      // tracks, routes, waypoints (XMLParser SAX)
```

## Tracks from JOSM / QGIS exports

`OSMImporter` reads every GPS format JOSM build 19700 and QGIS 4.4 write: GPX, NMEA logs (`.nmea .nme .log`), KML / KMZ (`gx:Track`),
OziExplorer `.wpt` and RTKLIB `.pos`. It keeps the timed samples in `importer.Tracks()`; hand one to the tracker and replay it:

```cpp
CPGEOsm::OSMImporter importer;
importer.AddFile("Export/ride.nmea");                              // or .gpx / .kml / .pos ...
importer.AddFile("Export/city.gpkg");                              // the map the track is shown on
CPGEOsm::OSMWorld world;  importer.BuildWorld(CPGEOsm::ImportSettings(), world);

CPGEGps::GPSTracking gps;
gps.SetOrigin(world.projection.OriginLat, world.projection.OriginLon);      // the same frame as the map
gps.SetTrackFromSamples(importer.Tracks().front().samples);          // template: any container with lat/lon/ele/hasEle/time
gps.StartPlayback(now, 2.0f, true);                                  // 2x speed, looping
```

`SetTrack(std::vector<GpxPoint>, waypoints, names)` is the non-template form. The same track is also on the map as a
`LineClass::GpsTrack` line (`world.lines`), so it can be drawn under the moving marker. Samples without times are
replayed 1 s apart. NMEA logs use the RMC date when present (otherwise times are seconds of the day).

## Notes

* NMEA emits at most one fix per receiver epoch. Values from a sentence that arrives after the epoch's first position
  sentence (for example RMC speed after GGA) are applied with the next fix.
* RMC two-digit years are read as 2000–2099.
* GPX playback synthesises fixes at `playbackRateHz`. Reported speed is recording speed × playback multiplier, so
  prediction matches what is on screen.
