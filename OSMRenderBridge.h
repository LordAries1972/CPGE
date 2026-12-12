// ================================================================================================
//  OSMRenderBridge.h  -  shows an imported OpenStreetMap world (OSMImporter.h) with the engine's vector renderers
//
//  OSMImporter / GPSTracking are renderer-agnostic; this optional header is the only glue to the engine's drawing code.
//  Everything goes through MyVectorRender::SubmitMesh (3D) and Renderer::DrawFilledPolygonBatch (2D), so it draws unchanged on
//  DirectX 11, DirectX 12, OpenGL, Vulkan and Metal, on every platform the engine builds for.  GPU renderers that want the raw
//  triangle lists can upload OSMWorld::chunks directly instead.
//
//  3D (perspective, lit, painter-sorted):
//      CPGEOsm::VectorMapScene scene;
//      CPGEOsm::BuildVectorMapScene(world, scene);                    // once, after BuildWorld (load-time cost)
//      ... per frame, between vr.BeginFrame / ApplyCamera and vr.Flush:
//      CPGEOsm::WaterAnimation water;  water.time = nowSeconds;      // waves, surf, whitecaps (optional: nullptr = still water)
//      CPGEOsm::SubmitVectorMapScene(vr, scene, world, cameraWorldPos, 2500.0f, 22000, 400.0f, 500.0f, 1200, &water);
//
//  2D (top-down vector map, heading-up or north-up, any zoom):
//      CPGEOsm::MapView2D view;  view.centreX = gpsState.predEast;  view.centreZ = gpsState.predNorth;  view.metresPerPixel = 1.5f;
//      view.rotationDeg = gpsState.headingDeg;  view.screenW = W;  view.screenH = H;
//      CPGEOsm::DrawVectorMap2D(renderer, world, view, true, &water);   // sea depth bands shimmer, isobaths pulse
//      CPGEOsm::DrawPositionMarker2D(renderer, view, gpsState.predEast, gpsState.predNorth, gpsState.headingDeg, MyColor(255, 60, 40));
//
//  Budgets: the vector pipeline queues at most MyVR::kMaxPolys faces a frame, so SubmitVectorMapScene draws nearest tiles first,
//  swaps distant terrain to coarser grids (1 / 2 / 4 / 8 cells per face) and stops at faceBudget.  Scratch buffers are static and
//  reused, so neither function allocates once warm.  Both are render-thread only.
//  Water: visible water pieces are re-animated every frame (only the ones actually queued, at their terrain LOD), and terrain
//  faces that lie completely under water are never built, so the sea costs no more faces than the seabed would have.
// ================================================================================================
#pragma once

#include "Includes.h"                    // global platform / renderer definitions (must come first)
#include "OSMImporter.h"
#include "Renderer.h"
#include "VectorRender.h"
#include "VectorShapes.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace CPGEOsm
{
    inline MyColor OsmColour(uint32_t rgba)
    {
        return MyColor(static_cast<uint8_t>(rgba & 0xFF), static_cast<uint8_t>((rgba >> 8) & 0xFF),
                       static_cast<uint8_t>((rgba >> 16) & 0xFF), static_cast<uint8_t>(rgba >> 24));
    }

    // One drawable piece: a mesh whose vertices are relative to `centre` (SubmitMesh culls on mesh.radius about it).
    struct VectorMapPiece
    {
        MyShapes::Mesh mesh;
        MyVector       centre;
        MeshLayer      layer = MeshLayer::Terrain;
        std::vector<uint32_t> nodes;                                // Water pieces: terrain node of every mesh vertex (animation)
    };

    struct VectorMapScene
    {
        static constexpr int kTerrainLods = 4;                      // 1, 2, 4, 8 grid cells per face
        std::vector<VectorMapPiece> terrain[kTerrainLods];          // same tile order in every LOD
        std::vector<VectorMapPiece> water[kTerrainLods];            // animated water, same tiles / LODs as terrain (often empty)
        std::vector<VectorMapPiece> pieces;                         // roads, rails, water, buildings, roofs, barriers (and baked trees)
        MyShapes::Mesh              treeMesh[3];                    // unit tree models per TreeKind, scaled per instance
        float                       tileSize = 256.0f;
    };

    namespace BridgeDetail
    {
        // Painter's-sort nudges (metres nearer than the face's own depth) so thin ground decals win against the terrain beneath.
        inline float LayerDepthBias(MeshLayer l)
        {
            switch (l)
            {
                case MeshLayer::Roads:     return 1.5f;
                case MeshLayer::Railways:  return 1.2f;
                case MeshLayer::Waterways: return 0.8f;
                case MeshLayer::Roofs:     return 0.05f;
                case MeshLayer::Water:     return 0.3f;             // over the banks it meets
                case MeshLayer::Contours:  return 0.6f;             // over the terrain, under roads
                case MeshLayer::DepthContours: return 0.9f;         // drawn on the water surface
                default:                   return 0.0f;
            }
        }

        // Moves the vertices into piece-local space about their bounding-box centre, then computes the culling radius.
        inline void Recentre(VectorMapPiece& p)
        {
            if (p.mesh.verts.empty()) return;
            MyVector lo = p.mesh.verts[0], hi = p.mesh.verts[0];
            for (const MyVector& v : p.mesh.verts)
            {
                lo.x = (std::min)(lo.x, v.x); lo.y = (std::min)(lo.y, v.y); lo.z = (std::min)(lo.z, v.z);
                hi.x = (std::max)(hi.x, v.x); hi.y = (std::max)(hi.y, v.y); hi.z = (std::max)(hi.z, v.z);
            }
            p.centre = MyVector((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
            for (MyVector& v : p.mesh.verts) v = MyVector(v.x - p.centre.x, v.y - p.centre.y, v.z - p.centre.z);
            MyShapes::FinalizeMesh(p.mesh);
        }

        inline MyShapes::Face MakeFace(std::initializer_list<int> idx, const MeshVertex& v, float depthBias)
        {
            MyShapes::Face f;
            f.idx.assign(idx.begin(), idx.end());
            f.normal     = MyVector(v.nx, v.ny, v.nz);
            f.fixedColor = true;                                    // the map's own colours, lit by the renderer
            f.color      = OsmColour(v.rgba);
            f.depthBias  = depthBias;
            return f;
        }

        inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

        // Packed 0xAABBGGRR helpers (the importer's own are private to OSMImporter.cpp).
        inline uint32_t MixRgba(uint32_t a, uint32_t b, float t)
        {
            uint32_t out = 0;
            for (int sh = 0; sh < 32; sh += 8)
            {
                const float ca = static_cast<float>((a >> sh) & 0xFF), cb = static_cast<float>((b >> sh) & 0xFF);
                const float v = ca + (cb - ca) * t;
                out |= static_cast<uint32_t>(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v)) << sh;
            }
            return out;
        }
        inline uint32_t ShadeRgba(uint32_t c, float k)
        {
            uint32_t out = c & 0xFF000000u;
            for (int sh = 0; sh < 24; sh += 8)
            {
                const float v = static_cast<float>((c >> sh) & 0xFF) * k;
                out |= static_cast<uint32_t>(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v)) << sh;
            }
            return out;
        }

        // Moves a water piece to animation time a.time: vertex heights from the swells, each face lit by the mean of its corner
        // normals and painted with the mean of its corner colours (depth tint, surf, whitecaps, sparkle).
        inline void AnimateWaterPiece(VectorMapPiece& p, const OSMWorld& w, const WaterAnimation& a)
        {
            static thread_local std::vector<float>    ys, ns;      // thread_local: the loader thread builds, the render thread animates
            static thread_local std::vector<uint32_t> cols;
            const size_t n = p.nodes.size();
            if (!n || n != p.mesh.verts.size()) return;
            ys.resize(n); ns.resize(n * 3); cols.resize(n);
            w.SampleWaterNodes(p.nodes.data(), n, a, ys.data(), ns.data(), cols.data());
            for (size_t k = 0; k < n; ++k) p.mesh.verts[k].y = ys[k] - p.centre.y;
            for (MyShapes::Face& f : p.mesh.faces)
            {
                float nx = 0.0f, ny = 0.0f, nz = 0.0f, cr = 0.0f, cg = 0.0f, cb = 0.0f;
                for (int vi : f.idx)
                {
                    const float* nn = &ns[static_cast<size_t>(vi) * 3];
                    nx += nn[0]; ny += nn[1]; nz += nn[2];
                    const uint32_t c = cols[static_cast<size_t>(vi)];
                    cr += static_cast<float>(c & 0xFF); cg += static_cast<float>((c >> 8) & 0xFF); cb += static_cast<float>((c >> 16) & 0xFF);
                }
                const float inv = 1.0f / static_cast<float>(f.idx.size()), nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (nl > 1e-6f) f.normal = MyVector(nx / nl, ny / nl, nz / nl);
                f.color = MyColor(static_cast<uint8_t>(cr * inv), static_cast<uint8_t>(cg * inv), static_cast<uint8_t>(cb * inv), 255);
            }
        }
    }

    // Converts the built world into vector-renderer meshes.  Load-time work: call it on the loader thread after BuildWorld.
    inline void BuildVectorMapScene(const OSMWorld& w, VectorMapScene& s, float tileSize = 256.0f)
    {
        using namespace BridgeDetail;
        constexpr size_t kVertCap = static_cast<size_t>(MyVR::kMaxMeshVerts) - 8;

        for (auto& t : s.terrain) t.clear();
        for (auto& t : s.water) t.clear();
        s.pieces.clear();
        s.tileSize = tileSize;

        // ---- terrain: quads straight from the height field at four strides (one 4-sided face per quad) -------------------------
        const Terrain& T = w.terrain;
        const bool hasWater = T.surfaceKind.size() == T.height.size() && T.shoreDist.size() == T.height.size() &&
                              T.waterLevel.size() == T.height.size();
        // Wet = under water (bank nodes carry a water kind too, but shoreDist 0).
        auto wet = [&](size_t k) { return hasWater && T.surfaceKind[k] != 0 && T.shoreDist[k] > 0.0f; };
        if (T.cols >= 2 && T.rows >= 2 && T.rgba.size() == T.height.size())
        {
            const int cpt = (std::max)(1, static_cast<int>(std::lround(tileSize / T.cell)));
            std::vector<int> local;                                     // node -> water piece vertex (+1), per tile
            for (int tj = 0; tj < T.rows - 1; tj += cpt)
                for (int ti = 0; ti < T.cols - 1; ti += cpt)
                {
                    const int i1 = (std::min)(ti + cpt, T.cols - 1), j1 = (std::min)(tj + cpt, T.rows - 1);
                    for (int lod = 0; lod < VectorMapScene::kTerrainLods; ++lod)
                    {
                        const int step = 1 << lod;
                        VectorMapPiece p;
                        p.layer = MeshLayer::Terrain;
                        for (int j = tj; j < j1; j += step)
                            for (int i = ti; i < i1; i += step)
                            {
                                const int ia = i, ib = (std::min)(i + step, i1), ja = j, jb = (std::min)(j + step, j1);
                                // Seabed / lake bed fully covered by the water piece: never drawn, so not built.
                                if (wet(static_cast<size_t>(ja) * T.cols + ia) && wet(static_cast<size_t>(ja) * T.cols + ib) &&
                                    wet(static_cast<size_t>(jb) * T.cols + ia) && wet(static_cast<size_t>(jb) * T.cols + ib))
                                    continue;
                                auto vert = [&](int x, int z)
                                {
                                    return MyVector(T.originX + static_cast<float>(x) * T.cell, T.height[static_cast<size_t>(z) * T.cols + x],
                                                    T.originZ + static_cast<float>(z) * T.cell);
                                };
                                const MyVector a = vert(ia, ja), b = vert(ib, ja), c = vert(ib, jb), d = vert(ia, jb);
                                // Normal from the diagonals, forced upward (terrain is seen from above).
                                const MyVector d1(c.x - a.x, c.y - a.y, c.z - a.z), d2(d.x - b.x, d.y - b.y, d.z - b.z);
                                MyVector n(d1.y * d2.z - d1.z * d2.y, d1.z * d2.x - d1.x * d2.z, d1.x * d2.y - d1.y * d2.x);
                                if (n.y < 0.0f) n = MyVector(-n.x, -n.y, -n.z);
                                const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                                if (len < 1e-9f) continue;
                                const int base = static_cast<int>(p.mesh.verts.size());
                                p.mesh.verts.push_back(a); p.mesh.verts.push_back(b); p.mesh.verts.push_back(c); p.mesh.verts.push_back(d);
                                MyShapes::Face f;
                                f.idx = { base, base + 1, base + 2, base + 3 };
                                f.normal = MyVector(n.x / len, n.y / len, n.z / len);
                                f.fixedColor = true;
                                f.color = OsmColour(T.rgba[static_cast<size_t>(ja) * T.cols + ia]);
                                p.mesh.faces.push_back(std::move(f));
                            }
                        Recentre(p);
                        s.terrain[lod].push_back(std::move(p));

                        // Water over the same tile at the same stride: shared vertices (one per node) so the animation samples
                        // each node once; every cell touching water whose corners all carry a water level.
                        VectorMapPiece wp;
                        wp.layer = MeshLayer::Water;
                        if (hasWater)
                        {
                            const int lw = i1 - ti + 1;
                            local.assign(static_cast<size_t>(lw) * static_cast<size_t>(j1 - tj + 1), 0);
                            auto wv = [&](int x, int z) -> int
                            {
                                int& slot = local[static_cast<size_t>(z - tj) * lw + (x - ti)];
                                if (!slot)
                                {
                                    const size_t k = static_cast<size_t>(z) * T.cols + x;
                                    wp.mesh.verts.push_back(MyVector(T.originX + static_cast<float>(x) * T.cell, T.waterLevel[k], T.originZ + static_cast<float>(z) * T.cell));
                                    wp.nodes.push_back(static_cast<uint32_t>(k));
                                    slot = static_cast<int>(wp.mesh.verts.size());
                                }
                                return slot - 1;
                            };
                            for (int j = tj; j < j1; j += step)
                                for (int i = ti; i < i1; i += step)
                                {
                                    const int ia = i, ib = (std::min)(i + step, i1), ja = j, jb = (std::min)(j + step, j1);
                                    const size_t k00 = static_cast<size_t>(ja) * T.cols + ia, k10 = static_cast<size_t>(ja) * T.cols + ib;
                                    const size_t k11 = static_cast<size_t>(jb) * T.cols + ib, k01 = static_cast<size_t>(jb) * T.cols + ia;
                                    if (!wet(k00) && !wet(k10) && !wet(k11) && !wet(k01)) continue;
                                    if (!T.surfaceKind[k00] || !T.surfaceKind[k10] || !T.surfaceKind[k11] || !T.surfaceKind[k01]) continue;
                                    if (wp.mesh.verts.size() + 4 > kVertCap) continue;      // cap: 32 x 32 tiles never get here
                                    MyShapes::Face f;
                                    f.idx = { wv(ia, ja), wv(ib, ja), wv(ib, jb), wv(ia, jb) };   // same order as the terrain quads
                                    f.normal = MyVector(0.0f, 1.0f, 0.0f);
                                    f.fixedColor = true;
                                    f.depthBias = LayerDepthBias(MeshLayer::Water);
                                    wp.mesh.faces.push_back(std::move(f));
                                }
                            if (!wp.mesh.faces.empty())
                            {
                                Recentre(wp);
                                wp.mesh.radius += 3.0f;                     // waves move the vertices: keep culling conservative
                                AnimateWaterPiece(wp, w, WaterAnimation());  // initial heights / colours (time 0)
                            }
                        }
                        s.water[lod].push_back(std::move(wp));          // pushed even when empty: index = terrain tile index
                    }
                }
        }

        // ---- every other layer: triangles from the chunks, (0,1,2)(0,2,3) pairs merged back into quads -------------------------
        for (const MeshChunk& c : w.chunks)
        {
            if (c.layer == MeshLayer::Terrain || c.layer == MeshLayer::Water) continue;   // both built from the grid above
            const float bias = LayerDepthBias(c.layer);
            VectorMapPiece p;
            p.layer = c.layer;
            auto flush = [&]()
            {
                if (p.mesh.faces.empty()) return;
                Recentre(p);
                s.pieces.push_back(std::move(p));
                p = VectorMapPiece();
                p.layer = c.layer;
            };
            const size_t nt = c.indices.size() / 3;
            for (size_t t = 0; t < nt; ++t)
            {
                const uint32_t* a = &c.indices[t * 3];
                const bool quad = t + 1 < nt && c.indices[(t + 1) * 3] == a[0] && c.indices[(t + 1) * 3 + 1] == a[2];
                const size_t need = quad ? 4 : 3;
                if (p.mesh.verts.size() + need > kVertCap) flush();
                const int base = static_cast<int>(p.mesh.verts.size());
                const MeshVertex& v0 = c.verts[a[0]];
                for (int k = 0; k < 3; ++k) { const MeshVertex& v = c.verts[a[k]]; p.mesh.verts.push_back(MyVector(v.x, v.y, v.z)); }
                if (quad)
                {
                    const MeshVertex& v3 = c.verts[c.indices[(t + 1) * 3 + 2]];
                    p.mesh.verts.push_back(MyVector(v3.x, v3.y, v3.z));
                    p.mesh.faces.push_back(MakeFace({ base, base + 1, base + 2, base + 3 }, v0, bias));
                    ++t;
                }
                else p.mesh.faces.push_back(MakeFace({ base, base + 1, base + 2 }, v0, bias));
            }
            flush();
        }

        // ---- tree models (unit size) ---------------------------------------------------------------------------------------------
        for (int k = 0; k < 3; ++k)
        {
            std::vector<MeshVertex> verts;
            std::vector<uint32_t> idx;
            OSMImporter::BuildTreeModel(static_cast<TreeKind>(k),
                                        w.groundRgba[static_cast<int>(k == 1 ? GroundClass::ForestNeedle : GroundClass::ForestBroad)], 0xFF3C526Eu, verts, idx);
            MyShapes::Mesh& m = s.treeMesh[k];
            m = MyShapes::Mesh();
            for (size_t t = 0; t + 2 < idx.size(); t += 3)
            {
                const int base = static_cast<int>(m.verts.size());
                for (int j = 0; j < 3; ++j) { const MeshVertex& v = verts[idx[t + j]]; m.verts.push_back(MyVector(v.x, v.y, v.z)); }
                m.faces.push_back(BridgeDetail::MakeFace({ base, base + 1, base + 2 }, verts[idx[t]], 0.0f));
            }
            MyShapes::FinalizeMesh(m);
        }
    }

    // Queues the visible part of the map, nearest first.  viewDistance: tiles beyond this are skipped.  lodDistance: terrain at
    // this distance and beyond uses one coarser grid per doubling.  water: when given, every queued water piece is animated to
    // water->time first (the scene is modified, hence non-const).  Returns the number of faces queued.
    inline size_t SubmitVectorMapScene(MyVR::MyVectorRender& vr, VectorMapScene& s, const OSMWorld& w, const MyVector& camPos,
                                       float viewDistance = 2500.0f, size_t faceBudget = 22000, float lodDistance = 400.0f,
                                       float treeDistance = 500.0f, size_t maxTrees = 1200, const WaterAnimation* water = nullptr)
    {
        // Scratch: (distance, encoded piece).  Encoding: (lod + 1) << 28 | index for terrain, the same | 1 << 27 for the tile's
        // water, plain index for other pieces.
        static std::vector<std::pair<float, uint32_t>> order;
        static std::vector<std::pair<float, uint32_t>> treeOrder;
        order.clear();
        const MyGeom::Mat3 ident = MyGeom::Mat3::FromQuat(MyQuaternion::Identity());
        const MyVector one(1.0f, 1.0f, 1.0f);
        auto distTo = [&](const VectorMapPiece& p)
        {
            const float dx = p.centre.x - camPos.x, dy = p.centre.y - camPos.y, dz = p.centre.z - camPos.z;
            return (std::max)(0.0f, std::sqrt(dx * dx + dy * dy + dz * dz) - p.mesh.radius);
        };

        const std::vector<VectorMapPiece>& t0 = s.terrain[0];
        for (uint32_t i = 0; i < t0.size(); ++i)
        {
            // Open-sea tiles have no terrain faces at all (the seabed is hidden): measure them by their water piece.
            const bool dryEmpty = t0[i].mesh.faces.empty();
            if (dryEmpty && (i >= s.water[0].size() || s.water[0][i].mesh.faces.empty())) continue;
            const float d = distTo(dryEmpty ? s.water[0][i] : t0[i]);
            if (d > viewDistance) continue;
            int lod = 0;
            for (float lim = lodDistance; d > lim && lod < VectorMapScene::kTerrainLods - 1; lim *= 2.0f) ++lod;
            order.emplace_back(d, (static_cast<uint32_t>(lod + 1) << 28) | i);
            if (i < s.water[lod].size() && !s.water[lod][i].mesh.faces.empty())
                order.emplace_back(d, (static_cast<uint32_t>(lod + 1) << 28) | (1u << 27) | i);
        }
        for (uint32_t i = 0; i < s.pieces.size(); ++i)
        {
            const float d = distTo(s.pieces[i]);
            if (d <= viewDistance) order.emplace_back(d, i);
        }
        std::sort(order.begin(), order.end(), [](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) { return a.first < b.first; });

        size_t faces = 0;
        for (const auto& o : order)
        {
            const uint32_t lodTag = o.second >> 28, isWater = (o.second >> 27) & 1u, idx = o.second & 0x07FFFFFFu;
            VectorMapPiece& p = lodTag ? (isWater ? s.water[lodTag - 1][idx] : s.terrain[lodTag - 1][idx]) : s.pieces[idx];
            if (p.mesh.faces.empty()) continue;                                // all-water tile: no terrain at this LOD
            if (faces + p.mesh.faces.size() > faceBudget) continue;          // a smaller, farther piece may still fit
            if (isWater && water) BridgeDetail::AnimateWaterPiece(p, w, *water);   // only what is actually drawn
            vr.SubmitMesh(p.mesh, ident, one, p.centre, MyColor(255, 255, 255), false, true);
            faces += p.mesh.faces.size();
        }

        // Trees: nearest instances only (each is a tiny mesh; the far ones would be sub-pixel anyway).
        treeOrder.clear();
        const float td2 = treeDistance * treeDistance;
        for (uint32_t i = 0; i < w.trees.size(); ++i)
        {
            const TreeInstance& t = w.trees[i];
            const float dx = t.x - camPos.x, dz = t.z - camPos.z, d2 = dx * dx + dz * dz;
            if (d2 < td2) treeOrder.emplace_back(d2, i);
        }
        if (treeOrder.size() > maxTrees)
        {
            std::nth_element(treeOrder.begin(), treeOrder.begin() + static_cast<std::ptrdiff_t>(maxTrees), treeOrder.end(),
                             [](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) { return a.first < b.first; });
            treeOrder.resize(maxTrees);
        }
        for (const auto& o : treeOrder)
        {
            const TreeInstance& t = w.trees[o.second];
            const MyShapes::Mesh& m = s.treeMesh[static_cast<int>(t.kind)];
            if (faces + m.faces.size() > faceBudget) break;
            vr.SubmitMesh(m, ident, MyVector(t.radius, t.height, t.radius), MyVector(t.x, t.y, t.z), MyColor(255, 255, 255));
            faces += m.faces.size();
        }
        return faces;
    }

    // ================================================================================================================================
    //  2D MAP
    // ================================================================================================================================
    struct MapView2D
    {
        float centreX = 0.0f, centreZ = 0.0f;      // world point shown at the screen centre (local metres)
        float metresPerPixel = 2.0f;               // zoom
        float rotationDeg = 0.0f;                  // 0 = north up; pass the travel heading for heading-up
        float screenX = 0.0f, screenY = 0.0f, screenW = 800.0f, screenH = 600.0f;   // target rectangle (pixels)

        // World (x east, z north) -> screen pixels.
        Vector2 ToScreen(float x, float z) const
        {
            const float rad = rotationDeg * 0.0174532925f, c = std::cos(rad), s = std::sin(rad);
            const float dx = x - centreX, dz = z - centreZ;
            const float rx = dx * c - dz * s, rz = dx * s + dz * c;
            return Vector2(screenX + screenW * 0.5f + rx / metresPerPixel, screenY + screenH * 0.5f - rz / metresPerPixel);
        }
    };

    // Draws ground colours (run-length merged terrain rows), then every map line as a thick strip, minor features first.
    // Building footprints show as outlines.  All fills are batched per colour.  Water is drawn in depth bands (sea) with a
    // slow diagonal shimmer, and isobaths pulse, when `water` is given (its time / palette); nullptr = static chart colours.
    inline void DrawVectorMap2D(Renderer& r, const OSMWorld& w, const MapView2D& v, bool drawGround = true, const WaterAnimation* water = nullptr)
    {
        static std::vector<Vector2>        pts;
        static std::vector<const Vector2*> polys;
        static std::vector<int>            counts;
        static std::vector<uint32_t>       quadColour;           // colour per queued quad (parallel to pts / 4)

        const float mpp = (std::max)(1e-3f, v.metresPerPixel);
        const float rad = v.rotationDeg * 0.0174532925f, rc = std::cos(rad), rs = std::sin(rad);
        // Visible world radius (the screen diagonal) for culling.
        const float viewR = 0.5f * std::sqrt(v.screenW * v.screenW + v.screenH * v.screenH) * mpp;
        auto toScreen = [&](float x, float z)
        {
            const float dx = x - v.centreX, dz = z - v.centreZ;
            return Vector2(v.screenX + v.screenW * 0.5f + (dx * rc - dz * rs) / mpp, v.screenY + v.screenH * 0.5f - (dx * rs + dz * rc) / mpp);
        };
        // Sorts the queued quads by colour and issues one batched fill per colour.
        auto flushQuads = [&]()
        {
            const size_t nq = quadColour.size();
            if (!nq) return;
            static std::vector<uint32_t> idx;
            idx.resize(nq);
            for (uint32_t i = 0; i < nq; ++i) idx[i] = i;
            std::sort(idx.begin(), idx.end(), [&](uint32_t a, uint32_t b) { return quadColour[a] < quadColour[b]; });
            size_t k = 0;
            while (k < nq)
            {
                const uint32_t col = quadColour[idx[k]];
                polys.clear(); counts.clear();
                for (; k < nq && quadColour[idx[k]] == col; ++k) { polys.push_back(&pts[static_cast<size_t>(idx[k]) * 4]); counts.push_back(4); }
                r.DrawFilledPolygonBatch(polys.data(), counts.data(), static_cast<int>(polys.size()), OsmColour(col));
            }
            pts.clear();
            quadColour.clear();
        };

        // ---- ground --------------------------------------------------------------------------------------------------------------
        const Terrain& T = w.terrain;
        const WaterAnimation wa = water ? *water : WaterAnimation();
        const float time = water ? water->time * water->speed : 0.0f;
        const bool waterFields = T.surfaceKind.size() == T.ground.size() && T.waterLevel.size() == T.ground.size();
        const float vs = T.verticalScale > 0.0f ? T.verticalScale : 1.0f;
        // Display colour of one node: land-use colour, or water in 5 depth bands with a 3-level shimmer (quantised so that the
        // row runs still merge into long quads).
        // Imagery import (GeoTIFF / world-file image / tiles): dry nodes take their colour from the imagery-derived node colours.  The
        // low 3 bits of each channel are dropped so neighbouring nodes still merge into long runs (few batched quads).
        const bool imagery = w.texture.fromImagery && T.rgba.size() == T.ground.size();
        auto nodeRgba = [&](int i, int j) -> uint32_t
        {
            const size_t k = static_cast<size_t>(j) * T.cols + i;
            const GroundClass g = T.ground[k];
            if ((g != GroundClass::Sea && g != GroundClass::Water) || !waterFields || !T.surfaceKind[k])
                return imagery ? (T.rgba[k] & 0xFFF8F8F8u) : w.groundRgba[static_cast<int>(g)];
            uint32_t c = wa.lakeRgba;
            if (g == GroundClass::Sea)
            {
                const float depth = (std::max)(0.0f, (T.waterLevel[k] - T.height[k]) / vs);
                const float band = std::floor(BridgeDetail::Clamp01(depth / (std::max)(1.0f, wa.deepAt)) * 5.0f) / 5.0f;
                c = BridgeDetail::MixRgba(wa.shallowRgba, wa.deepRgba, band);
            }
            if (water)
            {
                const float x = T.originX + static_cast<float>(i) * T.cell, z = T.originZ + static_cast<float>(j) * T.cell;
                const float sh = std::sin(x * 0.013f + z * 0.009f + time * 0.9f);
                c = BridgeDetail::ShadeRgba(c, sh > 0.6f ? 1.06f : (sh < -0.6f ? 0.95f : 1.0f));
            }
            return c;
        };
        if (drawGround && T.cols >= 2 && T.ground.size() == static_cast<size_t>(T.cols) * T.rows)
        {
            // Sample at most about one node per 2 pixels; each row becomes runs of equal ground class.
            const int stride = (std::max)(1, static_cast<int>(std::ceil(2.0f * mpp / T.cell)));
            const float half = 0.5f * T.cell * static_cast<float>(stride);
            for (int j = 0; j < T.rows; j += stride)
            {
                const float z = T.originZ + static_cast<float>(j) * T.cell;
                if (std::fabs(z - v.centreZ) > viewR + half) continue;
                int i = 0;
                while (i < T.cols)
                {
                    const uint32_t col = nodeRgba(i, j);
                    int e = i + stride;
                    while (e < T.cols && nodeRgba(e, j) == col) e += stride;
                    const float x0 = T.originX + static_cast<float>(i) * T.cell - half;
                    const float x1 = T.originX + static_cast<float>((std::min)(e, T.cols) - stride) * T.cell + half;
                    if (x1 >= v.centreX - viewR && x0 <= v.centreX + viewR)
                    {
                        pts.push_back(toScreen(x0, z - half)); pts.push_back(toScreen(x1, z - half));
                        pts.push_back(toScreen(x1, z + half)); pts.push_back(toScreen(x0, z + half));
                        quadColour.push_back(col);
                    }
                    i = e;
                }
            }
            flushQuads();
        }

        // ---- lines, in a fixed class order: outlines and water first, major roads last (on top) ------------------------------------
        static const LineClass kOrder[] =
        {
            LineClass::DepthContour, LineClass::Contour, LineClass::Boundary, LineClass::AreaOutline, LineClass::BuildingOutline, LineClass::Coastline,
            LineClass::Drain, LineClass::Stream, LineClass::Canal, LineClass::River, LineClass::Hedge, LineClass::Fence, LineClass::Wall,
            LineClass::RetainingWall, LineClass::CityWall, LineClass::Cliff, LineClass::Ridge, LineClass::TreeRow, LineClass::PowerLine,
            LineClass::Runway, LineClass::Taxiway, LineClass::Path, LineClass::Footway, LineClass::Steps, LineClass::Cycleway,
            LineClass::Track, LineClass::Pedestrian, LineClass::Service, LineClass::Residential, LineClass::Subway, LineClass::Tram,
            LineClass::LightRail, LineClass::Rail, LineClass::Tertiary, LineClass::Secondary, LineClass::Primary, LineClass::Trunk,
            LineClass::Motorway, LineClass::GpsTrack                 // imported GPS traces draw on top of everything
        };
        const float x0 = v.centreX - viewR, x1 = v.centreX + viewR, z0 = v.centreZ - viewR, z1 = v.centreZ + viewR;
        for (LineClass cls : kOrder)
        {
            const uint32_t classCol = w.lineRgba[static_cast<int>(cls)];
            const bool iso = cls == LineClass::Contour || cls == LineClass::DepthContour;
            for (const MapLine& l : w.lines)
            {
                if (l.cls != cls || (l.tunnel && cls <= LineClass::Pedestrian)) continue;
                // Contours keep a fixed pixel width at every zoom (index lines bolder); other lines scale with the map.
                // GPS traces keep a fixed pixel width at every zoom (they have no ground width).
                const float hw = iso ? (l.major ? 0.9f : 0.5f) : (cls == LineClass::GpsTrack ? 1.6f : (std::max)(0.6f, 0.5f * l.width / mpp));
                uint32_t col = classCol;
                if (iso && l.major) col = BridgeDetail::ShadeRgba(col, cls == LineClass::Contour ? 0.72f : 1.18f);
                if (cls == LineClass::DepthContour && water)
                {
                    // Isobaths pulse outwards from the shore: brightness wave by depth, quantised to 4 steps (few batches).
                    const float pulse = std::sin(time * 1.5f + l.value * 0.08f);
                    col = BridgeDetail::ShadeRgba(col, 1.0f + 0.06f * std::floor(pulse * 2.0f + 2.0f));
                }
                const Vec2* p = &w.linePoints[l.first];
                for (uint32_t i = 0; i + 1 < l.count; ++i)
                {
                    const Vec2 a = p[i], b = p[i + 1];
                    if ((a.x < x0 && b.x < x0) || (a.x > x1 && b.x > x1) || (a.z < z0 && b.z < z0) || (a.z > z1 && b.z > z1)) continue;
                    const Vector2 sa = toScreen(a.x, a.z), sb = toScreen(b.x, b.z);
                    float dx = sb.x - sa.x, dy = sb.y - sa.y;
                    const float len = std::sqrt(dx * dx + dy * dy);
                    if (len < 0.25f) continue;
                    // Strip quad, extended by half a width at each end so consecutive segments join without notches.
                    dx /= len; dy /= len;
                    const float nx = -dy * hw, ny = dx * hw, ex = dx * hw, ey = dy * hw;
                    pts.push_back(Vector2(sa.x - ex + nx, sa.y - ey + ny)); pts.push_back(Vector2(sb.x + ex + nx, sb.y + ey + ny));
                    pts.push_back(Vector2(sb.x + ex - nx, sb.y + ey - ny)); pts.push_back(Vector2(sa.x - ex - nx, sa.y - ey - ny));
                    quadColour.push_back(col);
                }
            }
            flushQuads();                                             // per class: keeps the class draw order
        }
    }

    // A navigation arrow at a world position (e.g. GPSTracking's predicted position), pointing along headingDeg.
    inline void DrawPositionMarker2D(Renderer& r, const MapView2D& v, float x, float z, float headingDeg, const MyColor& colour, float sizePx = 14.0f)
    {
        const Vector2 c = v.ToScreen(x, z);
        // Screen angle: heading is clockwise from north; the view rotation turns the whole map.
        const float a = (headingDeg - v.rotationDeg) * 0.0174532925f;
        const float sx = std::sin(a), sy = -std::cos(a);                  // screen y grows downward
        const Vector2 tip(c.x + sx * sizePx, c.y + sy * sizePx);
        const Vector2 left(c.x - sx * sizePx * 0.6f + sy * sizePx * 0.65f, c.y - sy * sizePx * 0.6f - sx * sizePx * 0.65f);
        const Vector2 right(c.x - sx * sizePx * 0.6f - sy * sizePx * 0.65f, c.y - sy * sizePx * 0.6f + sx * sizePx * 0.65f);
        const Vector2 notch(c.x - sx * sizePx * 0.25f, c.y - sy * sizePx * 0.25f);
        const Vector2 halfA[3] = { tip, left, notch }, halfB[3] = { tip, notch, right };     // two convex halves of the arrow
        r.DrawFilledPolygon(halfA, 3, colour);
        r.DrawFilledPolygon(halfB, 3, colour);
    }
}
