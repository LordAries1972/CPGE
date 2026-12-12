// ================================================================================================
//  OSMImporter.h  -  OpenStreetMap terrain import: .osm XML / .osm.pbf / gzip  ->  a renderable vector world
//
//  STANDALONE ENGINE MODULE
//    This header depends on the C++17 standard library only.  OSMImporter.cpp adds just the engine's XMLParser (an engine core
//    file the Master CPGE project already has) - no renderer, no game code, no zlib - so the Master project can drop both files in
//    unchanged.  The renderer hook-up lives in a separate, optional header (OSMRenderBridge.h), the only place that knows about
//    MyShapes / MyVectorRender.
//
//  WHAT IT DOES
//    1. Load      : decodes OpenStreetMap data from disk or memory.  Supported containers:
//                     * OSM XML (.osm, JOSM / Overpass / planet extracts, API 0.6 schema)
//                     * OSM PBF (.osm.pbf, raw and zlib blobs, DenseNodes, plain Nodes, Ways, Relations)
//                     * gzip-wrapped versions of either (.osm.gz) - the inflate decoder is built in (no zlib needed)
//                   Not supported: bzip2 (.osm.bz2), LZMA / LZ4 / ZSTD PBF blobs, history files.  Convert those once with OSGeo4W
//                   (ogr2ogr / osmium) or re-download as .osm.pbf.
//    2. Classify  : turns tags into features using the same rules GDAL's OSM driver applies (OSGeo4W osmconf.ini:
//                   closed_ways_are_polygons, z_order for highways / bridges / tunnels / layer, multipolygon assembly).
//    3. Build     : produces a local-metre world:
//                     * Terrain height field  (peaks / volcanoes / hills become mountains, contour lines and spot heights are honoured,
//                                              water bodies are flattened, the sea is filled from coastlines with a
//                                              sloping seabed; soundings / isobaths shape it)
//                     * Contours / isobaths   (traced from the final height field, index lines every majorEvery)
//                     * Animated water        (sea + lakes: swells, surf, whitecaps - OSMWorld::AnimateWaterChunk per frame)
//                     * Ground classes        (landuse / natural / leisure areas painted onto the terrain grid)
//                     * Buildings             (extruded footprints, holes, height / levels / min_height; gabled, hipped,
//                                              half-hipped, skillion, gambrel, mansard, saltbox, round, pyramidal, dome,
//                                              onion, cone and inset-hipped roofs with eaves, gable walls, chimneys,
//                                              parapets and rooftop plant)
//                     * Roads, rails, rivers  (draped ribbons, bridges lifted, tunnels skipped by default)
//                     * Barriers              (walls, fences, hedges as thin extrusions)
//                     * Trees                 (single trees, tree rows and scattered forests as instances)
//                     * 2D map lines / points (for top-down vector maps, labels and GPS overlays)
//                     * Triangle meshes split into square tiles per layer (renderer-agnostic, ready for any back end)
//                     * A road snapping index (map-matching for GPSTracking)
//
//  COORDINATES
//    Geographic input is WGS84 lat / lon.  Everything built is in LOCAL METRES about an origin (default: centre of the data):
//        x = east,  y = up (metres above sea level * verticalScale),  z = north.
//    LocalProjection is an equirectangular tangent plane: exact enough for areas up to ~100 km across.  GPSTracking has a matching
//    projection - give both the same origin (OSMWorld::projection.OriginLat/Lon) and GPS fixes land exactly on the map.
//
//  TRIANGLE CONVENTION
//    Every mesh triangle (a, b, c) satisfies  cross(b - a, c - a)  pointing along the stored face normal (outward / up), and every
//    vertex carries that flat normal (terrain and water carry smooth per-node normals).  Renderers with the opposite front-face rule simply flip the index order when uploading.
//
//  THREADING / PERFORMANCE
//    OSMImporter is a load-time tool: call it from a loader / worker thread, never from the render loop.  It holds no global state,
//    so several importers may run in parallel.  The built OSMWorld is plain data: read it from any thread once building is complete.
//    Memory is kept compact: tags and strings are interned 32-bit ids, node lookups use a sorted id array (no hash map per node),
//    and PBF blocks are decoded through one reused scratch buffer.
//
//  USAGE
//      CPGEOsm::OSMImporter importer;
//      if (!importer.LoadFile("Assets/Maps/city.osm.pbf")) { log(importer.LastError()); }
//      CPGEOsm::ImportSettings settings;               // defaults suit a town / city; see the struct for every option
//      CPGEOsm::OSMWorld world;
//      importer.BuildWorld(settings, world);           // world.chunks = tiled triangle meshes, world.terrain, world.lines ...
//      importer.ReleaseData();                         // optional: free the raw OSM data once the world is built
// ================================================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CPGEOsm
{
    // ---- string ids ---------------------------------------------------------------------------------------------------------------
    constexpr uint32_t kNoString = 0xFFFFFFFFu;          // "string not present" (a key that never occurs in the file)

    // ================================================================================================================================
    //  RAW OSM DATA  (exactly what the file contained, before classification)
    // ================================================================================================================================
    enum class MemberType : uint8_t { Node = 0, Way = 1, Relation = 2 };

    struct Tag      { uint32_t key = kNoString; uint32_t value = kNoString; };                    // interned string ids
    struct Node     { int64_t id = 0; double lat = 0.0, lon = 0.0; uint32_t tagFirst = 0, tagCount = 0; };
    struct Way      { int64_t id = 0; uint32_t refFirst = 0, refCount = 0; uint32_t tagFirst = 0, tagCount = 0; };
    struct Member   { int64_t ref = 0; uint32_t role = kNoString; MemberType type = MemberType::Node; };
    struct Relation { int64_t id = 0; uint32_t memberFirst = 0, memberCount = 0; uint32_t tagFirst = 0, tagCount = 0; };

    struct GeoBounds
    {
        double minLat = 0.0, minLon = 0.0, maxLat = 0.0, maxLon = 0.0;
        bool   valid  = false;
        void Expand(double lat, double lon);
    };

    // All elements of one file.  Element arrays index into the shared tag / ref / member pools (one allocation each instead of one
    // per element), which keeps a city-sized extract to a few tens of MB.
    class OSMDataSet
    {
    public:
        void Clear();

        // String pool.  Intern returns a stable id; equal strings always get the same id, so tag tests are integer compares.
        uint32_t           Intern(std::string_view s);
        uint32_t           FindString(std::string_view s) const;        // kNoString when the text never occurs
        const std::string& Str(uint32_t id) const;                      // "" for kNoString
        size_t             StringCount() const { return m_strings.size(); }

        // Value of `key` among tags [first, first + count), or an empty view.  Linear scan: elements carry only a handful of tags.
        std::string_view TagValue(uint32_t tagFirst, uint32_t tagCount, uint32_t key) const;

        // Builds the node lookup (call once after loading; the loaders do it for you).  Files are normally id-sorted, in which
        // case no extra index is allocated at all.
        void    FinalizeIndex();
        int32_t FindNode(int64_t id) const;                              // index into nodes, or -1 (node outside the extract)
        int32_t FindWay(int64_t id) const;                               // index into ways, or -1

        std::vector<Node>     nodes;
        std::vector<Way>      ways;
        std::vector<Relation> relations;
        std::vector<Tag>      tags;
        std::vector<int64_t>  wayRefs;
        std::vector<Member>   members;
        GeoBounds             bounds;            // from the file header when present, otherwise computed from the nodes
        bool                  headerBounds = false;

    private:
        std::deque<std::string>                        m_strings;        // deque: element addresses never move, so the views below stay valid
        std::unordered_map<std::string_view, uint32_t> m_lookup;
        std::vector<std::pair<int64_t, uint32_t>>      m_nodeIndex;      // only used when nodes are NOT id-sorted
        std::vector<std::pair<int64_t, uint32_t>>      m_wayIndex;
        bool                                           m_nodesSorted = true;
        bool                                           m_waysSorted  = true;
    };

    // ================================================================================================================================
    //  PROJECTION  (WGS84 <-> local metres)
    // ================================================================================================================================
    struct LocalProjection
    {
        double OriginLat = 0.0, OriginLon = 0.0;
        double MetresPerDegLat = 111320.0, MetresPerDegLon = 111320.0;

        void SetOrigin(double lat, double lon);                                         // recomputes the scale factors for this latitude
        void ToLocal(double lat, double lon, float& east, float& north) const;
        void ToGeo(float east, float north, double& lat, double& lon) const;
    };

    // ================================================================================================================================
    //  CLASSIFIED FEATURES
    // ================================================================================================================================
    // What the ground is covered with.  Painted onto the terrain grid; higher priority classes overwrite lower ones (see the .cpp table).
    enum class GroundClass : uint8_t
    {
        Default = 0, Grass, Park, Garden, ForestBroad, ForestNeedle, ForestMixed, Scrub, Heath, Farmland, Orchard, Vineyard,
        Residential, Commercial, Industrial, Retail, Railway, Cemetery, Military, Construction, Brownfield, Parking, Paved,
        Pitch, Sports, Water, Wetland, Beach, Sand, Rock, Scree, Glacier, Aeroway, Runway,
        Sea,                                                        // open sea: derived from natural=coastline (land left, sea right)
        Count
    };

    // Linear features.
    enum class LineClass : uint8_t
    {
        Motorway = 0, Trunk, Primary, Secondary, Tertiary, Residential, Service, Track, Path, Cycleway, Footway, Steps, Pedestrian,
        Rail, LightRail, Tram, Subway, River, Stream, Canal, Drain, Runway, Taxiway, Wall, Fence, Hedge, CityWall, RetainingWall,
        Coastline, Boundary, Contour, DepthContour, Ridge, Cliff, PowerLine, TreeRow, AreaOutline, BuildingOutline,
        GpsTrack,                                                   // recorded GPS trace (GPX / NMEA / KML track): map-only line
        Count
    };

    enum class PointClass : uint8_t { Tree = 0, Peak, Volcano, Hill, Saddle, SpotHeight, City, Town, Village, Hamlet, Suburb, Poi, Count };
    // Roof forms (OSM roof:shape).  Quad-based forms are built over the footprint's four corners (any convex quadrilateral);
    // Dome / Onion / Cone / Pyramidal work on any star-shaped footprint; other footprints fall back to InsetHipped.
    enum class RoofShape  : uint8_t
    {
        Flat = 0, Gabled, Hipped, HalfHipped, Pyramidal, Skillion, Gambrel, Mansard, Saltbox, Round, Dome, Onion, Cone,
        InsetHipped                                                 // any simple footprint: sloped band round the edge + flat top
    };
    enum class TreeKind   : uint8_t { Broadleaf = 0, Needle, Palm };

    struct Vec2 { float x = 0.0f, z = 0.0f; };                      // local metres: x = east, z = north

    struct MapLine                                                   // one polyline: points [first, first + count) of OSMWorld::linePoints
    {
        LineClass cls      = LineClass::Path;
        uint32_t  first    = 0, count = 0;
        float     width    = 1.0f;                                   // metres (from width / lanes tags or the class default)
        int16_t   zOrder   = 0;                                      // GDAL osmconf z_order: draw lower values first
        int8_t    layer    = 0;                                      // OSM layer tag
        bool      bridge   = false, tunnel = false;
        bool      major    = false;                                  // Contour / DepthContour: an index (bold) line
        float     value    = 0.0f;                                   // Contour / DepthContour: level in metres (depths negative)
        int64_t   osmId    = 0;
        uint32_t  name     = kNoString;
    };

    struct Ring  { uint32_t first = 0, count = 0; bool outer = true; };      // points [first, first + count) of OSMWorld::areaPoints; NOT closed (last != first)

    struct MapArea                                                    // a land-use / natural / water polygon (with holes)
    {
        GroundClass cls       = GroundClass::Default;
        uint32_t    ringFirst = 0, ringCount = 0;                     // into OSMWorld::rings
        int64_t     osmId     = 0;
        uint32_t    name      = kNoString;
    };

    struct Building
    {
        uint32_t  ringFirst = 0, ringCount = 0;                       // into OSMWorld::rings (outer rings CCW, holes CW)
        float     height    = 9.0f;                                   // top of the walls above the base (metres)
        float     minHeight = 0.0f;                                   // bottom of the walls above the base (overhangs, bridges between towers)
        float     roofHeight = 0.0f;                                  // height of the roof above the wall tops (0 = flat)
        float     baseY     = 0.0f;                                   // terrain height the building stands on (filled by BuildWorld)
        float     roofDirectionDeg = -1.0f;                           // OSM roof:direction (downslope, 0 = north); < 0 = not given
        float     overhang  = 0.0f;                                   // eaves overhang (metres) for pitched roofs
        bool      roofAcross = false;                                 // roof:orientation=across: ridge across the long side
        RoofShape roof      = RoofShape::Flat;
        uint32_t  wallRgba  = 0, roofRgba = 0;                        // 0xAABBGGRR
        int64_t   osmId     = 0;
        uint32_t  name      = kNoString;
    };

    struct MapPoint
    {
        PointClass cls       = PointClass::Poi;
        Vec2       pos;
        float      elevation = 0.0f;                                  // metres above sea level (NaN-free: 0 when unknown)
        bool       hasEle    = false;
        int64_t    osmId     = 0;
        uint32_t   name      = kNoString;
    };

    struct TreeInstance { float x = 0.0f, y = 0.0f, z = 0.0f; float height = 8.0f, radius = 2.5f; TreeKind kind = TreeKind::Broadleaf; };

    // Regular height field over the whole map.  Node (i, j) sits at (originX + i * cell, originZ + j * cell).
    struct Terrain
    {
        int   cols = 0, rows = 0;                                     // node counts (cells = cols - 1 by rows - 1)
        float cell = 8.0f;
        float originX = 0.0f, originZ = 0.0f;
        float minHeight = 0.0f, maxHeight = 0.0f;
        std::vector<float>       height;                              // cols * rows, row-major (j * cols + i), already vertically scaled
        std::vector<GroundClass> ground;                              // cols * rows
        std::vector<uint32_t>    rgba;                                // cols * rows final display colour (ground + rock slopes + snow), 0xAABBGGRR
        // Water (sea + lakes).  surfaceKind: 0 dry, 1 inland water, 2 sea - also set on dry nodes bordering water, so a water mesh
        // reaches the shore.  waterLevel: surface height (scaled) where surfaceKind != 0.  shoreDist: metres to the nearest dry node.
        std::vector<uint8_t>     surfaceKind;
        std::vector<float>       waterLevel;
        std::vector<float>       shoreDist;
        float                    seaLevel = 0.0f;                     // scaled height of the sea surface
        float                    verticalScale = 1.0f;                // the ImportSettings value the heights were built with
        bool                     hasSea = false;

        float       HeightAt(float x, float z) const;                 // bilinear, clamped to the grid edge
        GroundClass GroundAt(float x, float z) const;                 // nearest node
        void        NormalAt(float x, float z, float& nx, float& ny, float& nz) const;
    };

    // ================================================================================================================================
    //  RENDERABLE MESHES
    // ================================================================================================================================
    // Water is the ANIMATED layer (see WaterAnimation); Contours / DepthContours are the isolines over land and sea.
    enum class MeshLayer : uint8_t { Terrain = 0, Roads, Railways, Waterways, Buildings, Roofs, Barriers, Trees, Water, Contours, DepthContours, Count };

    struct MeshVertex { float x, y, z; float nx, ny, nz; uint32_t rgba; };     // 28 bytes; rgba = 0xAABBGGRR (R in the low byte)

    // One layer of one square tile.  Tiles let a renderer cull and level-of-detail the map in large pieces.
    struct MeshChunk
    {
        MeshLayer               layer = MeshLayer::Terrain;
        int                     tileX = 0, tileZ = 0;
        float                   minX = 0, minY = 0, minZ = 0, maxX = 0, maxY = 0, maxZ = 0;   // bounding box (local metres)
        std::vector<MeshVertex> verts;
        std::vector<uint32_t>   indices;                                                      // triangle list
        std::vector<uint32_t>   nodeIndex;      // Water chunks only: terrain node of each vertex (OSMWorld::AnimateWaterChunk)
    };

    // Per-frame water animation parameters (renderer-agnostic).  Waves are a sum of three directional swells with deep-water
    // dispersion, damped where the water is shallow; surf lines run in towards the shore; crests whiten; facets sparkle.
    struct WaterAnimation
    {
        float    time          = 0.0f;          // seconds (any monotonic clock)
        float    seaAmplitude  = 0.55f;         // metres, main swell
        float    seaWavelength = 42.0f;         // metres, main swell
        float    windDirDeg    = 60.0f;         // direction the waves travel TOWARD (0 = north, 90 = east)
        float    speed         = 1.0f;          // time multiplier
        float    lakeAmplitude = 0.06f;         // ripples on inland water
        float    foamWidth     = 28.0f;         // metres of surf zone along the shore
        float    foamStrength  = 1.0f;
        float    sparkle       = 0.18f;         // brightness swing from wave facets
        float    deepAt        = 45.0f;         // depth (m) at which the water reaches deepRgba
        uint32_t shallowRgba   = 0xFFC8B460u;   // turquoise  (R 0x60, G 0xB4, B 0xC8)
        uint32_t deepRgba      = 0xFF7A3A14u;   // navy       (R 0x14, G 0x3A, B 0x7A)
        uint32_t lakeRgba      = 0xFFC4945Au;   // lake blue  (R 0x5A, G 0x94, B 0xC4)
        uint32_t foamRgba      = 0xFFFAF8F2u;   // surf white
    };

    // Result of OSMWorld::SnapToLine.
    struct SnapResult
    {
        bool     hit      = false;
        uint32_t line     = 0;                                        // index into OSMWorld::lines
        uint32_t segment  = 0;                                        // segment index along that line (0 = first point to second)
        float    t        = 0.0f;                                     // 0..1 along that segment
        float    x = 0.0f, z = 0.0f;                                  // the snapped position
        float    distance = 0.0f;                                     // metres from the query point
        float    headingDeg = 0.0f;                                   // direction of the segment (0 = north, 90 = east)
    };

    // ================================================================================================================================
    //  IMPORT SETTINGS
    // ================================================================================================================================
    struct ImportSettings
    {
        // Origin of the local frame.  false: the centre of the data bounds.
        bool   useOrigin = false;
        double originLat = 0.0, originLon = 0.0;

        // Terrain grid.  cell is the requested spacing; if the map would need more than maxTerrainNodes per side the cell grows.
        float  terrainCell      = 8.0f;
        int    maxTerrainNodes  = 1025;
        float  terrainMargin    = 64.0f;                              // metres of terrain beyond the data on every side
        float  verticalScale    = 1.0f;                               // > 1 exaggerates relief
        // Base ground elevation (metres).  NaN-free switch: autoBaseElevation = true derives it from the elevation data present.
        bool   autoBaseElevation = true;
        float  baseElevation    = 0.0f;
        // Mountain shaping for peaks / volcanoes / hills (OSM stores only the summit): radius = prominence * footRatio, clamped.
        float  mountainFootRatio = 3.2f, hillFootRatio = 6.0f;
        float  mountainMinRadius = 120.0f, mountainMaxRadius = 9000.0f;
        float  reliefNoise      = 0.08f;                              // share of a mountain's prominence used for ridges / gullies
        int    relaxIterations  = 48;                                 // contour interpolation sweeps per pyramid level
        float  snowLine         = 2900.0f;                            // metres above sea level (before scaling): white above
        float  rockSlopeDeg     = 38.0f;                              // steeper ground turns to rock

        // Buildings.
        float  levelHeight          = 3.2f;
        float  defaultBuildingHeight = 9.0f;
        float  buildingSimplify     = 0.10f;                          // Douglas-Peucker tolerance (metres) for footprints
        bool   realisticRoofs       = true;                           // build every roof:shape form (false: all roofs flat)
        bool   inferRoofs           = true;                           // untagged houses / barns / churches / sheds get a typical pitched roof
        float  inferMaxFootprint    = 450.0f;                         // m^2: larger untagged buildings keep flat roofs
        float  roofPitchDeg         = 35.0f;                          // default pitch when roof:height / roof:angle are missing
        float  eavesOverhang        = 0.45f;                          // metres the eaves of pitched roofs stick out past the walls
        bool   roofDetails          = true;                           // parapets on flat roofs, rooftop plant on big flat roofs

        // Lines / areas.
        float  areaSimplify     = 0.75f;                              // tolerance for land-use rings
        bool   includeTunnels   = false;                              // tunnels are under ground: off by default
        float  roadLift         = 0.20f;                              // ribbons float this far above the terrain (avoids z-fighting)
        float  bridgeClearance  = 5.0f;                               // extra height per positive layer for bridges without terrain support

        // Sea (built from natural=coastline ways) and lakes.
        bool   buildSea         = true;
        float  seaShelfSlope    = 0.025f;                             // seabed drop per metre from the shore (2.5 %)
        float  maxSeaDepth      = 180.0f;
        float  shoreRamp        = 0.02f;                              // land rises at least this much per metre from the sea (max 3 m)

        // Contours (isolines traced from the final height field).  Interval 0 = automatic "nice" interval (~20 lines over the relief).
        bool   buildContours    = true;
        float  contourInterval  = 0.0f;                               // metres, land
        float  depthInterval    = 0.0f;                               // metres, sea
        int    majorEvery       = 5;                                  // every n-th line is an index (bold) contour
        float  contourWidth     = 1.2f, majorContourWidth = 2.6f;     // 3D ribbon widths (metres)

        // Imagery, elevation models and the map texture.  Imported rasters (GeoTIFF, PNG / JPEG + world file, KML ground overlays,
        // GeoPackage tiles ...) drape the terrain; DEM rasters (GeoTIFF elevation, .asc, .hgt) set its heights.
        bool   useImagery       = true;                               // imagery rasters become OSMWorld::texture and colour the terrain
        bool   useDem           = true;                               // DEM rasters set the terrain heights (before contour relaxation)
        bool   bakeTexture      = true;                               // no imagery: bake a procedural map texture (ground, water, roads, buildings)
        bool   overlayVectorsOnImagery = false;                       // draw roads / water / buildings over the imagery texture too
        int    maxTextureSize   = 2048;                               // longest texture side in pixels
        float  textureMetresPerPixel = 0.0f;                          // 0 = automatic (fits maxTextureSize)

        // Trees.
        float  forestSpacing    = 9.0f;                               // mean distance between scattered forest trees
        int    maxTrees         = 40000;                              // scattering is thinned to stay under this
        bool   bakeTreeMeshes   = false;                              // true: trees also go into Trees mesh chunks (instancing renderers leave it off)

        // Meshes.
        bool   buildMeshes      = true;
        float  tileSize         = 256.0f;
        uint32_t seed           = 0x05A1C0DEu;                        // deterministic scatter / noise

        // Optional progress / cancel callback: (fraction 0..1, stage name) -> return false to cancel.  Called from the building thread.
        std::function<bool(float, const char*)> progress;
    };

    // ================================================================================================================================
    //  COORDINATE REFERENCE SYSTEMS, RASTERS AND TEXTURES  (what QGIS / GDAL exports carry)
    // ================================================================================================================================
    // A CRS the importer can convert to WGS84 lat / lon: geographic (EPSG:4326, GDA94 / GDA2020, NAD83, ETRS89 ... datum shifts of
    // a few metres are ignored), Web Mercator (EPSG:3857) and every Transverse Mercator zone (UTM / MGA / NZTM and WKT with explicit
    // parameters).  Anything else (Lambert, Albers ...) is refused with a message asking for a re-export in one of these.
    struct CrsDef
    {
        enum class Kind : uint8_t { Unknown = 0, Geographic, WebMercator, TransverseMercator };
        Kind   kind  = Kind::Geographic;
        double a = 6378137.0, invF = 298.257223563;                     // ellipsoid (WGS84 default)
        double lon0 = 0.0, lat0 = 0.0, k0 = 1.0, falseE = 0.0, falseN = 0.0;   // Transverse Mercator parameters (degrees, metres)

        // Accepts "EPSG:32755", "urn:ogc:def:crs:EPSG::3857", "CRS84", WKT 1 / 2 (.prj files, GeoPackage definitions) and PROJ strings.
        bool Parse(std::string_view text);
        bool FromEpsg(int code);
        bool IsValid() const { return kind != Kind::Unknown; }
        // x / y in this CRS (degrees for Geographic: x = lon, y = lat; metres otherwise) <-> WGS84 degrees.
        bool ToGeo(double x, double y, double& lat, double& lon) const;
        void FromGeo(double lat, double lon, double& x, double& y) const;
    };

    // A georeferenced image (imagery) or elevation grid (DEM) from a world-file image, GeoTIFF, ESRI ASCII grid, SRTM .hgt, KML
    // ground overlay or GeoPackage tile table.  Pixel (col, row) -> CRS:  x = geo[0]*col + geo[1]*row + geo[2],
    // y = geo[3]*col + geo[4]*row + geo[5]  with col / row in pixel EDGE units (the centre of the first pixel is 0.5, 0.5).
    struct GeoRaster
    {
        std::string          name;
        int                  width = 0, height = 0;
        std::vector<uint8_t> rgba;                                      // imagery: width * height * 4 (R, G, B, A bytes), row 0 on top
        std::vector<float>   elevation;                                 // DEM: width * height metres, row 0 on top (empty for imagery)
        bool                 hasNoData = false;
        float                noData = -32768.0f;
        double               geo[6] = { 0, 0, 0, 0, 0, 0 };
        double               inv[6] = { 0, 0, 0, 0, 0, 0 };              // CRS -> pixel (filled by Prepare)
        CrsDef               crs;

        bool IsDem() const { return !elevation.empty(); }
        bool Prepare();                                                 // computes inv; false when the transform is singular
        void Bounds(double& minLat, double& minLon, double& maxLat, double& maxLon) const;       // WGS84 box of the image corners
        bool PixelFromGeo(double lat, double lon, double& col, double& row) const;
        bool SampleRgba(double lat, double lon, uint32_t& rgba) const;       // bilinear; false outside the raster; 0xAABBGGRR
        bool SampleElevation(double lat, double lon, float& metres) const;   // bilinear; false outside / on no-data
    };

    // The map as one image over the terrain extent: imagery resampled to local metres, or a procedural bake of ground classes,
    // water, roads, rails and building footprints.  Row 0 is the NORTH edge (z = maxZ); u = (x - minX) / (maxX - minX), v = (maxZ - z) / (maxZ - minZ).
    struct MapTexture
    {
        int                   width = 0, height = 0;
        std::vector<uint32_t> rgba;                                     // 0xAABBGGRR, width * height
        float                 minX = 0, minZ = 0, maxX = 0, maxZ = 0;   // local metres covered
        bool                  fromImagery = false;
        bool Empty() const { return rgba.empty(); }
        bool Sample(float x, float z, uint32_t& out) const;             // bilinear; clamped to the edge
    };

    // ================================================================================================================================
    //  THE BUILT WORLD
    // ================================================================================================================================
    struct OSMWorld
    {
        LocalProjection           projection;
        GeoBounds                 geoBounds;
        float                     minX = 0, minZ = 0, maxX = 0, maxZ = 0;        // local extent of the data

        Terrain                   terrain;
        std::vector<MapLine>      lines;       std::vector<Vec2> linePoints;
        std::vector<MapArea>      areas;       std::vector<Ring> rings;  std::vector<Vec2> areaPoints;
        std::vector<Building>     buildings;
        std::vector<MapPoint>     points;
        std::vector<TreeInstance> trees;
        std::vector<MeshChunk>    chunks;
        std::vector<std::string>  names;       // MapLine/MapArea/Building/MapPoint::name index into this (kNoString = unnamed)
        MapTexture                texture;     // imagery or procedural map texture over [minX, maxX] x [minZ, maxZ] of the terrain (may be empty)

        // Colours used for everything built (0xAABBGGRR).  Exposed so a map legend or a 2D renderer uses identical colours.
        uint32_t groundRgba[static_cast<int>(GroundClass::Count)] = {};
        uint32_t lineRgba[static_cast<int>(LineClass::Count)]     = {};

        // Road / rail snapping (GPS map matching).  classMask: bit (1 << LineClass) for each class that may be snapped to
        // (default: every road class).  Uses a uniform segment grid built by BuildWorld: cost ~ the segments near the query.
        bool SnapToLine(float x, float z, float maxDistance, SnapResult& out, uint64_t classMask = RoadClassMask()) const;
        static uint64_t RoadClassMask();

        float HeightAt(float x, float z) const { return terrain.HeightAt(x, z); }
        const std::string& Name(uint32_t id) const;

        // Animated water at one terrain node: surface height, normal and colour for time a.time.  Pure function of (node, a):
        // any thread, any renderer.  Returns false for dry nodes.
        bool SampleWater(uint32_t node, const WaterAnimation& a, float& y, float& nx, float& ny, float& nz, uint32_t& rgba) const;
        // Re-animates a MeshLayer::Water chunk in place (positions, normals, colours).  Call per frame for the visible water
        // chunks before uploading them (dynamic vertex buffer), or evaluate SampleWater in a shader-side equivalent.
        void AnimateWaterChunk(MeshChunk& chunk, const WaterAnimation& a) const;
        // Batch form for renderers with their own vertex layout: y[count], normals[3 * count] (x, y, z), rgba[count].  A node that
        // is not water reports its terrain height, an up normal and rgba 0.  The wave constants are computed once per call.
        void SampleWaterNodes(const uint32_t* nodes, size_t count, const WaterAnimation& a, float* y, float* normals, uint32_t* rgba) const;

        void Clear();

        // Segment grid used by SnapToLine (filled by BuildWorld).
        float                  snapCell = 64.0f;
        int                    snapCols = 0, snapRows = 0;
        std::vector<uint32_t>  snapCellStart;     // snapCols * snapRows + 1 offsets into snapEntries
        std::vector<uint64_t>  snapEntries;       // (line << 32) | segment
    };

    // ================================================================================================================================
    //  IMPORTER
    // ================================================================================================================================
    enum class FileFormat : uint8_t
    {
        Unknown = 0, Xml, Pbf, Gzip,                                     // OSM XML (.osm / .osc / Overpass XML), OSM PBF, gzip wrapper
        Bzip2, Zip,                                                      // archives: .bz2 (JOSM export), .zip / .kmz / .joz / .qgz
        OsmJson, GeoJson, GeoJsonSeq, Gpx, Kml, Shapefile, GeoPackage, Csv, Wkt,
        Nmea, OziWpt, RtkLibPos,                                         // GPS logs (JOSM can open these)
        PngImage, JpegImage, TiffImage, AsciiGrid, SrtmHgt,              // rasters / elevation grids
        JosmSession, QgisProject
    };

    // Per-file hints for the foreign formats (everything has a sensible default).
    struct SourceOptions
    {
        std::string layerHint;      // "roads", "buildings", "landuse" ... how the attributes are read (default: the file / layer name)
        std::string layerName;      // GeoPackage / project: load only this table (empty = every feature table)
        std::string crs;            // override the file's CRS: "EPSG:3857", a WKT or PROJ string.  Empty = from the file, else WGS84
        std::string pointTags;      // "key=value;key=value" given to features whose attributes mapped to no OSM tags
        std::string lineTags;       //   (empty = built-in guess from layerHint: roads -> highway, water -> natural=water ...)
        std::string areaTags;
        bool        keepUnmappedAttributes = true;   // unrecognised columns are kept as tags (useful for name / ele / height-like data)
    };

    // One GPS trace or route (GPX, NMEA log, KML track, RTKLIB .pos) - for GPSTracking playback and the GpsTrack map line.
    struct TrackSample { double lat = 0.0, lon = 0.0; float ele = 0.0f; bool hasEle = false; double time = -1.0; };   // time: UTC epoch s
    struct ImportedTrack { std::string name; bool isRoute = false; std::vector<TrackSample> samples; };

    // Decoder for image formats the importer does not read itself (built in: PNG, baseline JPEG, TIFF).  Return RGBA8, row 0 on top.
    using ImageDecoder = std::function<bool(const uint8_t* data, size_t size, int& width, int& height, std::vector<uint8_t>& rgba)>;

    class OSMImporter
    {
    public:
        // Loads a file (format detected from its first bytes, then its extension).  Replaces anything loaded before.  Besides OSM
        // XML / PBF / gzip this accepts everything AddFile does (JOSM and QGIS exports - see SupportedFormats()).
        bool LoadFile(const std::string& path);
        // Same from memory (Android assets, archives, downloads).  The buffer is not kept.
        bool LoadFromMemory(const uint8_t* data, size_t size);

        // Classifies the loaded data and builds the world.  Can be called again with other settings without reloading.
        bool BuildWorld(const ImportSettings& settings, OSMWorld& out) const;

        // One call: load + build.
        bool Import(const std::string& path, const ImportSettings& settings, OSMWorld& out);

        // ---- many sources into one map (JOSM / QGIS exports) --------------------------------------------------------------------
        // Adds a file to what is already loaded; ids of different files never collide and duplicate OSM ids merge (last wins).
        //   JOSM  : .osm .xml .osc .osm.pbf .osm.gz .osm.bz2 .osm.zip (.osm.xz: not supported) .json (Overpass / OSM JSON) .geojson
        //           .gpx .nmea/.nme/.nma/.log .wpt (OziExplorer) .pos (RTKLIB) .jos / .joz sessions (every layer file inside)
        //   QGIS  : .shp (+ .dbf .prj .cpg, or inside a .zip) .gpkg (vector tables and tile tables) .geojson .json .geojsonl .gpx .kml
        //           .kmz .csv / .txt (lon-lat columns or WKT) .wkt .tif/.tiff (GeoTIFF imagery or DEM) .png/.jpg + world file
        //           (.pgw .jgw .wld ...) .asc (ESRI ASCII grid) .hgt (SRTM) .qgs / .qgz projects (every file layer, relative paths)
        bool AddFile(const std::string& path, const SourceOptions& options = SourceOptions());
        bool AddFromMemory(const uint8_t* data, size_t size, const std::string& nameHint, const SourceOptions& options = SourceOptions());
        // Adds every supported file in a folder (a QGIS "export all layers" folder, a Geofabrik shapefile download ...).
        // Returns the number of files added; per-file problems go to Messages().
        int  AddFolder(const std::string& folder, bool recursive = true, const SourceOptions& options = SourceOptions());
        void Clear();                                                   // forgets data, rasters, tracks and messages

        // Rasters / GPS found in the files.  BuildWorld uses the rasters; hand Tracks() to GPSTracking (GPSTracking::SetTrack).
        const std::vector<GeoRaster>&     Rasters()  const { return m_rasters; }
        const std::vector<ImportedTrack>& Tracks()   const { return m_tracks; }
        // Warnings / skipped layers / unsupported items of the last loads, one line each.
        const std::vector<std::string>&   Messages() const { return m_messages; }
        // Decoder used for image formats not built in.
        void SetImageDecoder(ImageDecoder decoder) { m_imageDecoder = std::move(decoder); }
        // Human-readable list of every supported format (for an Open dialog / help text).
        static const char* SupportedFormats();
        static FileFormat  DetectFormat(const uint8_t* data, size_t size, const std::string& nameHint);   // magic bytes first, then the name
        // Bzip2 / zip helpers (the engine has no other decompressors).
        static bool Bunzip2(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, std::string* error = nullptr);

        // Frees the raw OSM data (the built world does not reference it).
        void ReleaseData() { m_data.Clear(); }

        const OSMDataSet&  Data() const      { return m_data; }
        const std::string& LastError() const { return m_error; }

        static FileFormat DetectFormat(const uint8_t* data, size_t size);

        // Low-poly tree model in local space (base at the origin, height 1, unit crown radius): append to your own buffers and scale
        // per TreeInstance.  Used by instancing renderers and by bakeTreeMeshes.
        static void BuildTreeModel(TreeKind kind, uint32_t crownRgba, uint32_t trunkRgba,
                                   std::vector<MeshVertex>& verts, std::vector<uint32_t>& indices);

        // Built-in inflate (RFC 1950 zlib / RFC 1951 raw deflate / RFC 1952 gzip).  Exposed because the engine has no other
        // decompressor; GPSTracking and other tools may reuse it.  expectedSize is a reserve hint (0 = unknown).
        static bool Inflate(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, size_t expectedSize, bool zlibHeader, std::string* error = nullptr);
        static bool Gunzip(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& out, std::string* error = nullptr);

    private:
        bool LoadXml(const uint8_t* data, size_t size);
        bool LoadPbf(const uint8_t* data, size_t size);
        bool Fail(const std::string& msg) const { m_error = msg; return false; }
        void Note(const std::string& msg) const { m_messages.push_back(msg); }

        // Foreign formats (OSMImporter.cpp, sections 11 - 16).
        bool AddDecoded(const uint8_t* data, size_t size, const std::string& name, const SourceOptions& opt, int depth);
        // One decoded file (not a container): loads it and merges the result; `resolve` fetches sidecar files (.dbf, .prj, images ...).
        bool AddMember(const uint8_t* data, size_t size, const std::string& name, const SourceOptions& opt, int depth,
                       const std::function<bool(const std::string&, std::vector<uint8_t>&)>& resolve);
        // Session / project files; zipData / zipList (a std::vector<ZipEntry> in the .cpp) describe the archive they came from, or are null.
        bool AddProject(const uint8_t* data, size_t size, const std::string& name, const std::string& baseDir, FileFormat fmt, const SourceOptions& opt,
                        int depth, const uint8_t* zipData, size_t zipSize, const void* zipList);
        void MergeData(OSMDataSet& src);
        void AddTrack(ImportedTrack&& t) { m_tracks.push_back(std::move(t)); }

        OSMDataSet               m_data;
        std::vector<GeoRaster>   m_rasters;
        std::vector<ImportedTrack> m_tracks;
        mutable std::vector<std::string> m_messages;
        ImageDecoder             m_imageDecoder;
        int                      m_sources = 0;                         // files merged so far (spaces the synthetic ids)
        mutable std::string      m_error;
    };
}
