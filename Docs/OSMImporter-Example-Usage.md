# OSMImporter — OpenStreetMap Terrain Import

`OSMImporter.h / .cpp` turn OpenStreetMap data into a renderable vector world: terrain (mountains, hills, flattened
lakes, sea filled from coastlines), traced contours and isobaths, animated water, land-use ground colours, buildings with
realistic roofs, draped roads / rails / rivers, barriers, trees, 2D map lines and a road-snapping index for GPS. `OSMRenderBridge.h` (optional) shows that world with the engine's vector
renderers on every back end (DX11, DX12, OpenGL, Vulkan, Metal; Windows, Linux, Android, macOS, iOS).

**Standalone:** C++17 standard library + the engine's `XMLParser` only. No renderer, no game code, no zlib. The Master
CPGE project can take `OSMImporter.*`, `GPSTracking.*` and `OSMRenderBridge.h` unchanged.

## Files

| File | Role |
|---|---|
| `OSMImporter.h/.cpp` | Load (OSM XML / PBF / gzip / bzip2 / zip and every JOSM / QGIS export), classify, build `OSMWorld` |
| `OSMRenderBridge.h` | `OSMWorld` → `MyVectorRender` meshes (3D) and `Renderer` batched fills (2D map) |
| `GPSTracking.h/.cpp` | GPS fixes on the same local frame — see `GPSTracking-Example-Usage.md` |

## Supported input

| Format | Notes |
|---|---|
| `.osm` XML | API 0.6 schema, JOSM files (`action="delete"` dropped), Overpass output. Read with `XMLParser::ParseMemorySAX` (streamed, no DOM) |
| `.osm.pbf` | Raw and zlib blobs, DenseNodes and plain Nodes, Ways, Relations. Built-in inflate (no zlib) |
| `.osm.gz`, `.osm.pbf.gz` | gzip unwrapped by the built-in inflate |
| `.osm.bz2`, `.osm.zip` | Built-in bzip2 / zip readers (JOSM "save as" archives) |
| `.osm.xz`, LZMA/LZ4/ZSTD PBF, history files | **Not supported** — convert once with OSGeo4W: `osmium cat in.osm.xz -o out.osm.pbf` |
| JOSM / QGIS exports | Everything else JOSM build 19700 and QGIS 4.4 write: see **Importing JOSM and QGIS exports** below |

The format is detected from the first bytes (the file name is only a hint for text formats), so renamed files still load.

## Classification rules (from OSGeo4W / GDAL `osmconf.ini`)

The rules come from the OSGeo4W install (`D:\OSGeo4W\apps\gdal\share\gdal\osmconf.ini`, GDAL's "OpenStreetMap XML and PBF" driver):

* **Closed ways that are polygons:** `aeroway, amenity, boundary, building, craft, geological, historic, landuse, leisure,
  military, natural, office, place, shop, sport, tourism`, `highway=platform`, `public_transport=platform`, plus
  `area=yes`, `building:part`, `waterway=riverbank|dock|boatyard`. `area=no` always means a line. `natural=coastline|cliff|ridge|arete|tree_row` stay lines.
* **z_order:** highway rank (motorway 9 … residential 3) +10 bridge, −10 tunnel, +5 railway, +10 × layer.
* **Multipolygons:** `type=multipolygon` relations are assembled by joining member ways end to end (outer / inner roles);
  old-style relations that keep their tags on the outer way are handled. `type=building` outlines are not extruded (their parts are).

| OSM | Becomes |
|---|---|
| `building=*`, `building:part=*` | Extruded building: `height` > `building:levels` × levelHeight > type default; `min_height` / `building:min_level`; roof from `roof:shape` (see Roofs); `building:colour`, `roof:colour`, `roof:material` |
| `landuse`, `natural`, `leisure`, `amenity=parking`, `aeroway`, water areas | Ground class painted onto the terrain grid (priority order; water wins) |
| `highway`, `railway`, `waterway`, `aeroway=runway/taxiway` | Draped ribbons (width from `width`, `lanes` or class default); `bridge` decks span straight with a layer hump; tunnels skipped unless `includeTunnels` |
| `barrier=wall/fence/hedge/city_wall/retaining_wall` | Thin double-sided walls |
| `natural=peak/volcano/hill` + `ele` | Mountain / hill shape around the summit (OSM has no DEM) |
| `contour=*` + `ele`, `natural=saddle`, survey points | Elevation constraints, spread harmonically over the terrain |
| `contour=depth` + `depth` (or negative `ele`), `seamark:type=sounding` + `depth` / `seamark:sounding` | Seabed constraints (negative elevations) |
| `natural=coastline` | Sea fill: land on the left of the way, sea on the right (see Sea) |
| `natural=water`, `landuse=reservoir` … | Terrain flattened to the lowest height inside |
| `natural=tree`, `natural=tree_row`, forests / orchards | Tree instances (scattered deterministically in forests, capped by `maxTrees`) |
| `place=*`, named POIs | `MapPoint` labels |
| `boundary=administrative` (admin_level ≤ 8), `power=line`, coastline, ridges, cliffs | Map-only lines |

## Importing JOSM and QGIS exports

`OSMImporter::AddFile` merges **any number of files** into one map: a JOSM session, a QGIS project, a folder of QGIS
layers, extra GPS logs, imagery and elevation rasters. Everything that is not already OpenStreetMap data is converted
into OSM nodes / ways / relations with OSM tags, so roads, buildings (with roofs), land use, water, contours and trees
are built by the same pipeline as a real `.osm` file. Formats were taken from JOSM build 19700 (its importers) and QGIS 4.4 / GDAL 3.13.

```cpp
CPGEOsm::OSMImporter importer;

importer.AddFile("Export/area.osm.bz2");                 // JOSM: OSM data (bz2 / gz / zip / pbf / xml / osc)
importer.AddFile("Export/track.gpx");                    // JOSM: GPS trace + waypoints
importer.AddFile("Export/roads.shp");                    // QGIS: shapefile (.dbf .prj .cpg beside it)
importer.AddFile("Export/city.gpkg");                    // QGIS: GeoPackage (every feature table, tile tables as imagery)
importer.AddFile("Export/dem.tif");                      // QGIS: GeoTIFF elevation -> terrain heights
importer.AddFile("Export/ortho.tif");                    // QGIS: GeoTIFF imagery -> map texture
for (const std::string& m : importer.Messages()) log(m); // skipped layers, unsupported CRS, missing .dbf ...

CPGEOsm::ImportSettings s;
CPGEOsm::OSMWorld world;
importer.BuildWorld(s, world);                           // vectors + DEM + imagery + GPS traces in one world
```

* `LoadFile` / `LoadFromMemory` still **replace** everything; `AddFile` / `AddFromMemory` / `AddFolder` **add**.
  `Clear()` forgets data, rasters, tracks and messages. Ids of different files never collide; an OSM element with the
  same id in a later file replaces the earlier one (JOSM "new" negative ids are kept apart per file).
* Every call returns `false` and appends a line to `Messages()` when a file cannot be used; the others still load.
* `OSMImporter::SupportedFormats()` returns the table below as text for an Open dialog.

### JOSM (build 19700)

| File | How it is imported |
|---|---|
| `.osm`, `.xml`, `.osm.gz`, `.osm.bz2`, `.osm.zip`, `.osm.pbf` | OSM data (fast path when it is the first file). `.osm.xz` is **not** supported |
| `.osc` | OsmChange: created / modified elements are added, everything inside `<delete>` is dropped |
| `.json` | OSM JSON / Overpass `out json` (nodes, ways, relations; `out geom` coordinates are used) |
| `.geojson` | GeoJSON, see below |
| `.gpx` | Tracks, routes and waypoints: a magenta `GpsTrack` map line per segment, waypoint `MapPoint`s, and `Tracks()` for GPSTracking |
| `.nmea`, `.nme`, `.nma`, `.log` | NMEA 0183 logs (RMC, or GGA when there is no RMC) -> track |
| `.wpt` | OziExplorer waypoint files |
| `.pos` | RTKLIB solution files (UTC or GPST) -> track |
| `.jos`, `.joz` | Session: every layer file (OSM, GPX, GeoJSON ...) is loaded; hidden layers, imagery (WMS / TMS) and note layers are skipped with a message. `.joz` = zip with the layer files inside |

### QGIS 4.4 / GDAL 3.13

| File | How it is imported |
|---|---|
| `.shp` (+ `.dbf .prj .cpg`) | Points, lines, polygons (+Z / M variants, MultiPoint). Clockwise rings are outer, counter-clockwise rings are holes. Attributes from the `.dbf` (UTF-8 or Latin-1 / Windows-1252). Also works from a `.zip` |
| `.gpkg` | Every feature table (`gpkg_contents`) and tile table (the best zoom that fits in 24 M pixels becomes one image). Restrict with `SourceOptions::layerName` |
| `.geojson`, `.json`, `.geojsonl` | FeatureCollection / Feature / bare geometry / GeoJSON sequence. `crs` member honoured (`urn:ogc:def:crs:EPSG::3857` ...) |
| `.kml`, `.kmz` | Placemarks (point / line / polygon with holes), `ExtendedData`, `gx:Track` (timed GPS track), `GroundOverlay` (image + LatLonBox) |
| `.csv`, `.tsv`, `.txt` | Delimiter auto-detected. Columns `lon/lng/longitude/x` + `lat/latitude/y`, or a `WKT` / `geom` / `geometry` column |
| `.wkt` | One WKT geometry per line |
| `.tif`, `.tiff` | GeoTIFF: strips or tiles; none / LZW / deflate / PackBits; 8-bit RGB(A) / gray / palette imagery; 16 / 32 / 64-bit single band = **DEM** (GDAL_NODATA honoured). Georeferencing from tie points + pixel scale, `ModelTransformation`, or a `.tfw` |
| `.png`, `.jpg`, `.jpeg` | Imagery **plus a world file** (`.pgw .pngw .jgw .jpgw .jpegw .wld`). The CRS comes from `.prj`, GDAL `.aux.xml`, `SourceOptions::crs`, or the numbers looking like degrees |
| `.asc` | ESRI ASCII grid (DEM) |
| `.hgt` | SRTM tile (keep the `N35E138.hgt` name) (DEM) |
| `.qgs`, `.qgz` | Project: every visible **file** layer (`ogr` / `gdal` / `delimitedtext` providers). Relative paths are resolved against the project file or the `.qgz` archive. WMS / XYZ / WFS / database / memory layers are skipped with a message. The QGIS layer name becomes the layer hint, so a layer called "Roads" is read as roads |

### Attribute mapping (shapefile, GeoPackage, GeoJSON, KML, CSV)

Foreign attributes become OSM tags in this order, so you rarely have to configure anything:

1. **OSM-style columns** (`highway`, `building`, `landuse`, `natural`, `name`, `height`, `building:levels`, `roof:shape` ...
   and GDAL's `other_tags` hstore) pass through unchanged. QuickOSM exports, `ogr2ogr` OSM conversions and Overpass GeoJSON
   (`properties.tags`) need no mapping.
2. **Geofabrik / OSM-extract shapefiles** (`fclass` column; layer names such as `gis_osm_roads_free_1`, `buildings`, `landuse`,
   `natural`, `water`, `waterways`, `railways`, `places`, `pois`, `transport`) map to the matching OSM tags.
3. **Layer-name rules** for generic data: a layer whose name contains `building / footprint`, `road / street / highway`,
   `rail / tram / metro`, `contour`, `bathy / depth`, `coast`, `water / lake / river / canal`, `landuse / landcover / forest`,
   `park`, `boundary / admin`, `peak / summit`, `place / city / town`, `power`, `wall / fence`, `airport / runway`, `tree`, `poi`
   gets the corresponding tags (the road class is read from a `highway / type / class / category` column; elevations from
   `ele / elev / elevation / z`).
4. **Column aliases** are always applied: `name` (`nom`, `nombre`, `label`, `title` ...), `height` (`hgt`, `building_height` ...),
   `building:levels` (`floors`, `storeys`, `levels` ...), `ele`, `width`, `oneway`, `layer`, `bridge`, `tunnel`.
5. Everything else is kept as `gis:<column>` (switch off with `keepUnmappedAttributes = false`).
6. Nothing recognised: `SourceOptions::pointTags / lineTags / areaTags` (`"key=value;key=value"`), then built-in last resorts
   (lines `highway=path`, polygons `landuse=grass`, named points `tourism=attraction`; unnamed points are skipped).

```cpp
CPGEOsm::SourceOptions o;
o.layerHint = "buildings";                     // read the attributes as buildings whatever the file is called
o.areaTags  = "building=yes";                  // polygons that map to nothing else
o.crs       = "EPSG:28355";                    // override / supply the CRS (no .prj)
importer.AddFile("Export/lots.gpkg", o);

o = CPGEOsm::SourceOptions();
o.layerName = "roads";                         // only this GeoPackage table
importer.AddFile("Export/city.gpkg", o);

importer.AddFolder("Export/QGIS-layers");      // every supported file, sub-folders too; returns the number added
importer.AddFile("Project/city.qgz");          // or let the QGIS project say which files and layer names to load
```

### Coordinate systems

Geographic (EPSG:4326, GDA94 / GDA2020, NAD83, ETRS89 ...), **Web Mercator** (3857), **UTM / MGA / NZTM** (EPSG 326xx, 327xx,
269xx, 258xx, 283xx, 78xx, 2193) and any **Transverse Mercator** from WKT / PROJ / GeoTIFF keys (British National Grid 27700 included).
The CRS comes from `SourceOptions::crs`, else the file (`.prj`, `crs` member, GeoPackage srs, GeoTIFF keys), else WGS84 for
text formats. **Not supported** (message, layer skipped): Lambert, Albers, stereographic ... — in QGIS use *Export > Save Features As*
with CRS `EPSG:4326` or `EPSG:3857`. Datum shifts (a few metres between GDA94 / WGS84 etc.) are ignored.

### Textures, imagery and elevation

| Import | Result in `OSMWorld` |
|---|---|
| DEM raster (`.tif` elevation, `.asc`, `.hgt`) with `useDem` | Terrain heights come from the DEM (it replaces the summit shapes and the contour relaxation); contours are then traced from it |
| Imagery (`.tif`, image + world file, KML overlay, GeoPackage tiles) with `useImagery` | `world.texture` (`fromImagery = true`) over the terrain extent, **and** every terrain node colour is taken from it, so the 3D terrain, the 2D map and `OSMRenderBridge` all show the imagery |
| No imagery, `bakeTexture` | `world.texture` is baked procedurally: ground colours + roads / rails / rivers + building footprints (use it for 2D minimaps and UV-mapped terrain; the bridge keeps its own ground drawing) |
| Imagery and `overlayVectorsOnImagery` | The vectors are drawn into the imagery texture as well |

`world.texture` is `width * height` pixels of `0xAABBGGRR`, row 0 = north edge, covering `[minX, maxX] x [minZ, maxZ]`:
`u = (x - minX) / (maxX - minX)`, `v = (maxZ - z) / (maxZ - minZ)`. `texture.Sample(x, z, rgba)` reads it in code.
`ImportSettings::maxTextureSize` (default 2048) caps the size; `textureMetresPerPixel` sets the resolution.

The terrain covers the **vector** data's extent (plus `terrainMargin`). A raster-only import (just a GeoTIFF) covers the raster.
To fill a larger area with imagery, import a boundary / outline layer that spans it.

```cpp
importer.AddFile("Export/ortho.tif");
importer.BuildWorld(s, world);
upload(world.texture.rgba.data(), world.texture.width, world.texture.height);        // GPU texture
// terrain vertex UV:  u = (x - world.texture.minX) / (world.texture.maxX - world.texture.minX)
```

Image formats the importer does not decode itself (progressive JPEG, interlaced PNG, JPEG-compressed TIFF, BigTIFF, WebP ...) go
through your decoder: `importer.SetImageDecoder([](const uint8_t* d, size_t n, int& w, int& h, std::vector<uint8_t>& rgba) { ...; return true; });`
(return RGBA8, row 0 on top). Built in: PNG, baseline JPEG, TIFF / GeoTIFF.

### GPS data

GPX / NMEA / KML tracks / OziExplorer / RTKLIB files become map lines (`LineClass::GpsTrack`, `world.lines`; the 2D bridge draws
them 1.6 px wide on top) **and** timed samples in `importer.Tracks()` for `GPSTracking`:

```cpp
importer.AddFile("Export/morning-ride.gpx");
const CPGEOsm::ImportedTrack& t = importer.Tracks().front();        // name, isRoute, samples (lat, lon, ele, hasEle, time)

CPGEGps::GPSTracking gps;
gps.SetOrigin(world.projection.OriginLat, world.projection.OriginLon);    // same origin as the map
gps.SetTrackFromSamples(t.samples);
gps.StartPlayback(now);                                              // replay along its own timestamps
```

## Coordinates

Local metres about an origin (default: centre of the data): **x = east, y = up, z = north**. Use
`world.projection.ToLocal / ToGeo` to convert. Give `GPSTracking` the same origin and its positions land on the map.

## Loading and building

```cpp
#include "OSMImporter.h"

CPGEOsm::OSMImporter importer;
if (!importer.LoadFile("Assets/Maps/town.osm.pbf"))
    debug.logLevelMessage(LogLevel::LOG_ERROR, L"OSM: " + std::wstring(importer.LastError().begin(), importer.LastError().end()));

CPGEOsm::ImportSettings s;           // defaults suit a town / city
s.terrainCell     = 8.0f;            // metres per terrain node (grows automatically past maxTerrainNodes)
s.verticalScale   = 1.0f;            // >1 exaggerates relief
s.includeTunnels  = false;
s.maxTrees        = 40000;
s.progress = [](float f, const char* stage) { /* loading bar */ return true; };   // false cancels

CPGEOsm::OSMWorld world;
if (importer.BuildWorld(s, world))
    importer.ReleaseData();          // raw OSM no longer needed
```

Android / packed assets: load the bytes yourself and call `LoadFromMemory(ptr, size)`.

Run loading and building on a loader thread (`ThreadManager` / `IOLoaderThread`). Both are load-time work; nothing
here runs per frame.

## What `OSMWorld` contains

| Member | Use |
|---|---|
| `terrain` | Height field (`HeightAt`, `NormalAt`, `GroundAt`), `ground` classes and final `rgba` colours per node; water fields `surfaceKind` (0 dry, 1 lake, 2 sea), `waterLevel`, `shoreDist`, `seaLevel`, `hasSea` |
| `chunks` | Triangle meshes per 256 m tile and `MeshLayer` (Terrain, Roads, Railways, Waterways, Buildings, Roofs, Barriers, Trees, Water, Contours, DepthContours). 28-byte `MeshVertex` (pos, normal, RGBA). `cross(b-a, c-a)` points along the normal. Water chunks also carry `nodeIndex` (terrain node per vertex) for the animation |
| `lines` / `linePoints` | Every classified polyline (2D maps, labels, snapping). Contours / isobaths have `value` (metres, depths negative) and `major` (index line) |
| `areas` / `rings` / `areaPoints` | Land-use polygons with holes (outer CCW, holes CW) |
| `buildings` | Footprints (rings), heights, base height, roof shape, colours |
| `points` | Peaks, places, POIs with names / elevation |
| `trees` | Instances (position, height, crown radius, kind) |
| `names` | Names referenced by index from lines / areas / buildings / points |
| `groundRgba`, `lineRgba` | The palette used (for legends / 2D) |

GPU renderers (DX11/12, Vulkan, OpenGL, Metal model paths) can upload `chunks` directly as static vertex/index buffers
and instance `trees` with `OSMImporter::BuildTreeModel`.

## Roofs

`ImportSettings::realisticRoofs` (default on) builds the OSM Simple 3D Buildings roof forms:

| `roof:shape` | Geometry |
|---|---|
| `gabled`, `saltbox` | Two slopes along the ridge, gable end walls (saltbox: ridge off-centre, long rear slope) |
| `hipped`, `half-hipped` | Four slopes, hips at the same pitch; half-hipped keeps gable walls to 60 % with small hips above |
| `pyramidal` | Slopes to the centroid (any star-shaped outline), eaves overhang |
| `skillion` / `lean_to` | One plane, high side wall; falls towards `roof:direction` |
| `gambrel`, `mansard` | Barn (steep + shallow slopes, pentagon end walls) / four steep sides + shallow hipped cap |
| `round` | Barrel vault, arched end walls |
| `dome`, `onion`, `cone` | Surfaces of revolution scaled to the outline (onion bulges, then tapers to a spire) |
| anything else | `InsetHipped`: sloped band round any outline + flat top |
| `flat` | Ear-clipped top; parapet and rooftop plant / stair housing with `roofDetails` |

* Quad forms use the footprint's four corners, or its minimum box when the outline fills ≥ 82 % of it; otherwise they fall
  back to InsetHipped, then flat. Buildings with courtyards or several outlines are flat.
* Ridge: `roof:direction` (degrees or compass point) > `roof:orientation=across` > the long side.
* Roof height: `roof:height` > `roof:levels` > `roof:angle` / `roofPitchDeg` over the span. OSM `height` includes the roof.
* Eaves overhang (`eavesOverhang`) continues the slope down and out; small ridged houses get a chimney (`roofDetails`).
* `inferRoofs`: untagged small (≤ `inferMaxFootprint` m², ≤ 14 m, not `building:part`) houses get gabled / hipped /
  half-hipped roofs, barns gambrel, sheds skillion, kiosks pyramidal.
* Colour: `roof:colour` > `roof:material` (tiles, slate, metal, copper, thatch, glass, …) > a typical covering per shape,
  shaded per building.

## Sea, contours and animated water

* **Sea** (`buildSea`): coastlines are drawn into the grid as a wall (open ends extended out of the map), the regions
  between are labelled by seeds dropped either side (land left, sea right). The seabed falls `seaShelfSlope` per metre from
  land (max `maxSeaDepth`; soundings / isobaths can make it deeper); land rises at least `shoreRamp` per metre from the shore.
  With a coastline and `autoBaseElevation`, land starts at 0 m.
* **Contours** (`buildContours`): traced from the final height field (marching squares, saddles by the cell centre,
  Douglas-Peucker). Interval 0 = automatic nice value (about 25 land / 15 sea levels); every `majorEvery`-th is an index
  line. They replace the mapped contour lines and become 3D ribbons in `MeshLayer::Contours` (draped) and
  `MeshLayer::DepthContours` (on the water surface).
* **Water** (`MeshLayer::Water`): sea and lakes, shared vertices per tile. Animate per frame:

```cpp
CPGEOsm::WaterAnimation water;          // swell height / length / direction, surf width, colours ...
water.time = nowSeconds;
for (CPGEOsm::MeshChunk& c : world.chunks)
    if (c.layer == CPGEOsm::MeshLayer::Water && chunkVisible(c))
        world.AnimateWaterChunk(c, water);   // then update that dynamic vertex buffer
// or per node: world.SampleWater(node, water, y, nx, ny, nz, rgba) / world.SampleWaterNodes(...)
```

Three directional swells with deep-water dispersion, damped in shallow water and pinned at the banks; colour from
shallow to deep, surf lines rolling in to the shore, whitecaps on crests, facet sparkle. Pure function of (node, time):
no state, any thread.

## Showing it with the vector renderer (all back ends)

```cpp
#include "OSMRenderBridge.h"

CPGEOsm::VectorMapScene scene;
CPGEOsm::BuildVectorMapScene(world, scene);          // once, after BuildWorld

// per frame
MyVR::MyVectorRender& vr = MyVR::MyVectorRender::Instance();
vr.BeginFrame(W, H);
vr.ApplyCamera(target, pitchDeg, yawDeg, distance);
CPGEOsm::WaterAnimation water;  water.time = nowSeconds;
CPGEOsm::SubmitVectorMapScene(vr, scene, world, cameraPos, 2500.0f, 22000, 400.0f, 500.0f, 1200, &water);
// nearest first, terrain LOD, face budget; only the queued water pieces are animated
vr.Flush(renderer);
```

The vector pipeline queues at most `MyVR::kMaxPolys` faces a frame. The bridge sorts tiles by distance, uses coarser
terrain (1/2/4/8 cells per face) farther away, stops at `faceBudget` and draws only the nearest `maxTrees` trees.
Water has the same four LODs per tile; terrain faces fully under water are not built. Ground ribbons, water and contours
get a painter's-sort `depthBias` so they draw over what lies beneath them.

### Top-down 2D map

```cpp
CPGEOsm::MapView2D view;
view.centreX = gps.predEast;  view.centreZ = gps.predNorth;
view.metresPerPixel = 1.5f;   view.rotationDeg = gps.headingDeg;   // 0 = north up
view.screenW = W; view.screenH = H;
CPGEOsm::DrawVectorMap2D(renderer, world, view, true, &water);   // sea in depth bands with shimmer, isobaths pulse (nullptr = static)
CPGEOsm::DrawPositionMarker2D(renderer, view, gps.predEast, gps.predNorth, gps.headingDeg, MyColor(255, 60, 40));
```

## GPS map matching

```cpp
CPGEOsm::SnapResult hit;
if (world.SnapToLine(gps.east, gps.north, 25.0f, hit))      // road classes by default
    { /* hit.x, hit.z, hit.headingDeg, world.Name(world.lines[hit.line].name) */ }
```

Uses a 64 m segment grid, so the cost depends only on how many segments are near the query point.

## Performance notes

* Node lookup: binary search on the id-sorted node array (planet extracts are sorted), so no hash map per node.
* Strings and tags are interned 32-bit ids; tag tests are integer compares.
* PBF blocks reuse one scratch buffer; XML is streamed in place (`ParseMemorySAX`).
* Terrain elevation: summit shapes + coarse-to-fine Gauss-Seidel relaxation of sample residuals (cost ∝ grid size).
* Ground painting: even-odd scan-line fill; cost scales with edge crossings, not polygon size.

## Limitations

* No DEM: relief comes from OSM summits, contours and spot heights. If none are tagged, the map is flat at `baseElevation`.
* Roofs on complex outlines use the inset-hipped approximation, not a full straight skeleton.
* The sea needs `natural=coastline` ways in the extract; a coastline that the extract cuts in odd places can mislabel a
  region (the vote is per connected region).
* Waves are cosmetic (sum of sines), not a fluid simulation.
* The local tangent plane suits areas up to about 100 km across.
* Import limits: `.osm.xz`; progressive / arithmetic JPEG, interlaced (Adam7) PNG, BigTIFF, planar or JPEG-compressed TIFF and
  floating-point-predictor TIFF (use `SetImageDecoder` or re-export from QGIS); online (WMS / XYZ / WFS) and database layers in
  projects; curved geometries (CircularString, CompoundCurve) in GeoPackage; Lambert / Albers / other non-Transverse-Mercator CRS;
  datum shifts. Unmapped GIS layers get generic styling - give them a `layerHint` or `areaTags / lineTags / pointTags`.
* A shapefile without a `.dbf` or `.prj` still loads (no attributes / WGS84 assumed) but the importer says so in `Messages()`.
