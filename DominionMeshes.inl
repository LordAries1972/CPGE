// ================================================================================================
//  DOMINION MODELS (included by VectorShapes.cpp, inside namespace MyShapes, so it can use the mesh builders above).
//  BuildDominion fills one detailed mesh for every Dominion BUILDING (38, in RtBld order) and one for every UNIT (45, in RtUnitT order); BuildDominionNuke builds the warhead.  The footprint is centred on the origin and the
//  building stands on y = 0 (a 3 x 3 fortress spans +-1.5, a 2 x 2 building +-1, the 1 x 1 wall +-0.5); units face +X and stand on y = 0 (aircraft are modelled at y = 0 too: the game lifts them).
//  Parts that carry the TEAM colour use the instance colour (fixedColor = false); everything else has its own fixed colour, and lit windows / lamps are self-lit glow faces.
//  The moving parts (the drill, turrets, radar dishes, flags, rotor blades) are drawn separately by the game, on top of these.
// ================================================================================================
namespace DomMesh
{
    const MyColor kWhite(255, 255, 255, 255);
    const MyColor kStone(138, 142, 154, 255), kStoneD(96, 100, 114, 255), kConc(168, 172, 182, 255), kSteel(176, 182, 196, 255), kSteelD(70, 74, 88, 255), kDark(26, 28, 36, 255);
    const MyColor kRust(150, 100, 72, 255), kGlass(120, 176, 214, 255), kYellow(244, 204, 44, 255), kRed(214, 52, 46, 255), kGreen(80, 220, 130, 255), kLamp(255, 226, 150, 255), kWhiteC(236, 240, 246, 255);
    const MyColor kSkin(232, 190, 154, 255), kOlive(78, 96, 66, 255), kKhaki(150, 140, 100, 255), kBlack(30, 30, 34, 255), kOrange(238, 140, 40, 255);

    // ROUNDED (high detail) construction: while set, solid boxes get curved vertical corners and a curved top edge, and cylinders get twice the sides and a bevelled rim.  The stepped facets
    // catch the light in graded tones, which reads as smooth, solid 3D.  Small parts stay plain boxes; a mesh close to the vertex limit stops rounding.
    bool s_round = false;
    constexpr size_t kRoundVertLimit = 8800;
    bool RoundBox(Mesh& m, float cx, float cy, float cz, float hx, float hy, float hz, const MyColor& c, bool team, float tone)
    {
        const float least = (std::min)(hx, hz);
        if (!s_round || least < 0.075f || hy < 0.03f || m.verts.size() > kRoundVertLimit) return false;
        const float corner = (std::min)((std::min)(least * 0.45f, 0.13f), hy * 1.4f), bevel = corner * 0.55f;
        // four rings from the foot to the top: straight wall, then two steps curving in over the top edge
        const float ringY[4] = { cy - hy, cy + hy - bevel, cy + hy - bevel * 0.29f, cy + hy };
        const float inset[4] = { 0.0f, 0.0f, bevel * 0.29f, bevel };
        static const float kCos[3] = { 1.0f, 0.70710678f, 0.0f }, kSin[3] = { 0.0f, 0.70710678f, 1.0f };
        const int base = static_cast<int>(m.verts.size()), n = 12;
        for (int ring = 0; ring < 4; ++ring)
            for (int q = 0; q < 4; ++q)
                for (int s = 0; s < 3; ++s)
                {
                    // walking round the outline: quadrant q turns the arc a further quarter
                    const float ax = (q == 0) ? kCos[s] : ((q == 1) ? -kSin[s] : ((q == 2) ? -kCos[s] : kSin[s]));
                    const float az = (q == 0) ? kSin[s] : ((q == 1) ? kCos[s] : ((q == 2) ? -kSin[s] : -kCos[s]));
                    const float ox = (q == 0 || q == 3) ? hx - corner : -(hx - corner), oz = (q < 2) ? hz - corner : -(hz - corner), r = corner - inset[ring];
                    m.verts.push_back(MyVector(cx + ox + ax * r, ringY[ring], cz + oz + az * r));
                }
        const MyVector mid(cx, cy, cz);
        for (int ring = 0; ring < 3; ++ring)
            for (int i = 0; i < n; ++i)
            {
                const int j = (i + 1) % n, a = base + ring * n, b = a + n;
                AddFaceAuto(m, { a + i, a + j, b + j, b + i }, mid, tone, !team, c);
            }
        std::vector<int> top, foot; for (int i = 0; i < n; ++i) { top.push_back(base + 3 * n + i); foot.push_back(base + i); }
        AddFaceVec(m, top, mid, tone * 1.06f, !team, c); AddFaceVec(m, foot, mid, tone * 0.7f, !team, c);
        return true;
    }
    // a team-coloured box (centre, half extents), tone scales the colour
    void T(Mesh& m, float cx, float cy, float cz, float hx, float hy, float hz, float tone = 1.0f) { if (!RoundBox(m, cx, cy, cz, hx, hy, hz, kWhite, true, tone)) AddBoxFaces(m, MyVector(cx, cy, cz), MyVector(hx, hy, hz), tone, false, kWhite); }
    // a fixed-colour box
    void B(Mesh& m, float cx, float cy, float cz, float hx, float hy, float hz, const MyColor& c, float tone = 1.0f) { if (!RoundBox(m, cx, cy, cz, hx, hy, hz, c, false, tone)) AddBoxFaces(m, MyVector(cx, cy, cz), MyVector(hx, hy, hz), tone, true, c); }
    // a self-lit box (windows, lamps, screens)
    void G(Mesh& m, float cx, float cy, float cz, float hx, float hy, float hz, const MyColor& c) { AddBoxFaces(m, MyVector(cx, cy, cz), MyVector(hx, hy, hz), 1.0f, true, c); MarkGlow(m, 6, c); }
    // a rod / strut between two points
    void R(Mesh& m, float ax, float ay, float az, float bx, float by, float bz, float r, const MyColor& c, float tone = 1.0f) { AddBar(m, MyVector(ax, ay, az), MyVector(bx, by, bz), r, r, c, tone); }
    // a (tapered) vertical cylinder from y0 up by h: r0 at the bottom, r1 at the top (r1 ~ 0 makes a cone); team = take the team colour
    void Y(Mesh& m, float cx, float y0, float cz, float r0, float r1, float h, const MyColor& c, bool team = false, float tone = 1.0f, int n = 8)
    {
        const bool smooth = s_round && (std::max)(r0, r1) >= 0.07f && m.verts.size() <= kRoundVertLimit;
        if (smooth) n = (std::min)(24, n * 2);
        if (smooth && r1 >= 0.07f && h >= 0.06f)                                          // a bevelled rim: the wall stops short and a narrow cone curves it into the top
        {
            const float bevel = (std::min)(0.035f, h * 0.35f);
            const int rim = static_cast<int>(m.verts.size());
            for (int ring = 0; ring < 3; ++ring)
            {
                const float rr = (ring == 0) ? r0 : ((ring == 1) ? r1 : r1 - bevel), yy = (ring == 0) ? y0 : ((ring == 1) ? y0 + h - bevel : y0 + h);
                for (int k = 0; k < n; ++k) { const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(n); m.verts.push_back(MyVector(cx + FastTrig::Cos(a) * rr, yy, cz + FastTrig::Sin(a) * rr)); }
            }
            const MyVector centre(cx, y0 + h * 0.5f, cz);
            for (int ring = 0; ring < 2; ++ring)
                for (int k = 0; k < n; ++k) { const int j = (k + 1) % n, a = rim + ring * n, b = a + n; AddFaceAuto(m, { a + k, a + j, b + j, b + k }, centre, tone, !team, c); }
            std::vector<int> cap; for (int k = 0; k < n; ++k) cap.push_back(rim + 2 * n + k);
            AddFaceVec(m, cap, centre, tone * 1.1f, !team, c);
            return;
        }
        const int base = static_cast<int>(m.verts.size());
        for (int k = 0; k < n; ++k) { const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(n); m.verts.push_back(MyVector(cx + FastTrig::Cos(a) * r0, y0, cz + FastTrig::Sin(a) * r0)); }
        for (int k = 0; k < n; ++k) { const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(n); m.verts.push_back(MyVector(cx + FastTrig::Cos(a) * r1, y0 + h, cz + FastTrig::Sin(a) * r1)); }
        const MyVector mid(cx, y0 + h * 0.5f, cz);
        for (int k = 0; k < n; ++k) { const int j = (k + 1) % n; AddFaceAuto(m, { base + k, base + j, base + n + j, base + n + k }, mid, tone, !team, c); }
        std::vector<int> top; for (int k = 0; k < n; ++k) top.push_back(base + n + k);
        if (r1 > 0.004f) AddFaceVec(m, top, mid, tone * 1.1f, !team, c);
    }
    // a horizontal cylinder along X (tanks, barrels, pipes): from x0 to x1 at height y, z; radius r
    void X(Mesh& m, float x0, float x1, float y, float z, float r, const MyColor& c, bool team = false, float tone = 1.0f, int n = 8)
    {
        const int base = static_cast<int>(m.verts.size());
        for (int k = 0; k < n; ++k) { const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(n); m.verts.push_back(MyVector(x0, y + FastTrig::Cos(a) * r, z + FastTrig::Sin(a) * r)); }
        for (int k = 0; k < n; ++k) { const float a = 6.2831853f * static_cast<float>(k) / static_cast<float>(n); m.verts.push_back(MyVector(x1, y + FastTrig::Cos(a) * r, z + FastTrig::Sin(a) * r)); }
        const MyVector mid((x0 + x1) * 0.5f, y, z);
        for (int k = 0; k < n; ++k) { const int j = (k + 1) % n; AddFaceAuto(m, { base + k, base + j, base + n + j, base + n + k }, mid, tone, !team, c); }
        std::vector<int> a0, a1; for (int k = 0; k < n; ++k) { a0.push_back(base + k); a1.push_back(base + n + k); }
        AddFaceVec(m, a0, mid, tone * 0.8f, !team, c); AddFaceVec(m, a1, mid, tone, !team, c);
    }
    // a pitched / hipped roof: eaves rectangle (hx, hz) at y0 rising to a ridge rectangle (rx, rz) at y0 + h
    void Roof(Mesh& m, float cx, float y0, float cz, float hx, float hz, float rx, float rz, float h, const MyColor& c, bool team = false, float tone = 1.0f)
    {
        AddTaper(m, MyVector(cx, y0, cz), hx, hz, MyVector(cx, y0 + h, cz), rx, rz, team ? kWhite : c, tone);
        if (team) for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
    }
    // a window grid on a wall facing +Z (z fixed) or +X: cols x rows of lit / dark panes
    void WinZ(Mesh& m, float cx, float cy, float z, float dx, float dy, int cols, int rows, float hw, float hh, float dir, unsigned seed)
    {
        for (int r = 0; r < rows; ++r) for (int c = 0; c < cols; ++c)
        {
            const bool lit = (((seed + static_cast<unsigned>(r) * 7u + static_cast<unsigned>(c) * 13u) * 2654435761u) >> 20) & 3u;
            G(m, cx + (static_cast<float>(c) - (cols - 1) * 0.5f) * dx, cy + (static_cast<float>(r) - (rows - 1) * 0.5f) * dy, z, hw, hh, 0.012f * dir, lit ? kLamp : MyColor(70, 104, 140, 255));
        }
    }
    void WinX(Mesh& m, float x, float cy, float cz, float dz, float dy, int cols, int rows, float hw, float hh, float dir, unsigned seed)
    {
        for (int r = 0; r < rows; ++r) for (int c = 0; c < cols; ++c)
        {
            const bool lit = (((seed + static_cast<unsigned>(r) * 11u + static_cast<unsigned>(c) * 5u) * 2246822519u) >> 20) & 3u;
            G(m, x, cy + (static_cast<float>(r) - (rows - 1) * 0.5f) * dy, cz + (static_cast<float>(c) - (cols - 1) * 0.5f) * dz, 0.012f * dir, hh, hw, lit ? kLamp : MyColor(70, 104, 140, 255));
        }
    }
    // a lattice tower: four legs that lean in, with cross braces every `step`
    void Lattice(Mesh& m, float cx, float cz, float y0, float y1, float w0, float w1, int levels, const MyColor& c)
    {
        for (int k = 0; k < 4; ++k)
        {
            const float sx = (k & 1) ? 1.0f : -1.0f, sz = (k & 2) ? 1.0f : -1.0f;
            R(m, cx + sx * w0, y0, cz + sz * w0, cx + sx * w1, y1, cz + sz * w1, 0.02f, c);
        }
        for (int l = 0; l <= levels; ++l)
        {
            const float t = static_cast<float>(l) / static_cast<float>(levels), y = y0 + (y1 - y0) * t, w = w0 + (w1 - w0) * t;
            R(m, cx - w, y, cz - w, cx + w, y, cz - w, 0.012f, c); R(m, cx - w, y, cz + w, cx + w, y, cz + w, 0.012f, c);
            R(m, cx - w, y, cz - w, cx - w, y, cz + w, 0.012f, c); R(m, cx + w, y, cz - w, cx + w, y, cz + w, 0.012f, c);
            if (l < levels)
            {
                const float t2 = static_cast<float>(l + 1) / static_cast<float>(levels), y2 = y0 + (y1 - y0) * t2, w2 = w0 + (w1 - w0) * t2;
                R(m, cx - w, y, cz - w, cx + w2, y2, cz - w2, 0.01f, c); R(m, cx + w, y, cz + w, cx - w2, y2, cz + w2, 0.01f, c);
                R(m, cx - w, y, cz + w, cx - w2, y2, cz - w2, 0.01f, c); R(m, cx + w, y, cz - w, cx + w2, y2, cz + w2, 0.01f, c);
            }
        }
    }
    // crenellations (merlons) along a wall segment from (x0, z0) to (x1, z1) at height y
    void Merlons(Mesh& m, float x0, float z0, float x1, float z1, float y, int n, float hs, const MyColor& c)
    {
        for (int i = 0; i < n; ++i) { const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(n); B(m, x0 + (x1 - x0) * t, y, z0 + (z1 - z0) * t, hs, hs * 0.9f, hs, c); }
    }
    // a sandbag wall: a row of low rounded-looking bags
    void Sandbags(Mesh& m, float x0, float z0, float x1, float z1, int n, const MyColor& c)
    {
        for (int row = 0; row < 2; ++row) for (int i = 0; i < n; ++i)
        {
            const float t = (static_cast<float>(i) + 0.5f + 0.5f * static_cast<float>(row)) / static_cast<float>(n);
            if (t > 1.0f) continue;
            B(m, x0 + (x1 - x0) * t, 0.05f + 0.09f * static_cast<float>(row), z0 + (z1 - z0) * t, 0.075f, 0.045f, 0.06f, c, 0.9f + 0.1f * static_cast<float>((i + row) & 1));
        }
    }
    // a lamp post with a glowing head
    void Lamp(Mesh& m, float x, float z, float h) { R(m, x, 0.0f, z, x, h, z, 0.012f, kSteelD); G(m, x, h + 0.02f, z, 0.035f, 0.025f, 0.035f, kLamp); }
    // a missile: body, nose and tail fins along a direction (from the tail to the tip)
    void Missile(Mesh& m, float ax, float ay, float az, float bx, float by, float bz, float r, bool team)
    {
        AddBar(m, MyVector(ax, ay, az), MyVector(bx, by, bz), r, r, team ? kWhite : kWhiteC, 1.0f);
        if (team) for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        const MyVector d = MyVector(bx - ax, by - ay, bz - az), n = d.Normalized();
        AddBar(m, MyVector(bx, by, bz) - n * 0.0f, MyVector(bx, by, bz) + n * (r * 4.0f), r, r * 0.15f, kRed, 1.0f);
        const MyVector up = (std::fabs(n.y) < 0.9f) ? MyVector(0, 1, 0) : MyVector(1, 0, 0), s = n.Cross(up).Normalized();
        for (int k = 0; k < 2; ++k) { const float sg = k ? 1.0f : -1.0f; AddBar(m, MyVector(ax, ay, az) + n * (r * 1.2f), MyVector(ax, ay, az) + n * (r * 0.2f) + s * (sg * r * 3.2f), r * 0.25f, r * 0.15f, kSteelD, 1.0f); }
    }
    // a human figure facing +X (about 0.95 tall): legs, torso (team colour unless `suit` is given), arms, head and a hat; the caller adds the kit
    void Human(Mesh& m, bool team, const MyColor& suit, const MyColor& hat, float bulk = 1.0f)
    {
        B(m, 0.0f, 0.2f, 0.07f * bulk, 0.06f * bulk, 0.2f, 0.05f * bulk, kBlack); B(m, 0.0f, 0.2f, -0.07f * bulk, 0.06f * bulk, 0.2f, 0.05f * bulk, kBlack);      // legs
        if (team) T(m, 0.0f, 0.58f, 0.0f, 0.09f * bulk, 0.18f, 0.16f * bulk); else B(m, 0.0f, 0.58f, 0.0f, 0.09f * bulk, 0.18f, 0.16f * bulk, suit);               // torso
        B(m, 0.02f, 0.5f, 0.0f, 0.1f * bulk, 0.04f, 0.17f * bulk, kBlack);                                                                                          // belt
        B(m, 0.0f, 0.62f, 0.2f * bulk, 0.045f, 0.15f, 0.04f, team ? kStoneD : suit); B(m, 0.0f, 0.62f, -0.2f * bulk, 0.045f, 0.15f, 0.04f, team ? kStoneD : suit);   // arms
        B(m, 0.0f, 0.86f, 0.0f, 0.08f, 0.08f, 0.08f, kSkin);                                                                                                        // head
        B(m, 0.0f, 0.95f, 0.0f, 0.095f, 0.04f, 0.095f, hat);                                                                                                        // cap / helmet
    }
}

void BuildDominion(Mesh* bld, int nB, Mesh* unit, int nU, bool rounded)
{
    using namespace DomMesh;
    s_round = rounded;
    for (int i = 0; i < nB; ++i) bld[i] = Mesh();
    for (int i = 0; i < nU; ++i) unit[i] = Mesh();
    // ------------------------------------------------------------------------------------------------------------------------------ BUILDINGS
    { Mesh& m = bld[0];                                                                  // 0 CAPITAL FORTRESS (3 x 3): walls with battlements, four round towers, a stepped keep, a gate
        B(m, 0, 0.1f, 0, 1.5f, 0.1f, 1.5f, kStoneD);                                                                                              // plinth
        B(m, 0, 0.45f, 1.36f, 1.28f, 0.35f, 0.1f, kStone); B(m, 0, 0.45f, -1.36f, 1.28f, 0.35f, 0.1f, kStone); B(m, 1.36f, 0.45f, 0, 0.1f, 0.35f, 1.28f, kStone); B(m, -1.36f, 0.45f, 0, 0.1f, 0.35f, 1.28f, kStone);   // curtain walls
        B(m, 0, 0.84f, 1.36f, 1.3f, 0.04f, 0.14f, kStoneD); B(m, 0, 0.84f, -1.36f, 1.3f, 0.04f, 0.14f, kStoneD); B(m, 1.36f, 0.84f, 0, 0.14f, 0.04f, 1.3f, kStoneD); B(m, -1.36f, 0.84f, 0, 0.14f, 0.04f, 1.3f, kStoneD);   // wall walks
        Merlons(m, -1.2f, 1.43f, 1.2f, 1.43f, 0.94f, 9, 0.07f, kStone); Merlons(m, -1.2f, -1.43f, 1.2f, -1.43f, 0.94f, 9, 0.07f, kStone);
        Merlons(m, 1.43f, -1.2f, 1.43f, 1.2f, 0.94f, 9, 0.07f, kStone); Merlons(m, -1.43f, -1.2f, -1.43f, 1.2f, 0.94f, 9, 0.07f, kStone);
        for (int k = 0; k < 4; ++k)                                                                                                                // corner towers: stone drums, a team-colour cone, arrow slits, a ring of merlons
        {
            const float tx = (k & 1) ? 1.3f : -1.3f, tz = (k & 2) ? 1.3f : -1.3f;
            Y(m, tx, 0.2f, tz, 0.36f, 0.32f, 1.35f, kStone); Y(m, tx, 1.5f, tz, 0.4f, 0.4f, 0.1f, kStoneD); Y(m, tx, 1.6f, tz, 0.44f, 0.02f, 0.62f, kWhite, true, 1.0f);
            for (int s2 = 0; s2 < 4; ++s2) { const float a = 1.5708f * static_cast<float>(s2) + 0.785f; B(m, tx + FastTrig::Cos(a) * 0.335f, 1.0f, tz + FastTrig::Sin(a) * 0.335f, 0.02f, 0.1f, 0.02f, kDark); }
            for (int s2 = 0; s2 < 8; ++s2) { const float a = 0.785f * static_cast<float>(s2); B(m, tx + FastTrig::Cos(a) * 0.38f, 1.62f, tz + FastTrig::Sin(a) * 0.38f, 0.04f, 0.05f, 0.04f, kStone); }
        }
        T(m, 0, 1.0f, 0, 0.78f, 0.62f, 0.78f); T(m, 0, 1.86f, 0, 0.58f, 0.24f, 0.58f, 0.88f);                                                   // the keep, in two tiers
        B(m, 0, 1.64f, 0, 0.84f, 0.04f, 0.84f, kStoneD); B(m, 0, 2.12f, 0, 0.64f, 0.04f, 0.64f, kStoneD);                                           // string courses
        Merlons(m, -0.6f, 0.62f, 0.6f, 0.62f, 2.22f, 6, 0.06f, kStone); Merlons(m, -0.6f, -0.62f, 0.6f, -0.62f, 2.22f, 6, 0.06f, kStone); Merlons(m, 0.62f, -0.6f, 0.62f, 0.6f, 2.22f, 6, 0.06f, kStone); Merlons(m, -0.62f, -0.6f, -0.62f, 0.6f, 2.22f, 6, 0.06f, kStone);
        WinZ(m, 0, 1.0f, 0.785f, 0.32f, 0.3f, 3, 2, 0.07f, 0.1f, 1.0f, 11u); WinZ(m, 0, 1.0f, -0.785f, 0.32f, 0.3f, 3, 2, 0.07f, 0.1f, -1.0f, 12u);
        WinX(m, 0.785f, 1.0f, 0, 0.32f, 0.3f, 3, 2, 0.07f, 0.1f, 1.0f, 13u); WinX(m, -0.785f, 1.0f, 0, 0.32f, 0.3f, 3, 2, 0.07f, 0.1f, -1.0f, 14u);
        WinZ(m, 0, 1.86f, 0.595f, 0.28f, 0.2f, 3, 1, 0.06f, 0.08f, 1.0f, 21u); WinZ(m, 0, 1.86f, -0.595f, 0.28f, 0.2f, 3, 1, 0.06f, 0.08f, -1.0f, 22u);
        B(m, 0, 0.36f, 1.47f, 0.3f, 0.3f, 0.06f, kDark); B(m, 0, 0.7f, 1.47f, 0.36f, 0.06f, 0.08f, kStoneD);                                       // the gate and its lintel
        for (int k = -2; k <= 2; ++k) B(m, 0.12f * static_cast<float>(k), 0.36f, 1.53f, 0.012f, 0.28f, 0.01f, kSteelD);                              // portcullis bars
        T(m, -0.8f, 0.52f, 1.46f, 0.1f, 0.2f, 0.02f); T(m, 0.8f, 0.52f, 1.46f, 0.1f, 0.2f, 0.02f);                                                  // banners
        for (int k = 0; k < 4; ++k) { const float ox = (k & 1) ? 0.78f : -0.78f, oz = (k & 2) ? 0.92f : -0.92f; B(m, ox, 0.42f, oz > 0 ? 1.46f : -1.46f, 0.07f, 0.34f, 0.05f, kStoneD); }   // buttresses
        R(m, 0.5f, 2.1f, 0.5f, 0.5f, 3.1f, 0.5f, 0.012f, kSteel); G(m, 0.5f, 3.12f, 0.5f, 0.03f, 0.03f, 0.03f, kRed);                                // the radio mast with its beacon
        B(m, -0.3f, 2.3f, -0.3f, 0.2f, 0.1f, 0.2f, kStoneD); Y(m, -0.3f, 2.4f, -0.3f, 0.12f, 0.1f, 0.14f, kSteel);                                   // a roof hatch and vent
    }
    { Mesh& m = bld[1];                                                                  // 1 EXTRACTOR (2 x 2): a derrick over the shaft, storage tanks, a conveyor and a hopper
        B(m, 0, 0.06f, 0, 1.0f, 0.06f, 1.0f, kStoneD); B(m, 0, 0.14f, 0, 0.82f, 0.04f, 0.82f, kConc);
        Lattice(m, 0.0f, 0.0f, 0.18f, 1.7f, 0.45f, 0.13f, 4, kSteelD);                                                                              // the derrick
        B(m, 0, 1.74f, 0, 0.2f, 0.06f, 0.2f, kSteel); B(m, 0, 1.84f, 0, 0.1f, 0.06f, 0.1f, kYellow); G(m, 0, 1.96f, 0, 0.03f, 0.03f, 0.03f, kRed);
        B(m, 0, 0.3f, 0, 0.28f, 0.14f, 0.28f, kSteel); B(m, 0, 0.18f, 0, 0.34f, 0.04f, 0.34f, kYellow, 0.9f);                                       // the wellhead block
        Y(m, 0.62f, 0.18f, -0.5f, 0.28f, 0.28f, 0.7f, kSteel); Y(m, 0.62f, 0.88f, -0.5f, 0.28f, 0.02f, 0.14f, kSteel); Y(m, -0.62f, 0.18f, -0.5f, 0.24f, 0.24f, 0.55f, kSteel, true);     // tanks
        for (int k = 0; k < 3; ++k) Y(m, 0.62f, 0.3f + 0.22f * static_cast<float>(k), -0.5f, 0.292f, 0.292f, 0.03f, kSteelD);                         // tank bands
        B(m, 0.5f, 0.3f, 0.45f, 0.5f, 0.05f, 0.1f, kDark); B(m, 0.5f, 0.24f, 0.45f, 0.5f, 0.015f, 0.12f, kSteelD);                                  // the conveyor
        for (int k = 0; k < 4; ++k) B(m, 0.1f + 0.28f * static_cast<float>(k), 0.15f, 0.45f, 0.02f, 0.14f, 0.1f, kSteelD);
        T(m, -0.55f, 0.36f, 0.5f, 0.28f, 0.2f, 0.26f); B(m, -0.55f, 0.58f, 0.5f, 0.3f, 0.03f, 0.28f, kStoneD); R(m, -0.3f, 0.3f, 0.48f, 0.15f, 0.34f, 0.46f, 0.03f, kSteelD);   // ore hopper
        R(m, -0.34f, 0.26f, -0.2f, 0.62f, 0.5f, -0.5f, 0.025f, kRust); R(m, 0.0f, 0.26f, -0.1f, 0.62f, 0.7f, -0.5f, 0.02f, kRust);                    // pipes
        for (int k = 0; k < 6; ++k) B(m, -0.9f + 0.36f * static_cast<float>(k), 0.2f, 0.93f, 0.12f, 0.03f, 0.03f, (k & 1) ? kYellow : kDark);        // warning stripes
        Lamp(m, 0.9f, 0.9f, 0.6f); Lamp(m, -0.9f, -0.9f, 0.6f);
    }
    { Mesh& m = bld[2];                                                                  // 2 BARRACKS (2 x 2): a long hall with a team-colour pitched roof, windows, a porch, a watchtower, tents
        B(m, -0.1f, 0.1f, -0.2f, 0.95f, 0.1f, 0.62f, kStoneD); B(m, -0.1f, 0.5f, -0.2f, 0.88f, 0.4f, 0.55f, kKhaki); Roof(m, -0.1f, 0.9f, -0.2f, 0.98f, 0.64f, 0.88f, 0.1f, 0.34f, kWhite, true);
        for (int k = 0; k < 5; ++k) B(m, -0.88f + 0.4f * static_cast<float>(k), 0.9f, -0.2f, 0.012f, 0.012f, 0.62f, kStoneD);                          // roof ribs
        WinZ(m, -0.1f, 0.55f, 0.355f, 0.34f, 0.22f, 5, 1, 0.09f, 0.1f, 1.0f, 31u); WinZ(m, -0.1f, 0.55f, -0.755f, 0.34f, 0.22f, 5, 1, 0.09f, 0.1f, -1.0f, 32u);
        B(m, -0.1f, 0.3f, 0.36f, 0.16f, 0.22f, 0.02f, kDark); B(m, -0.1f, 0.56f, 0.44f, 0.24f, 0.03f, 0.1f, kStoneD); B(m, -0.3f, 0.3f, 0.5f, 0.02f, 0.3f, 0.02f, kSteelD); B(m, 0.1f, 0.3f, 0.5f, 0.02f, 0.3f, 0.02f, kSteelD);   // door and porch
        Y(m, -0.7f, 0.9f, -0.5f, 0.07f, 0.06f, 0.3f, kStoneD);                                                                                       // chimney
        R(m, 0.78f, 0.0f, 0.6f, 0.78f, 0.9f, 0.6f, 0.025f, kSteelD); R(m, 0.9f, 0.0f, 0.6f, 0.9f, 0.9f, 0.6f, 0.025f, kSteelD); B(m, 0.84f, 0.96f, 0.6f, 0.16f, 0.04f, 0.16f, kStoneD);   // the watchtower
        T(m, 0.84f, 1.1f, 0.6f, 0.13f, 0.1f, 0.13f); Roof(m, 0.84f, 1.2f, 0.6f, 0.18f, 0.18f, 0.01f, 0.01f, 0.18f, kWhite, true, 0.9f);
        for (int k = 0; k < 6; ++k) R(m, 0.78f, 0.12f * static_cast<float>(k + 1), 0.6f, 0.9f, 0.12f * static_cast<float>(k + 1), 0.6f, 0.01f, kSteel);       // ladder rungs
        Sandbags(m, -0.9f, 0.8f, -0.1f, 0.8f, 9, kKhaki); Sandbags(m, -0.9f, 0.8f, -0.9f, 0.3f, 4, kKhaki);
        Roof(m, 0.55f, 0.0f, 0.2f, 0.26f, 0.22f, 0.02f, 0.02f, 0.3f, kOlive); Roof(m, 0.55f, 0.0f, 0.85f, 0.22f, 0.2f, 0.02f, 0.02f, 0.26f, kOlive);   // two tents
        R(m, -0.88f, 0.0f, 0.55f, -0.88f, 1.0f, 0.55f, 0.012f, kSteel); T(m, -0.8f, 0.9f, 0.55f, 0.1f, 0.07f, 0.01f);                                 // flagpole and flag
    }
    { Mesh& m = bld[3];                                                                  // 3 WAR FACTORY (2 x 2): a big workshop with a saw-tooth roof, chimneys, a roller door, a gantry crane
        B(m, 0, 0.06f, 0, 1.0f, 0.06f, 1.0f, kStoneD); B(m, 0, 0.55f, -0.2f, 0.92f, 0.5f, 0.66f, kConc);
        for (int k = 0; k < 4; ++k) { const float x = -0.69f + 0.46f * static_cast<float>(k); AddTaper(m, MyVector(x, 1.05f, -0.2f), 0.23f, 0.66f, MyVector(x + 0.1f, 1.3f, -0.2f), 0.1f, 0.66f, kWhite, 1.0f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false; G(m, x - 0.04f, 1.22f, -0.2f, 0.01f, 0.07f, 0.6f, kGlass); }   // saw-teeth with glazing
        for (int k = 0; k < 6; ++k) B(m, -0.78f + 0.31f * static_cast<float>(k), 0.55f, 0.46f, 0.02f, 0.5f, 0.02f, kStoneD);                          // pilasters
        B(m, 0, 0.42f, 0.47f, 0.42f, 0.34f, 0.02f, kDark); for (int k = 0; k < 6; ++k) B(m, 0, 0.14f + 0.1f * static_cast<float>(k), 0.485f, 0.42f, 0.008f, 0.01f, kSteelD);   // roller door
        B(m, 0, 0.1f, 0.78f, 0.36f, 0.04f, 0.3f, kStoneD); B(m, 0, 0.19f, 0.78f, 0.3f, 0.02f, 0.28f, kYellow, 0.7f);                                  // the ramp
        Y(m, 0.7f, 1.05f, -0.8f, 0.09f, 0.07f, 0.6f, kRust); Y(m, 0.4f, 1.05f, -0.8f, 0.08f, 0.06f, 0.46f, kRust); Y(m, 0.7f, 1.62f, -0.8f, 0.1f, 0.1f, 0.04f, kSteelD);    // chimneys
        WinZ(m, 0, 0.8f, 0.462f, 0.3f, 0.18f, 5, 1, 0.1f, 0.06f, 1.0f, 41u);
        Y(m, -0.78f, 0.12f, 0.78f, 0.17f, 0.17f, 0.5f, kSteel); Y(m, -0.78f, 0.62f, 0.78f, 0.17f, 0.02f, 0.12f, kSteel);                              // a water tank
        R(m, -0.6f, 0.4f, 0.7f, -0.3f, 0.9f, 0.2f, 0.02f, kRust);                                                                                     // pipe run
        B(m, 0.0f, 1.45f, 0.5f, 0.82f, 0.03f, 0.03f, kYellow); R(m, -0.82f, 0.0f, 0.5f, -0.82f, 1.45f, 0.5f, 0.03f, kYellow); R(m, 0.82f, 0.0f, 0.5f, 0.82f, 1.45f, 0.5f, 0.03f, kYellow);   // the gantry crane
        B(m, 0.3f, 1.38f, 0.5f, 0.07f, 0.05f, 0.05f, kSteelD); R(m, 0.3f, 1.33f, 0.5f, 0.3f, 1.08f, 0.5f, 0.008f, kSteel);
        T(m, 0.0f, 1.12f, -0.52f, 0.18f, 0.04f, 0.1f);                                                                                                // a team plate on the roof
    }
    { Mesh& m = bld[4];                                                                  // 4 AIRFIELD (2 x 2): a tarmac pad with a runway, an arched hangar, a control tower with a radar mast, fuel tanks
        B(m, 0, 0.04f, 0, 1.0f, 0.04f, 1.0f, MyColor(52, 56, 66, 255));
        for (int k = 0; k < 7; ++k) B(m, -0.84f + 0.28f * static_cast<float>(k), 0.085f, 0.12f, 0.1f, 0.006f, 0.035f, kWhiteC);                          // centre-line dashes
        B(m, 0, 0.085f, 0.82f, 0.9f, 0.006f, 0.02f, kYellow); B(m, 0, 0.085f, -0.4f, 0.9f, 0.006f, 0.02f, kYellow);
        for (int k = 0; k < 8; ++k) G(m, -0.9f + 0.257f * static_cast<float>(k), 0.07f, 0.95f, 0.02f, 0.02f, 0.02f, kLamp);                          // edge lights
        B(m, -0.45f, 0.3f, -0.62f, 0.5f, 0.26f, 0.3f, kConc); AddTaper(m, MyVector(-0.45f, 0.56f, -0.62f), 0.5f, 0.3f, MyVector(-0.45f, 0.78f, -0.62f), 0.46f, 0.06f, kWhite, 1.0f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;   // the hangar and its arched roof
        for (int k = 0; k < 6; ++k) B(m, -0.88f + 0.17f * static_cast<float>(k), 0.57f, -0.3f, 0.01f, 0.012f, 0.012f, kStoneD);
        B(m, -0.45f, 0.26f, -0.31f, 0.38f, 0.22f, 0.02f, kDark); B(m, -0.45f, 0.26f, -0.3f, 0.01f, 0.22f, 0.01f, kSteelD);                          // hangar doors
        Y(m, 0.7f, 0.0f, -0.7f, 0.1f, 0.08f, 1.0f, kConc); B(m, 0.7f, 1.04f, -0.7f, 0.2f, 0.1f, 0.2f, kGlass); G(m, 0.7f, 1.05f, -0.7f, 0.205f, 0.07f, 0.205f, MyColor(150, 205, 235, 255)); B(m, 0.7f, 1.17f, -0.7f, 0.24f, 0.03f, 0.24f, kStoneD);   // control tower and glass cab
        R(m, 0.7f, 1.2f, -0.7f, 0.7f, 1.55f, -0.7f, 0.012f, kSteel); G(m, 0.7f, 1.57f, -0.7f, 0.03f, 0.03f, 0.03f, kRed);
        Y(m, 0.55f, 0.08f, 0.5f, 0.17f, 0.17f, 0.3f, kSteel); Y(m, 0.9f, 0.08f, 0.5f, 0.15f, 0.15f, 0.28f, kSteel, true);                           // fuel tanks
        R(m, 0.75f, 0.12f, 0.5f, 0.78f, 0.9f, 0.55f, 0.008f, kYellow); T(m, 0.78f, 0.95f, 0.55f, 0.1f, 0.06f, 0.01f);                                  // the windsock
    }
    { Mesh& m = bld[5];                                                                  // 5 GUN TURRET (2 x 2): a sandbagged concrete emplacement with a round armoured housing (the barrel is animated)
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); Y(m, 0, 0.1f, 0, 0.78f, 0.7f, 0.18f, kStone); Y(m, 0, 0.28f, 0, 0.6f, 0.55f, 0.1f, kStoneD, false, 0.9f, 12);
        Y(m, 0, 0.38f, 0, 0.5f, 0.42f, 0.22f, kWhite, true); Y(m, 0, 0.6f, 0, 0.42f, 0.3f, 0.1f, kWhite, true, 0.85f);                                 // the housing
        B(m, 0, 0.7f, 0, 0.12f, 0.04f, 0.12f, kSteelD); B(m, 0.3f, 0.5f, 0.0f, 0.08f, 0.1f, 0.14f, kSteelD);
        for (int k = 0; k < 4; ++k) B(m, 0.0f + FastTrig::Cos(1.5708f * static_cast<float>(k)) * 0.62f, 0.5f, FastTrig::Sin(1.5708f * static_cast<float>(k)) * 0.62f, 0.05f, 0.05f, 0.05f, kSteel);   // rivets
        Sandbags(m, -0.95f, 0.95f, 0.95f, 0.95f, 12, kKhaki); Sandbags(m, -0.95f, -0.95f, -0.95f, 0.95f, 10, kKhaki); Sandbags(m, 0.95f, -0.95f, 0.95f, 0.95f, 10, kKhaki);
        B(m, -0.6f, 0.15f, -0.6f, 0.14f, 0.1f, 0.1f, kOlive); B(m, -0.4f, 0.13f, -0.7f, 0.08f, 0.08f, 0.08f, kRust);                                 // ammunition crates
        R(m, -0.7f, 0.1f, 0.5f, -0.7f, 0.9f, 0.5f, 0.012f, kSteel); G(m, -0.7f, 0.93f, 0.5f, 0.03f, 0.03f, 0.03f, kLamp);
    }
    { Mesh& m = bld[6];                                                                  // 6 REPAIR PAD (2 x 2): a pale slab with a green cross, gantry arms, tool cabinets and lamps
        B(m, 0, 0.04f, 0, 1.0f, 0.04f, 1.0f, MyColor(196, 204, 216, 255)); B(m, 0, 0.09f, 0, 0.7f, 0.012f, 0.18f, kGreen); B(m, 0, 0.09f, 0, 0.18f, 0.012f, 0.7f, kGreen);
        for (int k = 0; k < 4; ++k) { const float ox = (k & 1) ? 0.9f : -0.9f, oz = (k & 2) ? 0.9f : -0.9f; B(m, ox, 0.55f, oz, 0.05f, 0.5f, 0.05f, kSteel); G(m, ox, 1.08f, oz, 0.05f, 0.03f, 0.05f, kGreen); }
        B(m, 0.0f, 1.0f, 0.9f, 0.9f, 0.04f, 0.04f, kSteel); B(m, 0.0f, 1.0f, -0.9f, 0.9f, 0.04f, 0.04f, kSteel);                                       // gantry rails
        R(m, -0.5f, 1.0f, 0.9f, -0.5f, 0.55f, 0.35f, 0.025f, kYellow); R(m, 0.5f, 1.0f, -0.9f, 0.5f, 0.55f, -0.35f, 0.025f, kYellow);                  // repair arms
        T(m, 0.78f, 0.22f, 0.0f, 0.12f, 0.18f, 0.28f); B(m, 0.78f, 0.42f, 0.0f, 0.13f, 0.02f, 0.3f, kStoneD); B(m, 0.9f, 0.22f, 0.0f, 0.005f, 0.14f, 0.2f, kSteelD);   // tool cabinet
        for (int k = 0; k < 8; ++k) B(m, -0.9f + 0.26f * static_cast<float>(k), 0.052f, -0.97f, 0.09f, 0.008f, 0.02f, (k & 1) ? kYellow : kDark);
    }
    { Mesh& m = bld[7];                                                                  // 7 REFINERY (2 x 2): three domed storage tanks, a processing block, a flare stack, pipe racks, a catwalk
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD);
        for (int k = 0; k < 3; ++k) { const float x = -0.62f + 0.55f * static_cast<float>(k); Y(m, x, 0.1f, -0.5f, 0.24f, 0.24f, 0.75f, kSteel, k == 1); Y(m, x, 0.85f, -0.5f, 0.24f, 0.03f, 0.16f, kSteel); for (int b2 = 0; b2 < 3; ++b2) Y(m, x, 0.25f + 0.22f * static_cast<float>(b2), -0.5f, 0.252f, 0.252f, 0.025f, kSteelD); }
        T(m, 0.45f, 0.4f, 0.4f, 0.4f, 0.32f, 0.38f); B(m, 0.45f, 0.74f, 0.4f, 0.42f, 0.03f, 0.4f, kStoneD); WinZ(m, 0.45f, 0.42f, 0.785f, 0.2f, 0.18f, 3, 1, 0.07f, 0.07f, 1.0f, 51u);   // the process hall
        for (int k = 0; k < 3; ++k) Y(m, 0.25f + 0.2f * static_cast<float>(k), 0.76f, 0.3f, 0.07f, 0.06f, 0.5f - 0.1f * static_cast<float>(k), kSteel);   // columns
        R(m, -0.9f, 0.42f, 0.2f, 0.1f, 0.42f, 0.2f, 0.03f, kRust); R(m, -0.9f, 0.5f, 0.3f, 0.1f, 0.5f, 0.3f, 0.025f, kYellow);                          // pipe rack
        for (int k = 0; k < 5; ++k) R(m, -0.8f + 0.2f * static_cast<float>(k), 0.0f, 0.25f, -0.8f + 0.2f * static_cast<float>(k), 0.5f, 0.25f, 0.015f, kSteelD);
        R(m, -0.7f, 0.9f, -0.2f, 0.4f, 0.9f, -0.2f, 0.02f, kSteel); R(m, -0.5f, 0.84f, -0.5f, -0.5f, 0.9f, -0.2f, 0.015f, kSteel);                     // catwalk
        Y(m, 0.82f, 0.1f, -0.7f, 0.06f, 0.04f, 1.5f, kSteelD); G(m, 0.82f, 1.62f, -0.7f, 0.05f, 0.07f, 0.05f, MyColor(255, 160, 50, 255));              // the flare stack
        B(m, -0.4f, 0.12f, 0.8f, 0.3f, 0.08f, 0.1f, kYellow, 0.9f);
    }
    { Mesh& m = bld[8];                                                                  // 8 SENSOR TOWER (2 x 2): a tall lattice mast with a platform, radar dishes (the main dish turns) and an equipment hut
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, 0.55f, 0.25f, 0.55f, 0.32f, 0.2f, 0.3f, kConc); T(m, 0.55f, 0.47f, 0.55f, 0.34f, 0.03f, 0.32f); WinZ(m, 0.55f, 0.25f, 0.855f, 0.2f, 0.2f, 2, 1, 0.07f, 0.08f, 1.0f, 61u);
        Lattice(m, -0.2f, -0.2f, 0.1f, 2.3f, 0.34f, 0.1f, 6, kSteelD); B(m, -0.2f, 2.34f, -0.2f, 0.28f, 0.04f, 0.28f, kSteel);
        for (int k = 0; k < 8; ++k) { const float a = 0.785f * static_cast<float>(k); B(m, -0.2f + FastTrig::Cos(a) * 0.27f, 2.46f, -0.2f + FastTrig::Sin(a) * 0.27f, 0.012f, 0.09f, 0.012f, kSteel); }
        B(m, -0.2f, 2.56f, -0.2f, 0.3f, 0.015f, 0.3f, kSteel); T(m, -0.2f, 2.42f, -0.2f, 0.1f, 0.07f, 0.1f);
        R(m, -0.2f, 2.58f, -0.2f, -0.2f, 3.0f, -0.2f, 0.012f, kSteel); G(m, -0.2f, 3.02f, -0.2f, 0.03f, 0.03f, 0.03f, kRed);
        for (int k = 0; k < 3; ++k) { const float a = 2.0944f * static_cast<float>(k); Y(m, -0.2f + FastTrig::Cos(a) * 0.5f, 1.2f + 0.3f * static_cast<float>(k), -0.2f + FastTrig::Sin(a) * 0.5f, 0.1f, 0.14f, 0.04f, kWhiteC); }   // side dishes
        for (int k = 0; k < 4; ++k) Lamp(m, (k & 1) ? 0.92f : -0.92f, (k & 2) ? 0.92f : -0.92f, 0.3f);
    }
    { Mesh& m = bld[9];                                                                  // 9 AA BATTERY (2 x 2): a ring pad with a twin anti-aircraft gun on a mount, ammunition stacks and a fire-control radar
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); Y(m, 0, 0.1f, 0, 0.7f, 0.66f, 0.1f, kStone, false, 1.0f, 12);
        Y(m, 0, 0.2f, 0, 0.3f, 0.26f, 0.3f, kWhite, true); B(m, 0, 0.58f, 0, 0.3f, 0.06f, 0.2f, kSteelD);
        for (int k = 0; k < 2; ++k) { const float z = k ? 0.1f : -0.1f; R(m, 0.0f, 0.62f, z, 0.62f, 1.28f, z, 0.032f, kSteelD); R(m, 0.55f, 1.2f, z, 0.74f, 1.4f, z, 0.045f, kSteel); }   // the twin barrels, pointing up and forward
        B(m, -0.05f, 0.62f, 0.0f, 0.22f, 0.1f, 0.22f, kSteel); B(m, -0.25f, 0.5f, 0.0f, 0.1f, 0.12f, 0.16f, kSteelD);
        B(m, -0.65f, 0.17f, 0.6f, 0.2f, 0.1f, 0.14f, kOlive); B(m, -0.65f, 0.32f, 0.6f, 0.18f, 0.06f, 0.12f, kRust); B(m, -0.4f, 0.14f, 0.75f, 0.1f, 0.08f, 0.08f, kYellow);
        R(m, 0.7f, 0.1f, -0.7f, 0.7f, 0.9f, -0.7f, 0.02f, kSteel); Y(m, 0.7f, 0.9f, -0.7f, 0.2f, 0.06f, 0.06f, kWhiteC); G(m, 0.7f, 1.0f, -0.7f, 0.03f, 0.03f, 0.03f, kRed);
        Sandbags(m, -0.95f, -0.95f, 0.95f, -0.95f, 12, kKhaki); Sandbags(m, -0.95f, 0.95f, 0.95f, 0.95f, 12, kKhaki);
    }
    { Mesh& m = bld[10];                                                                 // 10 BUNKER (2 x 2): a low, thick concrete pillbox with firing slits, a sandbag apron, a hatch and a flag
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, 0, 0.32f, 0, 0.85f, 0.27f, 0.7f, kStone); AddTaper(m, MyVector(0, 0.59f, 0), 0.88f, 0.74f, MyVector(0, 0.74f, 0), 0.7f, 0.56f, kWhite, 0.95f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        for (int k = 0; k < 3; ++k) { B(m, -0.5f + 0.5f * static_cast<float>(k), 0.4f, 0.71f, 0.16f, 0.05f, 0.02f, kDark); }
        B(m, 0.87f, 0.4f, 0.0f, 0.02f, 0.05f, 0.2f, kDark); B(m, -0.87f, 0.4f, 0.0f, 0.02f, 0.05f, 0.2f, kDark);
        B(m, 0, 0.6f, 0.71f, 0.9f, 0.025f, 0.03f, kStoneD); B(m, 0.0f, 0.78f, 0.0f, 0.16f, 0.04f, 0.16f, kSteelD); Y(m, 0.0f, 0.78f, 0.0f, 0.12f, 0.12f, 0.06f, kSteel);
        Sandbags(m, -0.95f, 0.88f, 0.95f, 0.88f, 13, kKhaki); Sandbags(m, -0.95f, 0.88f, -0.95f, 0.1f, 8, kKhaki); Sandbags(m, 0.95f, 0.88f, 0.95f, 0.1f, 8, kKhaki);
        R(m, 0.0f, 0.78f, -0.4f, 0.0f, 1.5f, -0.4f, 0.012f, kSteel); T(m, 0.12f, 1.38f, -0.4f, 0.12f, 0.08f, 0.01f);
        R(m, -0.6f, 0.78f, -0.4f, -0.6f, 1.2f, -0.4f, 0.01f, kSteelD);
    }
    { Mesh& m = bld[11];                                                                 // 11 MISSILE BATTERY (2 x 2): a launcher frame raised at an angle carrying four missiles, a control cabin and a radar mast
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, 0, 0.12f, 0, 0.8f, 0.07f, 0.7f, kConc);
        B(m, -0.1f, 0.3f, 0.0f, 0.38f, 0.1f, 0.3f, kWhiteC); Y(m, -0.1f, 0.4f, 0.0f, 0.2f, 0.2f, 0.12f, kSteelD);
        for (int r = 0; r < 2; ++r) for (int c = 0; c < 2; ++c) { const float z = -0.14f + 0.28f * static_cast<float>(c), y = 0.5f + 0.2f * static_cast<float>(r); Missile(m, -0.15f, y, z, 0.7f, y + 0.46f, z, 0.07f, r == 0); }
        R(m, -0.2f, 0.42f, -0.3f, 0.5f, 0.78f, -0.3f, 0.03f, kSteelD); R(m, -0.2f, 0.42f, 0.3f, 0.5f, 0.78f, 0.3f, 0.03f, kSteelD); R(m, 0.5f, 0.78f, -0.3f, 0.5f, 0.78f, 0.3f, 0.03f, kSteelD);
        T(m, -0.6f, 0.34f, 0.6f, 0.26f, 0.2f, 0.22f); WinZ(m, -0.6f, 0.36f, 0.825f, 0.2f, 0.1f, 2, 1, 0.07f, 0.06f, 1.0f, 111u); B(m, -0.6f, 0.56f, 0.6f, 0.28f, 0.03f, 0.24f, kStoneD);
        R(m, 0.7f, 0.1f, -0.7f, 0.7f, 1.0f, -0.7f, 0.02f, kSteel); Y(m, 0.7f, 1.0f, -0.7f, 0.17f, 0.05f, 0.05f, kWhiteC); G(m, 0.7f, 1.1f, -0.7f, 0.03f, 0.03f, 0.03f, kRed);
        for (int k = 0; k < 6; ++k) B(m, -0.9f + 0.3f * static_cast<float>(k), 0.052f, 0.96f, 0.1f, 0.008f, 0.02f, (k & 1) ? kYellow : kDark);
    }
    { Mesh& m = bld[12];                                                                 // 12 FIELD HOSPITAL (2 x 2): a white building with a green cross, a flat roof with a heli-landing H, an ambulance and tents
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, -0.05f, 0.42f, -0.25f, 0.8f, 0.37f, 0.55f, kWhiteC); B(m, -0.05f, 0.82f, -0.25f, 0.84f, 0.04f, 0.59f, kStoneD);
        WinZ(m, -0.05f, 0.45f, 0.305f, 0.3f, 0.22f, 4, 2, 0.09f, 0.08f, 1.0f, 71u); B(m, -0.05f, 0.24f, 0.31f, 0.16f, 0.2f, 0.02f, kGlass);
        B(m, -0.05f, 0.62f, 0.31f, 0.2f, 0.2f, 0.01f, kGreen); B(m, -0.05f, 0.62f, 0.32f, 0.05f, 0.14f, 0.01f, kWhiteC); B(m, -0.05f, 0.62f, 0.32f, 0.14f, 0.05f, 0.01f, kWhiteC);   // the cross on the front
        B(m, -0.05f, 0.865f, -0.25f, 0.36f, 0.006f, 0.36f, kStoneD); B(m, -0.05f, 0.87f, -0.25f, 0.025f, 0.004f, 0.2f, kYellow); B(m, -0.2f, 0.87f, -0.25f, 0.025f, 0.004f, 0.2f, kYellow); B(m, 0.1f, 0.87f, -0.25f, 0.025f, 0.004f, 0.2f, kYellow); B(m, -0.05f, 0.87f, -0.25f, 0.15f, 0.004f, 0.025f, kYellow);
        G(m, 0.6f, 0.9f, -0.7f, 0.04f, 0.04f, 0.04f, kRed);
        B(m, 0.55f, 0.2f, 0.62f, 0.34f, 0.14f, 0.16f, kWhiteC); B(m, 0.34f, 0.2f, 0.62f, 0.1f, 0.11f, 0.15f, kWhiteC); B(m, 0.55f, 0.2f, 0.78f, 0.2f, 0.04f, 0.005f, kGreen); G(m, 0.34f, 0.25f, 0.62f, 0.012f, 0.05f, 0.12f, kGlass);
        for (int k = 0; k < 2; ++k) { const float x = 0.5f + 0.46f * static_cast<float>(k) - 0.46f; B(m, x - 0.5f, 0.06f, 0.62f, 0.07f, 0.06f, 0.07f, kBlack); (void)x; }
        Roof(m, -0.7f, 0.1f, 0.65f, 0.24f, 0.22f, 0.02f, 0.02f, 0.3f, kWhiteC); Roof(m, -0.3f, 0.1f, 0.78f, 0.2f, 0.18f, 0.02f, 0.02f, 0.26f, kWhiteC); B(m, -0.7f, 0.2f, 0.88f, 0.1f, 0.03f, 0.005f, kGreen);
        T(m, -0.9f, 0.5f, 0.1f, 0.03f, 0.3f, 0.2f, 0.8f);
    }
    { Mesh& m = bld[13];                                                                 // 13 HELIPAD (2 x 2): a round landing pad with the H, ring lights, a ready hut, fuel drums and a windsock
        B(m, 0, 0.04f, 0, 1.0f, 0.04f, 1.0f, MyColor(54, 58, 68, 255)); Y(m, 0.0f, 0.08f, 0.0f, 0.78f, 0.78f, 0.03f, MyColor(70, 74, 86, 255), false, 1.0f, 16); Y(m, 0.0f, 0.11f, 0.0f, 0.7f, 0.7f, 0.012f, kYellow, false, 1.0f, 16); Y(m, 0.0f, 0.122f, 0.0f, 0.66f, 0.66f, 0.01f, MyColor(70, 74, 86, 255), false, 1.0f, 16);
        B(m, -0.18f, 0.135f, 0.0f, 0.05f, 0.005f, 0.3f, kWhiteC); B(m, 0.18f, 0.135f, 0.0f, 0.05f, 0.005f, 0.3f, kWhiteC); B(m, 0.0f, 0.135f, 0.0f, 0.22f, 0.005f, 0.05f, kWhiteC);   // the H
        for (int k = 0; k < 12; ++k) { const float a = 0.5236f * static_cast<float>(k); G(m, FastTrig::Cos(a) * 0.76f, 0.13f, FastTrig::Sin(a) * 0.76f, 0.03f, 0.03f, 0.03f, (k & 1) ? kLamp : kGreen); }
        T(m, 0.7f, 0.25f, 0.7f, 0.26f, 0.2f, 0.22f); B(m, 0.7f, 0.46f, 0.7f, 0.28f, 0.03f, 0.24f, kStoneD); WinZ(m, 0.7f, 0.28f, 0.925f, 0.2f, 0.1f, 2, 1, 0.07f, 0.06f, 1.0f, 131u);
        Y(m, -0.8f, 0.04f, 0.7f, 0.08f, 0.08f, 0.2f, kRed); Y(m, -0.64f, 0.04f, 0.76f, 0.08f, 0.08f, 0.2f, kRed); Y(m, -0.72f, 0.04f, 0.58f, 0.08f, 0.08f, 0.2f, kYellow);
        R(m, -0.8f, 0.04f, -0.8f, -0.8f, 0.8f, -0.8f, 0.014f, kSteel); T(m, -0.66f, 0.75f, -0.8f, 0.15f, 0.06f, 0.01f);                                                                // the windsock
        Lamp(m, 0.9f, -0.9f, 0.5f);
    }
    { Mesh& m = bld[14];                                                                 // 14 HANGAR (2 x 2): a big barrel-vaulted aircraft hangar with a ribbed roof, doors, side annex and a tow tractor
        B(m, 0, 0.04f, 0, 1.0f, 0.04f, 1.0f, MyColor(60, 64, 74, 255));
        for (int s2 = 0; s2 < 5; ++s2)                                                                                                             // the vault, built from five nested slabs
        {
            const float w = 0.86f - 0.14f * static_cast<float>(s2), y0 = 0.1f + 0.2f * static_cast<float>(s2), y1 = y0 + 0.2f;
            if (s2 == 0) B(m, 0, 0.3f, -0.1f, 0.86f, 0.2f, 0.82f, kConc); else { AddTaper(m, MyVector(0, y0, -0.1f), w + 0.14f, 0.82f, MyVector(0, y1, -0.1f), w, 0.82f, kWhite, 1.0f - 0.04f * static_cast<float>(s2)); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false; }
        }
        for (int k = 0; k < 7; ++k) { const float z = -0.84f + 0.28f * static_cast<float>(k); B(m, 0, 0.54f, z, 0.62f, 0.018f, 0.014f, kStoneD); B(m, 0.0f, 0.74f, z, 0.3f, 0.015f, 0.012f, kStoneD); }   // roof ribs
        B(m, 0, 0.3f, 0.73f, 0.62f, 0.26f, 0.02f, kDark); for (int k = 0; k < 4; ++k) B(m, -0.45f + 0.3f * static_cast<float>(k), 0.3f, 0.745f, 0.008f, 0.26f, 0.01f, kSteelD);   // doors
        B(m, 0, 0.58f, 0.74f, 0.64f, 0.025f, 0.02f, kYellow); G(m, 0.0f, 0.65f, 0.745f, 0.3f, 0.02f, 0.01f, kRed);
        B(m, 0.84f, 0.2f, 0.78f, 0.15f, 0.14f, 0.2f, kStone); B(m, -0.84f, 0.2f, 0.78f, 0.14f, 0.14f, 0.2f, kStone);
        B(m, 0.5f, 0.1f, 0.9f, 0.14f, 0.06f, 0.07f, kYellow); B(m, 0.58f, 0.19f, 0.9f, 0.05f, 0.04f, 0.05f, kGlass); B(m, 0.4f, 0.06f, 0.9f, 0.04f, 0.04f, 0.075f, kBlack); B(m, 0.6f, 0.06f, 0.9f, 0.04f, 0.04f, 0.075f, kBlack);
        for (int k = 0; k < 6; ++k) G(m, -0.7f + 0.28f * static_cast<float>(k), 0.98f * 0.0f + 0.82f, 0.72f, 0.04f, 0.015f, 0.01f, kLamp);
        Lamp(m, 0.95f, 0.95f, 0.5f); Lamp(m, -0.95f, 0.95f, 0.5f);
    }
    { Mesh& m = bld[15];                                                                 // 15 TECH CENTER (2 x 2): a modern stepped glass-and-steel tower with a team-colour crown, a rooftop dish array and an atrium
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, 0, 0.3f, 0, 0.9f, 0.2f, 0.9f, kConc); G(m, 0.0f, 0.3f, 0.905f, 0.8f, 0.12f, 0.005f, kGlass); G(m, 0.905f, 0.3f, 0.0f, 0.005f, 0.12f, 0.8f, kGlass);
        B(m, 0, 0.86f, 0, 0.7f, 0.36f, 0.7f, kSteel); WinZ(m, 0, 0.86f, 0.705f, 0.24f, 0.2f, 5, 3, 0.09f, 0.07f, 1.0f, 151u); WinZ(m, 0, 0.86f, -0.705f, 0.24f, 0.2f, 5, 3, 0.09f, 0.07f, -1.0f, 152u); WinX(m, 0.705f, 0.86f, 0, 0.24f, 0.2f, 5, 3, 0.09f, 0.07f, 1.0f, 153u); WinX(m, -0.705f, 0.86f, 0, 0.24f, 0.2f, 5, 3, 0.09f, 0.07f, -1.0f, 154u);
        T(m, 0, 1.36f, 0, 0.5f, 0.14f, 0.5f); B(m, 0, 1.52f, 0, 0.54f, 0.025f, 0.54f, kSteelD); WinZ(m, 0, 1.36f, 0.505f, 0.24f, 0.2f, 3, 1, 0.09f, 0.07f, 1.0f, 155u); WinX(m, 0.505f, 1.36f, 0, 0.24f, 0.2f, 3, 1, 0.09f, 0.07f, 1.0f, 156u);
        Y(m, 0.0f, 1.54f, 0.0f, 0.3f, 0.02f, 0.26f, kGlass, false, 1.0f, 12); G(m, 0.0f, 1.62f, 0.0f, 0.03f, 0.08f, 0.03f, MyColor(150, 220, 255, 255));
        Y(m, 0.34f, 1.54f, -0.3f, 0.16f, 0.2f, 0.05f, kWhiteC); R(m, 0.34f, 1.54f, -0.3f, 0.4f, 1.78f, -0.38f, 0.012f, kSteel); Y(m, -0.34f, 1.54f, 0.3f, 0.13f, 0.17f, 0.05f, kWhiteC);
        R(m, -0.4f, 1.54f, -0.4f, -0.4f, 2.0f, -0.4f, 0.012f, kSteel); G(m, -0.4f, 2.03f, -0.4f, 0.03f, 0.03f, 0.03f, kRed);
        for (int k = 0; k < 4; ++k) B(m, -0.66f + 0.44f * static_cast<float>(k), 0.15f, 0.93f, 0.14f, 0.05f, 0.02f, kStoneD);
    }
    { Mesh& m = bld[16];                                                                 // 16 WALL SEGMENT (1 x 1): a thick stone wall with a crenellated top, a gate post and a team banner
        B(m, 0, 0.08f, 0, 0.5f, 0.08f, 0.5f, kStoneD); B(m, 0, 0.4f, 0, 0.46f, 0.32f, 0.2f, kStone); B(m, 0, 0.74f, 0, 0.48f, 0.03f, 0.23f, kStoneD);
        Merlons(m, -0.38f, 0.0f, 0.38f, 0.0f, 0.82f, 5, 0.06f, kStone); Merlons(m, -0.38f, 0.17f, 0.38f, 0.17f, 0.82f, 5, 0.05f, kStone); Merlons(m, -0.38f, -0.17f, 0.38f, -0.17f, 0.82f, 5, 0.05f, kStone);
        B(m, 0.42f, 0.5f, 0.0f, 0.08f, 0.42f, 0.24f, kStone); B(m, 0.42f, 0.95f, 0.0f, 0.1f, 0.04f, 0.26f, kStoneD); B(m, -0.42f, 0.5f, 0.0f, 0.08f, 0.42f, 0.24f, kStone); B(m, -0.42f, 0.95f, 0.0f, 0.1f, 0.04f, 0.26f, kStoneD);
        T(m, 0.0f, 0.48f, 0.21f, 0.1f, 0.18f, 0.012f); for (int k = 0; k < 3; ++k) B(m, -0.3f + 0.3f * static_cast<float>(k), 0.5f, 0.2f, 0.02f, 0.2f, 0.01f, kStoneD);
    }
    { Mesh& m = bld[17];                                                                 // 17 SUPPLY DEPOT (2 x 2): a warehouse with roof vents, stacked cargo containers, pallets and a small crane
        B(m, 0, 0.04f, 0, 1.0f, 0.04f, 1.0f, kStoneD); B(m, -0.2f, 0.4f, -0.45f, 0.72f, 0.32f, 0.45f, kConc); Roof(m, -0.2f, 0.72f, -0.45f, 0.76f, 0.48f, 0.7f, 0.08f, 0.16f, kWhite, true);
        for (int k = 0; k < 3; ++k) Y(m, -0.65f + 0.45f * static_cast<float>(k), 0.88f, -0.45f, 0.07f, 0.07f, 0.06f, kSteel);
        WinZ(m, -0.2f, 0.5f, 0.005f, 0.3f, 0.2f, 4, 1, 0.09f, 0.07f, 1.0f, 171u); B(m, -0.2f, 0.26f, 0.01f, 0.28f, 0.2f, 0.02f, kDark); for (int k = 0; k < 5; ++k) B(m, -0.2f, 0.1f + 0.08f * static_cast<float>(k), 0.03f, 0.28f, 0.008f, 0.01f, kSteelD);
        const MyColor cc[4] = { MyColor(200, 70, 60, 255), MyColor(60, 110, 200, 255), MyColor(220, 170, 50, 255), MyColor(70, 150, 90, 255) };
        for (int r2 = 0; r2 < 2; ++r2) for (int c2 = 0; c2 < 3; ++c2) { const float x = 0.2f + 0.26f * static_cast<float>(c2); if (r2 == 1 && c2 == 2) continue; B(m, x, 0.14f + 0.2f * static_cast<float>(r2), 0.6f, 0.12f, 0.09f, 0.2f, cc[(r2 * 3 + c2) & 3]); for (int rib = -1; rib <= 1; ++rib) B(m, x + 0.04f * static_cast<float>(rib), 0.14f + 0.2f * static_cast<float>(r2), 0.805f, 0.006f, 0.08f, 0.006f, kSteelD); }
        for (int k = 0; k < 4; ++k) B(m, -0.85f + 0.14f * static_cast<float>(k), 0.07f, 0.65f, 0.06f, 0.04f, 0.06f, kRust);
        R(m, 0.85f, 0.0f, -0.4f, 0.85f, 0.9f, -0.4f, 0.03f, kYellow); R(m, 0.85f, 0.9f, -0.4f, 0.4f, 0.9f, -0.4f, 0.025f, kYellow); R(m, 0.5f, 0.9f, -0.4f, 0.5f, 0.6f, -0.4f, 0.006f, kSteel);
        B(m, -0.6f, 0.1f, 0.2f, 0.16f, 0.06f, 0.1f, kYellow); B(m, 0.0f, 0.02f, 0.97f, 0.9f, 0.015f, 0.01f, kSteelD);
    }
    { Mesh& m = bld[18];                                                                 // 18 ACADEMY (2 x 2): a stately hall with columns and a pediment, a drill yard with obstacles, a flag and a training tower
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); B(m, -0.1f, 0.12f, -0.3f, 0.82f, 0.07f, 0.55f, kStone); B(m, -0.1f, 0.5f, -0.35f, 0.7f, 0.31f, 0.4f, kConc);
        for (int k = 0; k < 6; ++k) Y(m, -0.7f + 0.24f * static_cast<float>(k), 0.19f, 0.12f, 0.045f, 0.04f, 0.64f, kWhiteC);                          // the columns
        B(m, -0.1f, 0.86f, 0.1f, 0.78f, 0.04f, 0.1f, kStoneD); AddTaper(m, MyVector(-0.1f, 0.9f, 0.1f), 0.76f, 0.1f, MyVector(-0.1f, 1.08f, 0.1f), 0.0f, 0.1f, kWhite, 1.0f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;   // pediment
        T(m, -0.1f, 0.98f, 0.12f, 0.14f, 0.06f, 0.02f, 0.8f); B(m, -0.1f, 0.32f, 0.17f, 0.18f, 0.22f, 0.02f, kDark); WinZ(m, -0.1f, 0.58f, 0.055f, 0.3f, 0.2f, 4, 1, 0.08f, 0.08f, 1.0f, 181u);
        Roof(m, -0.1f, 0.81f, -0.35f, 0.72f, 0.42f, 0.5f, 0.2f, 0.2f, kWhite, true, 0.9f);
        R(m, 0.8f, 0.0f, 0.7f, 0.8f, 1.3f, 0.7f, 0.014f, kSteel); T(m, 0.92f, 1.18f, 0.7f, 0.12f, 0.08f, 0.01f);                                       // flagpole
        B(m, 0.78f, 0.4f, -0.5f, 0.12f, 0.4f, 0.12f, kSteelD); B(m, 0.78f, 0.84f, -0.5f, 0.17f, 0.04f, 0.17f, kStoneD); for (int k = 0; k < 6; ++k) R(m, 0.7f, 0.12f * static_cast<float>(k + 1), -0.38f, 0.86f, 0.12f * static_cast<float>(k + 1), -0.38f, 0.01f, kSteel);   // training tower
        B(m, 0.1f, 0.12f, 0.7f, 0.3f, 0.05f, 0.04f, kRust); B(m, 0.1f, 0.2f, 0.7f, 0.05f, 0.04f, 0.04f, kRust); B(m, -0.4f, 0.07f, 0.7f, 0.18f, 0.03f, 0.1f, kKhaki); B(m, 0.45f, 0.08f, 0.7f, 0.08f, 0.08f, 0.1f, kStoneD);   // the obstacle course
        for (int k = 0; k < 5; ++k) B(m, -0.8f + 0.2f * static_cast<float>(k), 0.052f, 0.9f, 0.08f, 0.008f, 0.02f, (k & 1) ? kYellow : kDark);
    }
    // ------------------------------------------------------------------------------------------------------------------------------ UNITS (face +X, y up)
    // 0 RIFLEMAN  1 MEDIC  2 SCOUT  3 TANK  4 ARTILLERY  5 FIGHTER  6 GUNSHIP  7 WORKER  8 GRENADIER  9 SNIPER  10 ENGINEER  11 COMMANDO  12 FLAK TRUCK  13 ROCKET LAUNCHER  14 MAMMOTH
    // 15 ATTACK HELICOPTER  16 RECON COPTER  17 BOMBER  18 INTERCEPTOR  19 STRIKE DRONE  20 AIRSHIP  21 GYROCOPTER
    { Mesh& m = unit[0]; Human(m, true, kOlive, kOlive); R(m, 0.0f, 0.62f, 0.0f, 0.4f, 0.66f, 0.0f, 0.02f, kBlack); B(m, 0.2f, 0.62f, 0.0f, 0.06f, 0.05f, 0.03f, kBlack); }
    { Mesh& m = unit[1]; Human(m, false, kWhiteC, kWhiteC); B(m, -0.1f, 0.62f, 0.0f, 0.03f, 0.1f, 0.1f, kRed); G(m, 0.0f, 0.97f, 0.0f, 0.03f, 0.05f, 0.03f, kGreen); B(m, -0.14f, 0.55f, 0.0f, 0.06f, 0.12f, 0.1f, kWhiteC); G(m, -0.2f, 0.6f, 0.0f, 0.005f, 0.1f, 0.03f, kGreen); G(m, -0.2f, 0.6f, 0.0f, 0.005f, 0.03f, 0.1f, kGreen); }
    { Mesh& m = unit[2];                                                                // SCOUT: a fast buggy with a roll cage and a mounted gun
        B(m, 0.0f, 0.18f, 0.0f, 0.46f, 0.07f, 0.24f, kSteelD); T(m, 0.12f, 0.28f, 0.0f, 0.34f, 0.07f, 0.22f); T(m, -0.22f, 0.33f, 0.0f, 0.18f, 0.06f, 0.2f, 0.85f);
        for (int k = 0; k < 4; ++k) { const float sx = (k & 1) ? 1.0f : -1.0f, sz = (k & 2) ? 1.0f : -1.0f; R(m, 0.12f * sx, 0.32f, 0.2f * sz, 0.0f * sx, 0.6f, 0.2f * sz, 0.014f, kSteel); Y(m, 0.3f * sx, 0.0f, 0.3f * sz, 0.13f, 0.13f, 0.1f, kBlack); }
        R(m, 0.0f, 0.6f, -0.2f, 0.0f, 0.6f, 0.2f, 0.014f, kSteel); R(m, -0.1f, 0.38f, 0.0f, 0.2f, 0.56f, 0.0f, 0.02f, kSteelD); R(m, 0.2f, 0.56f, 0.0f, 0.5f, 0.58f, 0.0f, 0.018f, kBlack); G(m, 0.46f, 0.26f, 0.12f, 0.03f, 0.03f, 0.05f, kLamp); G(m, 0.46f, 0.26f, -0.12f, 0.03f, 0.03f, 0.05f, kLamp);
    }
    { Mesh& m = unit[3];                                                                // TANK
        B(m, 0.0f, 0.12f, 0.36f, 0.55f, 0.1f, 0.1f, kBlack); B(m, 0.0f, 0.12f, -0.36f, 0.55f, 0.1f, 0.1f, kBlack); for (int k = 0; k < 5; ++k) { Y(m, -0.4f + 0.2f * static_cast<float>(k), 0.04f, 0.46f, 0.07f, 0.07f, 0.02f, kSteelD); }
        T(m, 0.0f, 0.3f, 0.0f, 0.5f, 0.1f, 0.3f); AddTaper(m, MyVector(0.0f, 0.4f, 0.0f), 0.5f, 0.3f, MyVector(0.1f, 0.44f, 0.0f), 0.35f, 0.26f, kWhite, 1.0f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        T(m, 0.0f, 0.55f, 0.0f, 0.26f, 0.1f, 0.22f, 0.9f); B(m, 0.0f, 0.65f, 0.0f, 0.1f, 0.02f, 0.1f, kSteelD); X(m, 0.2f, 0.85f, 0.56f, 0.0f, 0.04f, kSteelD); X(m, 0.8f, 0.9f, 0.56f, 0.0f, 0.055f, kBlack);
        R(m, -0.1f, 0.65f, 0.0f, -0.25f, 0.9f, 0.0f, 0.01f, kSteel); G(m, 0.5f, 0.3f, 0.2f, 0.02f, 0.03f, 0.04f, kLamp);
    }
    { Mesh& m = unit[4];                                                                // ARTILLERY
        B(m, 0.0f, 0.12f, 0.36f, 0.55f, 0.1f, 0.1f, kBlack); B(m, 0.0f, 0.12f, -0.36f, 0.55f, 0.1f, 0.1f, kBlack); T(m, -0.05f, 0.3f, 0.0f, 0.5f, 0.1f, 0.3f);
        T(m, -0.1f, 0.5f, 0.0f, 0.28f, 0.12f, 0.24f, 0.9f); R(m, -0.1f, 0.55f, 0.0f, 0.78f, 1.0f, 0.0f, 0.06f, kSteelD); R(m, 0.5f, 0.82f, 0.0f, 0.88f, 1.1f, 0.0f, 0.075f, kBlack); B(m, 0.2f, 0.7f, 0.0f, 0.06f, 0.06f, 0.1f, kSteel);
        B(m, -0.5f, 0.38f, 0.0f, 0.08f, 0.08f, 0.2f, kRust); B(m, -0.5f, 0.2f, -0.2f, 0.1f, 0.04f, 0.05f, kSteelD);
    }
    { Mesh& m = unit[5];                                                                // FIGHTER: a delta-wing jet
        T(m, 0.0f, 0.0f, 0.0f, 0.55f, 0.07f, 0.09f); AddTaper(m, MyVector(0.45f, 0.0f, 0.0f), 0.1f, 0.07f, MyVector(0.8f, 0.0f, 0.0f), 0.01f, 0.01f, kSteel, 1.0f);
        AddMembrane(m, { MyVector(0.2f, 0.0f, 0.08f), MyVector(-0.45f, 0.0f, 0.55f), MyVector(-0.5f, 0.0f, 0.08f) }, kWhite, 1.0f); for (size_t i = m.faces.size() - 2; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        AddMembrane(m, { MyVector(0.2f, 0.0f, -0.08f), MyVector(-0.45f, 0.0f, -0.55f), MyVector(-0.5f, 0.0f, -0.08f) }, kWhite, 1.0f); for (size_t i = m.faces.size() - 2; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        B(m, -0.4f, 0.14f, 0.0f, 0.12f, 0.12f, 0.012f, kSteel); B(m, 0.15f, 0.09f, 0.0f, 0.14f, 0.04f, 0.05f, kGlass); G(m, -0.58f, 0.0f, 0.0f, 0.03f, 0.05f, 0.05f, MyColor(255, 160, 60, 255));
    }
    { Mesh& m = unit[6];                                                                // GUNSHIP: a heavy twin-engine attack craft with wing pods
        T(m, 0.0f, 0.0f, 0.0f, 0.6f, 0.12f, 0.16f); AddTaper(m, MyVector(0.5f, 0.0f, 0.0f), 0.14f, 0.12f, MyVector(0.85f, -0.02f, 0.0f), 0.02f, 0.03f, kSteel, 1.0f); B(m, 0.3f, 0.12f, 0.0f, 0.2f, 0.05f, 0.1f, kGlass);
        B(m, -0.05f, 0.0f, 0.0f, 0.28f, 0.015f, 0.6f, kSteelD); T(m, -0.05f, 0.03f, 0.0f, 0.24f, 0.015f, 0.58f, 0.9f);
        for (int k = 0; k < 2; ++k) { const float z = k ? 0.42f : -0.42f; X(m, -0.3f, 0.2f, 0.0f, z, 0.07f, kSteel); X(m, 0.2f, 0.5f, -0.06f, z, 0.025f, kBlack); G(m, -0.32f, 0.0f, z, 0.03f, 0.05f, 0.05f, MyColor(255, 160, 60, 255)); }
        B(m, -0.55f, 0.15f, 0.0f, 0.1f, 0.14f, 0.012f, kSteel);
    }
    { Mesh& m = unit[7]; Human(m, false, kOrange, MyColor(255, 214, 40, 255)); R(m, 0.0f, 0.5f, 0.2f, 0.34f, 0.74f, 0.2f, 0.018f, kSteelD); B(m, 0.36f, 0.76f, 0.2f, 0.1f, 0.025f, 0.02f, kSteel); }
    { Mesh& m = unit[8]; Human(m, true, kOlive, kBlack, 1.25f); X(m, 0.0f, 0.55f, 0.62f, 0.0f, 0.05f, kBlack); X(m, 0.5f, 0.6f, 0.62f, 0.0f, 0.075f, kRed); B(m, -0.1f, 0.6f, 0.0f, 0.04f, 0.1f, 0.14f, kKhaki); B(m, 0.0f, 0.46f, 0.15f, 0.04f, 0.04f, 0.04f, kBlack); B(m, 0.0f, 0.46f, -0.15f, 0.04f, 0.04f, 0.04f, kBlack); }
    { Mesh& m = unit[9]; Human(m, false, kOlive, kOlive); for (int k = 0; k < 5; ++k) B(m, -0.08f, 0.5f + 0.1f * static_cast<float>(k & 1), (-0.14f + 0.07f * static_cast<float>(k)), 0.03f, 0.1f, 0.02f, MyColor(60, 100, 56, 255)); R(m, -0.1f, 0.62f, 0.0f, 0.85f, 0.66f, 0.0f, 0.016f, kBlack); B(m, 0.3f, 0.7f, 0.0f, 0.06f, 0.025f, 0.025f, kSteelD); }
    { Mesh& m = unit[10]; Human(m, false, kWhiteC, MyColor(60, 110, 220, 255)); B(m, -0.12f, 0.58f, 0.0f, 0.05f, 0.14f, 0.12f, kOrange); R(m, 0.1f, 0.6f, 0.2f, 0.34f, 0.84f, 0.2f, 0.02f, kSteelD); B(m, 0.36f, 0.88f, 0.2f, 0.08f, 0.02f, 0.03f, kSteel); G(m, 0.0f, 0.5f, 0.0f, 0.1f, 0.012f, 0.17f, kYellow); }
    { Mesh& m = unit[11]; Human(m, false, kBlack, MyColor(200, 40, 40, 255)); B(m, 0.0f, 0.86f, 0.0f, 0.085f, 0.02f, 0.085f, kRed); R(m, 0.0f, 0.55f, 0.18f, 0.28f, 0.6f, 0.18f, 0.016f, kSteelD); R(m, 0.0f, 0.55f, -0.18f, 0.28f, 0.6f, -0.18f, 0.016f, kSteelD); B(m, 0.0f, 0.5f, 0.0f, 0.1f, 0.03f, 0.18f, kRed); }
    { Mesh& m = unit[12];                                                               // FLAK TRUCK: a hull with a rotating mount, twin barrels raised, a radar dish
        B(m, 0.0f, 0.12f, 0.36f, 0.5f, 0.1f, 0.1f, kBlack); B(m, 0.0f, 0.12f, -0.36f, 0.5f, 0.1f, 0.1f, kBlack); T(m, 0.0f, 0.3f, 0.0f, 0.48f, 0.1f, 0.3f); T(m, -0.3f, 0.45f, 0.0f, 0.16f, 0.1f, 0.2f, 0.9f);
        Y(m, 0.1f, 0.4f, 0.0f, 0.22f, 0.2f, 0.12f, kSteelD); for (int k = 0; k < 2; ++k) { const float z = k ? 0.08f : -0.08f; R(m, 0.1f, 0.58f, z, 0.62f, 1.05f, z, 0.03f, kSteelD); R(m, 0.5f, 0.94f, z, 0.74f, 1.13f, z, 0.042f, kBlack); }
        R(m, -0.3f, 0.55f, 0.0f, -0.3f, 0.8f, 0.0f, 0.012f, kSteel); Y(m, -0.3f, 0.8f, 0.0f, 0.12f, 0.03f, 0.04f, kWhiteC); G(m, 0.45f, 0.3f, 0.2f, 0.02f, 0.03f, 0.04f, kLamp);
    }
    { Mesh& m = unit[13];                                                               // ROCKET LAUNCHER: a truck chassis with a rear pod of six rockets raised at 40 degrees
        B(m, 0.0f, 0.2f, 0.0f, 0.58f, 0.08f, 0.26f, kSteelD); T(m, 0.35f, 0.34f, 0.0f, 0.22f, 0.14f, 0.24f); G(m, 0.5f, 0.38f, 0.0f, 0.012f, 0.07f, 0.18f, kGlass);
        for (int k = 0; k < 6; ++k) { const float sx = (k % 3 == 0) ? -1.0f : ((k % 3 == 1) ? 0.0f : 1.0f); (void)sx; }
        B(m, -0.2f, 0.34f, 0.0f, 0.34f, 0.04f, 0.26f, kSteel);
        for (int r2 = 0; r2 < 2; ++r2) for (int c2 = 0; c2 < 3; ++c2) Missile(m, -0.55f, 0.45f + 0.12f * static_cast<float>(r2), -0.16f + 0.16f * static_cast<float>(c2), 0.1f, 0.85f + 0.12f * static_cast<float>(r2), -0.16f + 0.16f * static_cast<float>(c2), 0.045f, r2 == 0);
        for (int k = 0; k < 6; ++k) Y(m, (k & 1) ? 0.4f : -0.35f, 0.0f, (k & 2) ? 0.3f : -0.3f, 0.13f, 0.13f, 0.1f, kBlack, false, 1.0f, 8);
    }
    { Mesh& m = unit[14];                                                               // MAMMOTH: a huge heavily armoured tank with skirts, a big turret and twin cannon
        B(m, 0.0f, 0.15f, 0.5f, 0.7f, 0.13f, 0.13f, kBlack); B(m, 0.0f, 0.15f, -0.5f, 0.7f, 0.13f, 0.13f, kBlack); for (int k = 0; k < 7; ++k) { Y(m, -0.58f + 0.19f * static_cast<float>(k), 0.05f, 0.64f, 0.09f, 0.09f, 0.025f, kSteelD); Y(m, -0.58f + 0.19f * static_cast<float>(k), 0.05f, -0.64f, 0.09f, 0.09f, 0.025f, kSteelD); }
        T(m, 0.0f, 0.42f, 0.0f, 0.68f, 0.16f, 0.42f); AddTaper(m, MyVector(0.0f, 0.58f, 0.0f), 0.68f, 0.42f, MyVector(0.1f, 0.66f, 0.0f), 0.5f, 0.34f, kWhite, 1.0f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        B(m, 0.0f, 0.34f, 0.58f, 0.7f, 0.11f, 0.03f, kSteel); B(m, 0.0f, 0.34f, -0.58f, 0.7f, 0.11f, 0.03f, kSteel);
        T(m, 0.0f, 0.82f, 0.0f, 0.4f, 0.14f, 0.32f, 0.9f); AddTaper(m, MyVector(0.0f, 0.96f, 0.0f), 0.4f, 0.32f, MyVector(0.0f, 1.04f, 0.0f), 0.26f, 0.22f, kWhite, 0.85f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        X(m, 0.35f, 1.1f, 0.86f, 0.12f, 0.06f, kSteelD); X(m, 0.35f, 1.1f, 0.86f, -0.12f, 0.06f, kSteelD); X(m, 1.0f, 1.2f, 0.86f, 0.12f, 0.08f, kBlack); X(m, 1.0f, 1.2f, 0.86f, -0.12f, 0.08f, kBlack);
        B(m, -0.3f, 1.0f, 0.2f, 0.1f, 0.025f, 0.1f, kSteel); R(m, -0.4f, 1.0f, -0.2f, -0.6f, 1.4f, -0.2f, 0.012f, kSteel); G(m, 0.62f, 0.4f, 0.3f, 0.02f, 0.03f, 0.05f, kLamp); G(m, 0.62f, 0.4f, -0.3f, 0.02f, 0.03f, 0.05f, kLamp);
    }
    { Mesh& m = unit[15];                                                               // ATTACK HELICOPTER: a slim fuselage, a tail boom and fin, stub wings with rockets, skids and a rotor mast (the blades rotate in RtDrawUnit)
        T(m, 0.0f, 0.0f, 0.0f, 0.34f, 0.12f, 0.12f); AddTaper(m, MyVector(0.3f, 0.0f, 0.0f), 0.1f, 0.11f, MyVector(0.52f, -0.04f, 0.0f), 0.02f, 0.04f, kSteel, 1.0f); B(m, 0.3f, 0.09f, 0.0f, 0.12f, 0.06f, 0.09f, kGlass);
        R(m, -0.3f, 0.02f, 0.0f, -0.95f, 0.1f, 0.0f, 0.045f, kSteelD); B(m, -0.92f, 0.2f, 0.0f, 0.1f, 0.12f, 0.012f, kSteel); B(m, -0.96f, 0.1f, 0.03f, 0.012f, 0.1f, 0.03f, kSteel);
        R(m, 0.0f, 0.12f, 0.0f, 0.0f, 0.24f, 0.0f, 0.03f, kSteelD);
        B(m, 0.0f, 0.0f, 0.0f, 0.1f, 0.012f, 0.3f, kSteelD); for (int k = 0; k < 2; ++k) { const float z = k ? 0.3f : -0.3f; X(m, -0.1f, 0.2f, -0.05f, z, 0.035f, kBlack); G(m, -0.12f, -0.05f, z, 0.02f, 0.02f, 0.02f, kLamp); R(m, -0.2f, -0.12f, z * 0.8f, 0.2f, -0.12f, z * 0.8f, 0.012f, kSteelD); R(m, 0.0f, -0.12f, z * 0.8f, 0.0f, -0.02f, z * 0.4f, 0.012f, kSteelD); }
        R(m, 0.46f, -0.05f, 0.0f, 0.6f, -0.08f, 0.0f, 0.02f, kBlack);
    }
    { Mesh& m = unit[16];                                                               // RECON COPTER: a small bubble-cabin craft with a tail boom, sensor ball and rotor mast
        Y(m, 0.0f, -0.08f, 0.0f, 0.15f, 0.15f, 0.2f, kGlass, false, 1.0f, 8); T(m, 0.0f, -0.04f, 0.0f, 0.18f, 0.06f, 0.1f); R(m, -0.1f, 0.0f, 0.0f, -0.7f, 0.06f, 0.0f, 0.03f, kSteelD); B(m, -0.68f, 0.14f, 0.0f, 0.07f, 0.1f, 0.012f, kSteel);
        R(m, 0.0f, 0.12f, 0.0f, 0.0f, 0.22f, 0.0f, 0.02f, kSteelD);
        G(m, 0.16f, -0.08f, 0.0f, 0.05f, 0.05f, 0.05f, kGreen); R(m, -0.12f, -0.16f, 0.1f, 0.12f, -0.16f, 0.1f, 0.01f, kSteelD); R(m, -0.12f, -0.16f, -0.1f, 0.12f, -0.16f, -0.1f, 0.01f, kSteelD);
    }
    { Mesh& m = unit[17];                                                               // BOMBER: a long heavy body, straight wings, four engines and a bomb bay
        T(m, 0.0f, 0.0f, 0.0f, 0.7f, 0.1f, 0.11f); AddTaper(m, MyVector(0.6f, 0.0f, 0.0f), 0.1f, 0.1f, MyVector(0.95f, -0.01f, 0.0f), 0.02f, 0.03f, kSteel, 1.0f); B(m, 0.42f, 0.1f, 0.0f, 0.16f, 0.04f, 0.08f, kGlass);
        B(m, 0.0f, 0.0f, 0.0f, 0.2f, 0.012f, 0.82f, kSteelD); T(m, 0.0f, 0.025f, 0.0f, 0.17f, 0.012f, 0.8f, 0.9f);
        for (int k = 0; k < 4; ++k) { const float z = (k < 2 ? 1.0f : -1.0f) * (0.28f + 0.26f * static_cast<float>(k & 1)); X(m, -0.15f, 0.3f, -0.06f, z, 0.06f, kSteel); G(m, -0.18f, -0.06f, z, 0.025f, 0.05f, 0.05f, MyColor(255, 150, 50, 255)); }
        B(m, -0.7f, 0.0f, 0.0f, 0.1f, 0.012f, 0.3f, kSteelD); B(m, -0.7f, 0.15f, 0.0f, 0.1f, 0.15f, 0.012f, kSteel); B(m, 0.0f, -0.1f, 0.0f, 0.26f, 0.02f, 0.06f, kDark); for (int k = 0; k < 3; ++k) Y(m, -0.15f + 0.15f * static_cast<float>(k), -0.2f, 0.0f, 0.04f, 0.03f, 0.09f, kBlack);
    }
    { Mesh& m = unit[18];                                                               // INTERCEPTOR: a slim needle with swept wings and twin tails
        T(m, 0.0f, 0.0f, 0.0f, 0.6f, 0.05f, 0.06f); AddTaper(m, MyVector(0.5f, 0.0f, 0.0f), 0.06f, 0.05f, MyVector(0.95f, 0.0f, 0.0f), 0.005f, 0.005f, kSteel, 1.0f); B(m, 0.2f, 0.07f, 0.0f, 0.12f, 0.03f, 0.04f, kGlass);
        AddMembrane(m, { MyVector(0.1f, 0.0f, 0.06f), MyVector(-0.5f, 0.0f, 0.48f), MyVector(-0.55f, 0.0f, 0.06f) }, kWhite, 1.0f); for (size_t i = m.faces.size() - 2; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        AddMembrane(m, { MyVector(0.1f, 0.0f, -0.06f), MyVector(-0.5f, 0.0f, -0.48f), MyVector(-0.55f, 0.0f, -0.06f) }, kWhite, 1.0f); for (size_t i = m.faces.size() - 2; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        B(m, -0.5f, 0.14f, 0.12f, 0.1f, 0.14f, 0.01f, kSteel); B(m, -0.5f, 0.14f, -0.12f, 0.1f, 0.14f, 0.01f, kSteel); G(m, -0.62f, 0.0f, 0.0f, 0.03f, 0.04f, 0.04f, MyColor(255, 170, 70, 255));
    }
    { Mesh& m = unit[19];                                                               // STRIKE DRONE: a small quad-rotor with a sensor eye and a chin gun
        T(m, 0.0f, 0.0f, 0.0f, 0.16f, 0.05f, 0.16f); Y(m, 0.1f, -0.06f, 0.0f, 0.06f, 0.06f, 0.08f, kBlack); G(m, 0.17f, -0.01f, 0.0f, 0.02f, 0.03f, 0.03f, MyColor(255, 60, 60, 255)); X(m, 0.1f, 0.34f, -0.06f, 0.0f, 0.016f, kSteelD);
        for (int k = 0; k < 4; ++k) { const float sx = (k & 1) ? 1.0f : -1.0f, sz = (k & 2) ? 1.0f : -1.0f; R(m, 0.0f, 0.0f, 0.0f, 0.26f * sx, 0.02f, 0.26f * sz, 0.014f, kSteelD); Y(m, 0.26f * sx, 0.02f, 0.26f * sz, 0.03f, 0.03f, 0.04f, kSteel); R(m, 0.26f * sx - 0.12f, 0.07f, 0.26f * sz, 0.26f * sx + 0.12f, 0.07f, 0.26f * sz, 0.008f, kBlack); }
    }
    { Mesh& m = unit[20];                                                               // AIRSHIP: a big envelope built from stacked rings with fins, a gondola with windows, props and side guns
        const float rr[7] = { 0.14f, 0.32f, 0.44f, 0.48f, 0.44f, 0.32f, 0.14f };
        for (int k = 0; k < 6; ++k) { const float x0 = -0.95f + 0.32f * static_cast<float>(k), ra = rr[k], rb = rr[k + 1]; const int base = static_cast<int>(m.verts.size()); const int n = 10; for (int j = 0; j < n; ++j) { const float a = 6.2831853f * static_cast<float>(j) / static_cast<float>(n); m.verts.push_back(MyVector(x0, 0.4f + FastTrig::Cos(a) * ra * 0.8f, FastTrig::Sin(a) * ra)); } for (int j = 0; j < n; ++j) { const float a = 6.2831853f * static_cast<float>(j) / static_cast<float>(n); m.verts.push_back(MyVector(x0 + 0.32f, 0.4f + FastTrig::Cos(a) * rb * 0.8f, FastTrig::Sin(a) * rb)); }
            for (int j = 0; j < n; ++j) { const int j2 = (j + 1) % n; AddFaceAuto(m, { base + j, base + j2, base + n + j2, base + n + j }, MyVector(x0 + 0.16f, 0.4f, 0.0f), (j & 1) ? 0.92f : 1.0f, false, kWhite); } }
        B(m, -0.1f, 0.0f, 0.0f, 0.34f, 0.07f, 0.11f, kSteelD); T(m, -0.1f, 0.0f, 0.0f, 0.3f, 0.03f, 0.115f, 0.85f);
        for (int k = 0; k < 5; ++k) { G(m, -0.3f + 0.12f * static_cast<float>(k), 0.02f, 0.118f, 0.035f, 0.025f, 0.01f, kLamp); G(m, -0.3f + 0.12f * static_cast<float>(k), 0.02f, -0.118f, 0.035f, 0.025f, 0.01f, kLamp); }
        R(m, -0.2f, 0.07f, 0.0f, -0.2f, 0.32f, 0.0f, 0.016f, kSteelD); R(m, 0.1f, 0.07f, 0.0f, 0.1f, 0.34f, 0.0f, 0.016f, kSteelD);
        B(m, -0.92f, 0.4f, 0.0f, 0.1f, 0.3f, 0.012f, kSteel); B(m, -0.92f, 0.4f, 0.0f, 0.1f, 0.012f, 0.3f, kSteel); T(m, -0.92f, 0.4f, 0.0f, 0.08f, 0.26f, 0.014f, 0.9f);
        for (int k = 0; k < 2; ++k) { const float z = k ? 0.3f : -0.3f; Y(m, -0.5f, 0.28f, z, 0.07f, 0.07f, 0.14f, kSteel); B(m, -0.5f, 0.35f, z * 1.1f, 0.05f, 0.04f, 0.04f, kBlack); R(m, -0.62f, 0.35f, z * 1.1f, -0.38f, 0.35f, z * 1.1f, 0.01f, kBlack); X(m, 0.15f, 0.5f, 0.08f, z * 0.5f, 0.02f, kBlack); }
    }
    { Mesh& m = unit[21];                                                               // GYROCOPTER: a one-man open frame with a pusher prop, a tall rotor mast, a seat and skids
        B(m, 0.0f, -0.02f, 0.0f, 0.34f, 0.025f, 0.05f, kSteelD); T(m, 0.1f, 0.06f, 0.0f, 0.12f, 0.07f, 0.09f); B(m, 0.0f, 0.04f, 0.0f, 0.06f, 0.04f, 0.08f, kBlack); T(m, 0.0f, 0.2f, 0.0f, 0.06f, 0.1f, 0.08f); B(m, 0.0f, 0.34f, 0.0f, 0.05f, 0.05f, 0.05f, kSkin); B(m, 0.0f, 0.4f, 0.0f, 0.055f, 0.02f, 0.055f, kBlack);
        R(m, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.025f, kSteelD);
        R(m, -0.34f, 0.0f, 0.0f, -0.6f, 0.06f, 0.0f, 0.02f, kSteelD); R(m, -0.6f, 0.0f, -0.12f, -0.6f, 0.14f, 0.12f, 0.012f, kBlack); B(m, -0.55f, 0.16f, 0.0f, 0.05f, 0.1f, 0.01f, kSteel);
        R(m, -0.2f, -0.08f, 0.14f, 0.3f, -0.08f, 0.14f, 0.012f, kSteelD); R(m, -0.2f, -0.08f, -0.14f, 0.3f, -0.08f, -0.14f, 0.012f, kSteelD);
    }
    // ------------------------------------------------------------------------------------------------------------------------------ THE THIRD ROSTER (buildings 19-21, units 22-24)
    { Mesh& m = bld[19];                                                                 // 19 ARMORY (2 x 2): a long forge hall with a team roof, a smoking chimney stack, a loading dock, crates and a weapon rack
        B(m, 0, 0.05f, 0, 0.98f, 0.05f, 0.98f, kStoneD);                                                                                          // slab
        B(m, -0.1f, 0.45f, -0.1f, 0.78f, 0.35f, 0.62f, kStone);                                                                                   // the hall
        B(m, -0.1f, 0.14f, -0.1f, 0.8f, 0.06f, 0.64f, kStoneD);                                                                                   // plinth course
        Roof(m, -0.1f, 0.8f, -0.1f, 0.86f, 0.7f, 0.74f, 0.1f, 0.3f, kWhite, true);                                                                 // team-colour ridge roof
        Y(m, -0.6f, 0.8f, -0.45f, 0.1f, 0.08f, 0.62f, kRust); Y(m, -0.6f, 1.4f, -0.45f, 0.11f, 0.11f, 0.05f, kSteelD);                              // chimney stack with a collar
        B(m, 0.25f, 0.34f, 0.54f, 0.34f, 0.26f, 0.015f, kDark); G(m, 0.25f, 0.34f, 0.552f, 0.28f, 0.2f, 0.01f, MyColor(255, 150, 60, 255));         // the forge doors, glowing
        for (int k = 0; k < 4; ++k) B(m, 0.0f + 0.17f * static_cast<float>(k), 0.34f, 0.56f, 0.012f, 0.27f, 0.012f, kSteelD);                      // door bars
        WinZ(m, -0.5f, 0.55f, 0.525f, 0.2f, 0.2f, 2, 1, 0.07f, 0.09f, 1.0f, 41u); WinX(m, 0.69f, 0.55f, -0.1f, 0.3f, 0.2f, 3, 1, 0.07f, 0.09f, 1.0f, 42u);
        B(m, 0.78f, 0.16f, 0.62f, 0.14f, 0.11f, 0.14f, kKhaki); B(m, 0.66f, 0.12f, 0.8f, 0.12f, 0.08f, 0.12f, kRust); B(m, 0.82f, 0.38f, 0.64f, 0.1f, 0.1f, 0.1f, kKhaki);   // crates
        B(m, 0.85f, 0.16f, -0.5f, 0.1f, 0.12f, 0.35f, kSteelD);                                                                                    // the weapon rack ...
        for (int k = 0; k < 4; ++k) R(m, 0.85f, 0.1f, -0.75f + 0.17f * static_cast<float>(k), 0.85f, 0.46f, -0.75f + 0.17f * static_cast<float>(k), 0.018f, kBlack);   // ... with rifles standing in it
        B(m, 0.65f, 0.1f, -0.85f, 0.14f, 0.05f, 0.1f, kSteel); B(m, 0.65f, 0.17f, -0.85f, 0.07f, 0.04f, 0.06f, kSteelD);                           // an anvil
        Lamp(m, 0.9f, 0.9f, 0.5f); Lamp(m, -0.9f, 0.9f, 0.5f);
    }
    { Mesh& m = bld[20];                                                                 // 20 WATCH TOWER (1 x 1): four splayed legs, cross braces, a railed platform, a glazed team-roofed cabin and a spotlight
        for (int k = 0; k < 4; ++k) { const float sx = (k & 1) ? 1.0f : -1.0f, sz = (k & 2) ? 1.0f : -1.0f; R(m, 0.4f * sx, 0.0f, 0.4f * sz, 0.2f * sx, 1.35f, 0.2f * sz, 0.035f, kSteelD); B(m, 0.4f * sx, 0.03f, 0.4f * sz, 0.07f, 0.03f, 0.07f, kStoneD); }
        for (int lv2 = 0; lv2 < 3; ++lv2) { const float y = 0.3f + 0.4f * static_cast<float>(lv2), w = 0.38f - 0.06f * static_cast<float>(lv2);
            R(m, -w, y, -w, w, y + 0.4f, -w, 0.012f, kSteel); R(m, w, y, -w, -w, y + 0.4f, -w, 0.012f, kSteel); R(m, -w, y, w, w, y + 0.4f, w, 0.012f, kSteel); R(m, w, y, w, -w, y + 0.4f, w, 0.012f, kSteel); }
        B(m, 0, 1.38f, 0, 0.3f, 0.025f, 0.3f, kSteelD);                                                                                           // platform deck
        B(m, 0, 1.46f, 0.29f, 0.3f, 0.015f, 0.01f, kSteel); B(m, 0, 1.46f, -0.29f, 0.3f, 0.015f, 0.01f, kSteel); B(m, 0.29f, 1.46f, 0, 0.01f, 0.015f, 0.3f, kSteel); B(m, -0.29f, 1.46f, 0, 0.01f, 0.015f, 0.3f, kSteel);   // railing
        B(m, -0.08f, 1.6f, 0, 0.17f, 0.18f, 0.2f, kStone); G(m, 0.095f, 1.62f, 0, 0.01f, 0.1f, 0.14f, kGlass); G(m, -0.08f, 1.62f, 0.2f, 0.12f, 0.09f, 0.008f, kGlass);   // the glazed cabin
        Roof(m, -0.08f, 1.78f, 0, 0.24f, 0.26f, 0.02f, 0.02f, 0.2f, kWhite, true);                                                                 // team-colour peaked roof
        Y(m, 0.0f, 1.98f, 0.0f, 0.012f, 0.012f, 0.14f, kSteelD); G(m, 0.0f, 2.14f, 0.0f, 0.03f, 0.03f, 0.03f, kRed);                              // lightning rod and a red beacon
        B(m, 0.24f, 1.5f, 0, 0.05f, 0.05f, 0.06f, kBlack);                                                                                        // the gun mount (the barrel is drawn by the game)
        B(m, 0, 0.35f, 0.395f, 0.1f, 0.18f, 0.01f, kDark);                                                                                        // a ladder hatch at the foot
        for (int k = 0; k < 5; ++k) B(m, 0, 0.22f + 0.2f * static_cast<float>(k), -0.35f + 0.0f, 0.05f, 0.008f, 0.012f, kSteel);                  // ladder rungs
    }
    { Mesh& m = bld[21];                                                                 // 21 CITY HALL (2 x 2): a columned civic building with a pediment, a clock tower with a dome, steps, lamps and window rows
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kConc); B(m, 0, 0.12f, 0.2f, 0.9f, 0.04f, 0.74f, kStoneD);                                           // plaza and a stepped base
        T(m, 0, 0.5f, -0.1f, 0.8f, 0.36f, 0.58f);                                                                                                  // the hall block, team coloured
        B(m, 0, 0.88f, -0.1f, 0.85f, 0.04f, 0.63f, kStoneD);                                                                                      // cornice
        Roof(m, 0, 0.92f, -0.1f, 0.8f, 0.5f, 0.7f, 0.06f, 0.2f, kRust);                                                                           // low copper roof
        for (int k = 0; k < 6; ++k) Y(m, -0.55f + 0.22f * static_cast<float>(k), 0.16f, 0.62f, 0.05f, 0.05f, 0.7f, kWhiteC, false, 1.0f, 8);        // six columns across the front
        B(m, 0, 0.9f, 0.62f, 0.7f, 0.05f, 0.1f, kWhiteC); AddTaper(m, MyVector(0, 0.95f, 0.62f), 0.7f, 0.08f, MyVector(0, 1.15f, 0.62f), 0.02f, 0.02f, kStone, 1.0f);   // architrave and the pediment
        B(m, 0, 0.14f, 0.82f, 0.5f, 0.03f, 0.1f, kConc); B(m, 0, 0.1f, 0.9f, 0.55f, 0.02f, 0.08f, kConc);                                         // entrance steps
        G(m, 0, 0.4f, 0.495f, 0.14f, 0.22f, 0.01f, kLamp);                                                                                        // the lit doorway
        WinZ(m, -0.5f, 0.55f, 0.49f, 0.0f, 0.2f, 1, 2, 0.1f, 0.09f, 1.0f, 51u); WinZ(m, 0.5f, 0.55f, 0.49f, 0.0f, 0.2f, 1, 2, 0.1f, 0.09f, 1.0f, 52u); WinX(m, 0.81f, 0.55f, -0.1f, 0.3f, 0.2f, 3, 2, 0.08f, 0.09f, 1.0f, 53u);
        B(m, 0, 1.2f, -0.35f, 0.28f, 0.28f, 0.28f, kStone); B(m, 0, 1.5f, -0.35f, 0.3f, 0.03f, 0.3f, kStoneD);                                       // the clock tower and its cornice
        G(m, 0, 1.22f, -0.06f, 0.15f, 0.15f, 0.01f, kWhiteC); R(m, 0, 1.22f, -0.05f, 0, 1.33f, -0.05f, 0.01f, kBlack); R(m, 0, 1.22f, -0.05f, 0.09f, 1.22f, -0.05f, 0.01f, kBlack);   // the clock face with hands
        Y(m, 0, 1.53f, -0.35f, 0.24f, 0.2f, 0.12f, kRust, false, 1.0f, 10); Y(m, 0, 1.65f, -0.35f, 0.2f, 0.02f, 0.28f, kWhite, true, 1.0f, 10);        // drum and team-colour dome
        Y(m, 0, 1.92f, -0.35f, 0.012f, 0.012f, 0.16f, kSteelD); G(m, 0, 2.08f, -0.35f, 0.025f, 0.025f, 0.025f, kYellow);                          // the spire and a gold finial
        Lamp(m, -0.9f, 0.9f, 0.45f); Lamp(m, 0.9f, 0.9f, 0.45f); Lamp(m, -0.9f, -0.9f, 0.45f); Lamp(m, 0.9f, -0.9f, 0.45f);
    }
    { Mesh& m = unit[22];                                                                // FLAMETROOPER: a heavy-suited trooper with a team-colour tank pack, a fuel hose and a long nozzle (the flame is drawn by the game)
        Human(m, true, kOlive, kBlack, 1.15f);
        Y(m, -0.16f, 0.42f, 0.0f, 0.08f, 0.08f, 0.34f, kOrange); Y(m, -0.16f, 0.76f, 0.0f, 0.06f, 0.0f, 0.06f, kSteel); Y(m, -0.16f, 0.2f, 0.0f, 0.075f, 0.075f, 0.22f, kRust);      // twin fuel tanks
        R(m, -0.14f, 0.6f, 0.08f, 0.1f, 0.62f, 0.2f, 0.014f, kBlack);                                                                                // hose to the weapon
        X(m, 0.05f, 0.5f, 0.6f, 0.2f, 0.028f, kSteelD); B(m, 0.5f, 0.6f, 0.2f, 0.03f, 0.04f, 0.04f, kBlack); G(m, 0.53f, 0.6f, 0.2f, 0.012f, 0.02f, 0.02f, MyColor(120, 200, 255, 255));   // the nozzle with a blue pilot light
        B(m, 0.0f, 0.97f, 0.0f, 0.1f, 0.05f, 0.1f, kSteelD); G(m, 0.1f, 0.88f, 0.0f, 0.012f, 0.03f, 0.06f, MyColor(255, 140, 60, 255));              // helmet and orange visor
    }
    { Mesh& m = unit[23];                                                                // RAILGUN TANK: wide tracks, a team hull, a boxy turret and a long twin-rail barrel wrapped in glowing coils
        B(m, 0.0f, 0.1f, 0.4f, 0.55f, 0.1f, 0.1f, kBlack); B(m, 0.0f, 0.1f, -0.4f, 0.55f, 0.1f, 0.1f, kBlack);                                      // tracks
        for (int k = 0; k < 5; ++k) { Y(m, -0.42f + 0.21f * static_cast<float>(k), 0.0f, 0.5f, 0.07f, 0.07f, 0.02f, kSteelD); Y(m, -0.42f + 0.21f * static_cast<float>(k), 0.0f, -0.5f, 0.07f, 0.07f, 0.02f, kSteelD); }
        T(m, 0.0f, 0.27f, 0.0f, 0.5f, 0.1f, 0.34f); AddTaper(m, MyVector(0.35f, 0.27f, 0.0f), 0.2f, 0.34f, MyVector(0.55f, 0.27f, 0.0f), 0.1f, 0.3f, kWhite, 0.9f);   // hull and a sloped nose
        for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        B(m, -0.05f, 0.5f, 0.0f, 0.3f, 0.12f, 0.27f, kSteel, 0.9f); B(m, -0.05f, 0.64f, 0.0f, 0.2f, 0.03f, 0.2f, kSteelD);                          // turret and its roof plate
        X(m, 0.2f, 1.0f, 0.52f, 0.06f, 0.025f, kSteelD); X(m, 0.2f, 1.0f, 0.52f, -0.06f, 0.025f, kSteelD);                                          // the two rails
        for (int k = 0; k < 4; ++k) { const float x = 0.32f + 0.17f * static_cast<float>(k); B(m, x, 0.52f, 0.0f, 0.02f, 0.065f, 0.095f, kSteelD); G(m, x, 0.52f, 0.0f, 0.012f, 0.05f, 0.1f, MyColor(110, 190, 255, 255)); }   // coils
        G(m, 1.02f, 0.52f, 0.0f, 0.02f, 0.03f, 0.1f, MyColor(190, 230, 255, 255));                                                                   // muzzle glow
        B(m, -0.3f, 0.7f, -0.12f, 0.05f, 0.05f, 0.05f, kBlack); R(m, -0.3f, 0.75f, -0.12f, -0.3f, 1.0f, -0.12f, 0.01f, kSteelD);                   // sensor and an antenna
        G(m, 0.5f, 0.3f, 0.0f, 0.02f, 0.04f, 0.14f, MyColor(110, 190, 255, 255));                                                                    // hull light bar
    }
    { Mesh& m = unit[24];                                                                // MILITIA: a citizen soldier in a khaki coat and cap with a round shield and a club
        Human(m, false, kKhaki, kOlive, 0.95f);
        T(m, 0.0f, 0.58f, 0.0f, 0.095f, 0.06f, 0.17f, 0.9f);                                                                                       // a team-colour sash across the chest
        Y(m, 0.1f, 0.42f, -0.2f, 0.12f, 0.12f, 0.04f, kSteelD, false, 1.0f, 10); Y(m, 0.12f, 0.44f, -0.2f, 0.06f, 0.06f, 0.02f, kWhite, true, 1.0f, 10);      // the round shield (a team boss)
        R(m, 0.0f, 0.62f, 0.22f, 0.28f, 0.82f, 0.28f, 0.025f, kRust); B(m, 0.3f, 0.84f, 0.28f, 0.04f, 0.04f, 0.04f, kSteelD);                      // the club
    }
    // ------------------------------------------------------------------------------------------------------------------------------ ADVANCED ROSTER (buildings 22-25, units 25-30)
    { Mesh& m = bld[22];                                                                 // POWER STATION: turbine hall, twin stacks, transformer banks and luminous conduits
        B(m, 0, 0.06f, 0, 0.98f, 0.06f, 0.98f, kStoneD); T(m, -0.18f, 0.42f, 0, 0.62f, 0.34f, 0.7f); Roof(m, -0.18f, 0.76f, 0, 0.68f, 0.76f, 0.18f, 0.62f, 0.22f, kWhite, true);
        for (int s = 0; s < 2; ++s) { const float z = s ? 0.48f : -0.48f; Y(m, 0.62f, 0.12f, z, 0.15f, 0.1f, 1.35f, kSteelD); Y(m, 0.62f, 1.47f, z, 0.12f, 0.16f, 0.08f, kRust); }
        for (int k = 0; k < 3; ++k) { B(m, -0.55f + 0.35f * k, 0.22f, 0.72f, 0.12f, 0.16f, 0.12f, kSteel); G(m, -0.55f + 0.35f * k, 0.38f, 0.72f, 0.06f, 0.03f, 0.04f, MyColor(100, 210, 255, 255)); }
        WinX(m, -0.81f, 0.48f, 0, 0.3f, 0.2f, 3, 2, 0.08f, 0.08f, -1.0f, 71u); Lamp(m, 0.9f, 0.9f, 0.55f);
    }
    { Mesh& m = bld[23];                                                                 // DRONE CONTROL HUB: hardened operations block, antenna crown, launch racks and blue guidance lights
        B(m, 0, 0.06f, 0, 0.98f, 0.06f, 0.98f, kStoneD); AddTaper(m, MyVector(0, 0.12f, 0), 0.78f, 0.72f, MyVector(0, 0.82f, 0), 0.58f, 0.52f, kWhite, 0.9f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
        B(m, 0, 0.88f, 0, 0.64f, 0.08f, 0.58f, kSteelD); Y(m, 0, 0.96f, 0, 0.22f, 0.12f, 0.28f, kGlass); Lattice(m, 0, 0, 1.2f, 2.0f, 0.16f, 0.05f, 3, kSteel);
        for (int k = 0; k < 4; ++k) { const float z = -0.63f + 0.42f * k; B(m, 0.72f, 0.32f, z, 0.2f, 0.11f, 0.14f, kDark); G(m, 0.93f, 0.32f, z, 0.015f, 0.05f, 0.08f, MyColor(90, 190, 255, 255)); }
        G(m, 0, 2.06f, 0, 0.05f, 0.05f, 0.05f, kGreen); WinZ(m, -0.2f, 0.5f, 0.535f, 0.25f, 0.2f, 3, 2, 0.08f, 0.08f, 1.0f, 72u);
    }
    { Mesh& m = bld[24];                                                                 // SHIELD ARRAY: armoured generator with four pylons and a bright field core
        B(m, 0, 0.06f, 0, 0.98f, 0.06f, 0.98f, kStoneD); Y(m, 0, 0.12f, 0, 0.62f, 0.48f, 0.55f, kSteelD, false, 1.0f, 12); Y(m, 0, 0.67f, 0, 0.45f, 0.28f, 0.38f, kWhite, true, 1.0f, 12);
        G(m, 0, 1.14f, 0, 0.22f, 0.22f, 0.22f, MyColor(110, 210, 255, 255));
        for (int k = 0; k < 4; ++k) { const float sx = (k & 1) ? 1.0f : -1.0f, sz = (k & 2) ? 1.0f : -1.0f; R(m, 0.55f * sx, 0.12f, 0.55f * sz, 0.72f * sx, 1.35f, 0.72f * sz, 0.035f, kSteel); Y(m, 0.72f * sx, 1.34f, 0.72f * sz, 0.09f, 0.01f, 0.34f, kWhite, true); G(m, 0.72f * sx, 1.72f, 0.72f * sz, 0.045f, 0.045f, 0.045f, MyColor(120, 220, 255, 255)); }
        for (int k = 0; k < 4; ++k) Lamp(m, (k & 1) ? 0.9f : -0.9f, (k & 2) ? 0.9f : -0.9f, 0.35f);
    }
    { Mesh& m = bld[25];                                                                 // SIEGE WORKS: heavy fabrication hall, gantry crane, blast doors, shell racks and work lights
        B(m, 0, 0.06f, 0, 1.0f, 0.06f, 1.0f, kStoneD); T(m, -0.12f, 0.48f, -0.1f, 0.78f, 0.4f, 0.68f); Roof(m, -0.12f, 0.88f, -0.1f, 0.84f, 0.74f, 0.2f, 0.62f, 0.26f, kSteelD);
        G(m, 0.15f, 0.42f, 0.59f, 0.48f, 0.3f, 0.02f, MyColor(255, 170, 75, 255)); for (int k = 0; k < 5; ++k) B(m, -0.25f + 0.2f * k, 0.42f, 0.62f, 0.018f, 0.32f, 0.018f, kSteelD);
        for (int s = 0; s < 2; ++s) { const float z = s ? 0.76f : -0.76f; R(m, -0.85f, 0.15f, z, -0.85f, 1.45f, z, 0.04f, kSteel); R(m, 0.72f, 0.15f, z, 0.72f, 1.45f, z, 0.04f, kSteel); R(m, -0.85f, 1.45f, z, 0.72f, 1.45f, z, 0.04f, kSteel); }
        for (int k = 0; k < 4; ++k) Missile(m, -0.72f + 0.2f * k, 0.18f, -0.82f, -0.72f + 0.2f * k, 0.62f, -0.82f, 0.035f, false); Lamp(m, 0.88f, 0.88f, 0.65f);
    }
    { Mesh& m = unit[25]; Human(m, true, kOlive, kSteelD, 1.2f); B(m, 0.05f, 0.62f, 0, 0.18f, 0.08f, 0.2f, kSteelD); X(m, 0.08f, 0.72f, 0.62f, 0.18f, 0.045f, kBlack); B(m, -0.14f, 0.55f, 0, 0.09f, 0.14f, 0.18f, kKhaki); } // MACHINE GUNNER
    { Mesh& m = unit[26]; Human(m, true, kSteelD, kBlack, 1.25f); B(m, 0.08f, 0.65f, 0, 0.18f, 0.18f, 0.2f, kSteel); G(m, 0.1f, 0.88f, 0, 0.02f, 0.035f, 0.08f, MyColor(100, 210, 255, 255)); X(m, 0.1f, 0.62f, 0.62f, 0.2f, 0.035f, kSteelD); } // SHOCK TROOPER
    { Mesh& m = unit[27]; B(m, 0, 0.12f, 0.42f, 0.62f, 0.12f, 0.12f, kBlack); B(m, 0, 0.12f, -0.42f, 0.62f, 0.12f, 0.12f, kBlack); T(m, 0, 0.34f, 0, 0.68f, 0.24f, 0.38f); AddTaper(m, MyVector(0.42f, 0.4f, 0), 0.28f, 0.38f, MyVector(0.72f, 0.32f, 0), 0.08f, 0.3f, kWhite, 1.0f); for (size_t i=m.faces.size()-6;i<m.faces.size();++i)m.faces[i].fixedColor=false; G(m,0.66f,0.36f,0.24f,0.03f,0.05f,0.08f,kLamp); G(m,0.66f,0.36f,-0.24f,0.03f,0.05f,0.08f,kLamp); } // APC
    { Mesh& m = unit[28]; B(m,0,0.12f,0.45f,0.7f,0.12f,0.13f,kBlack); B(m,0,0.12f,-0.45f,0.7f,0.12f,0.13f,kBlack); T(m,0,0.34f,0,0.62f,0.2f,0.38f); B(m,-0.08f,0.6f,0,0.34f,0.16f,0.3f,kSteel); X(m,0.18f,1.22f,0.68f,0,0.065f,kSteelD); B(m,-0.3f,0.78f,0,0.08f,0.08f,0.1f,kBlack); } // SIEGE TANK
    { Mesh& m = unit[29]; B(m,0,0.1f,0.42f,0.62f,0.1f,0.12f,kBlack); B(m,0,0.1f,-0.42f,0.62f,0.1f,0.12f,kBlack); T(m,0,0.3f,0,0.58f,0.18f,0.36f); for(int k=0;k<4;++k){float z=-0.24f+0.16f*k; Missile(m,-0.18f,0.52f,z,0.72f,0.72f,z,0.035f,true);} G(m,-0.38f,0.55f,0,0.05f,0.05f,0.08f,kRed); } // MISSILE CRAWLER
    { Mesh& m = unit[30]; Y(m,0,-0.1f,0,0.22f,0.16f,0.26f,kWhite,true,1.0f,10); G(m,0.18f,0.02f,0,0.035f,0.06f,0.06f,MyColor(100,210,255,255)); for(int k=0;k<4;++k){float a=1.5708f*k; float x=FastTrig::Cos(a)*0.38f,z=FastTrig::Sin(a)*0.38f; R(m,0,0.02f,0,x,0.02f,z,0.025f,kSteelD); Y(m,x,-0.04f,z,0.1f,0.08f,0.12f,kSteel); G(m,x,-0.08f,z,0.04f,0.03f,0.04f,kLamp);} X(m,0.12f,0.58f,-0.12f,0,0.025f,kBlack); } // GUARDIAN DRONE
    // ------------------------------------------------------------------------------------------------------------------------------ FOURTH WAVE (buildings 26-37, units 31-44)
    const MyColor kBlue(110, 205, 255, 255), kAmber(255, 170, 70, 255), kArmour(96, 104, 118, 255);
    { Mesh& m = bld[26];                                                                 // NUCLEAR SILO (3 x 3): blast apron, a ringed launch tube (doors and warhead are drawn by the game), control bunker, fuel farm, gantry, fence
        B(m, 0, 0.05f, 0, 1.5f, 0.05f, 1.5f, kStoneD); B(m, 0, 0.11f, 0, 1.28f, 0.02f, 1.28f, kConc);
        Y(m, 0, 0.12f, 0, 0.92f, 0.84f, 0.22f, kConc, false, 1.0f, 16); Y(m, 0, 0.34f, 0, 0.78f, 0.72f, 0.2f, kStone, false, 0.95f, 16); Y(m, 0, 0.54f, 0, 0.66f, 0.64f, 0.07f, kSteelD, false, 1.0f, 16);
        Y(m, 0, 0.60f, 0, 0.52f, 0.52f, 0.012f, kDark, false, 1.0f, 16);                                                                       // the black mouth of the shaft
        for (int k = 0; k < 16; ++k) { const float a = 0.3927f * static_cast<float>(k); B(m, FastTrig::Cos(a) * 0.86f, 0.35f, FastTrig::Sin(a) * 0.86f, 0.045f, 0.025f, 0.045f, (k & 1) ? kYellow : kDark); }     // hazard ring
        for (int k = 0; k < 8; ++k) { const float a = 0.7854f * static_cast<float>(k) + 0.39f; R(m, FastTrig::Cos(a) * 0.92f, 0.12f, FastTrig::Sin(a) * 0.92f, FastTrig::Cos(a) * 0.68f, 0.55f, FastTrig::Sin(a) * 0.68f, 0.035f, kSteel); }   // buttress struts
        B(m, -0.85f, 0.14f, 0, 0.42f, 0.02f, 0.62f, kSteelD); B(m, 0.85f, 0.14f, 0, 0.42f, 0.02f, 0.62f, kSteelD);                              // the door runways
        T(m, -0.95f, 0.36f, 1.0f, 0.42f, 0.22f, 0.34f); Roof(m, -0.95f, 0.58f, 1.0f, 0.46f, 0.38f, 0.3f, 0.22f, 0.14f, kStoneD); WinZ(m, -0.95f, 0.4f, 1.345f, 0.18f, 0.1f, 4, 1, 0.06f, 0.05f, 1.0f, 81u);   // control bunker
        B(m, -0.5f, 0.26f, 1.0f, 0.02f, 0.14f, 0.1f, kDark); Y(m, -1.15f, 0.72f, 0.9f, 0.14f, 0.02f, 0.07f, kSteel, false, 1.0f, 10); R(m, -0.75f, 0.7f, 1.1f, -0.75f, 1.35f, 1.1f, 0.012f, kSteel); G(m, -0.75f, 1.37f, 1.1f, 0.03f, 0.03f, 0.03f, kRed);
        for (int k = 0; k < 3; ++k) { const float x = 0.62f + 0.32f * static_cast<float>(k); Y(m, x, 0.12f, -1.15f, 0.13f, 0.13f, 0.62f, kWhiteC); Y(m, x, 0.74f, -1.15f, 0.13f, 0.02f, 0.1f, kSteel); Y(m, x, 0.36f, -1.15f, 0.136f, 0.136f, 0.04f, kRed); }   // propellant tanks
        R(m, 0.62f, 0.2f, -1.0f, 0.55f, 0.2f, -0.6f, 0.025f, kRust); R(m, 0.94f, 0.28f, -1.0f, 0.62f, 0.28f, -0.45f, 0.02f, kRust);
        Lattice(m, 1.12f, 0.95f, 0.12f, 1.65f, 0.2f, 0.13f, 4, kSteelD); B(m, 1.12f, 1.68f, 0.95f, 0.18f, 0.025f, 0.18f, kYellow); R(m, 1.12f, 1.68f, 0.95f, 0.6f, 1.5f, 0.5f, 0.018f, kYellow);   // service gantry
        for (int k = 0; k < 4; ++k) { const float ox = (k & 1) ? 1.3f : -1.3f, oz = (k & 2) ? 1.3f : -1.3f; R(m, ox, 0.1f, oz, ox, 0.68f, oz, 0.025f, kSteelD); }                     // warning lamp posts (the lamps are drawn by the game)
        for (int k = -6; k <= 6; ++k) { const float t = 0.22f * static_cast<float>(k); R(m, t, 0.1f, -1.46f, t, 0.3f, -1.46f, 0.008f, kSteel); R(m, -1.46f, 0.1f, t, -1.46f, 0.3f, t, 0.008f, kSteel); R(m, 1.46f, 0.1f, t, 1.46f, 0.3f, t, 0.008f, kSteel); }
        R(m, -1.4f, 0.29f, -1.46f, 1.4f, 0.29f, -1.46f, 0.007f, kSteel); R(m, -1.46f, 0.29f, -1.4f, -1.46f, 0.29f, 1.4f, 0.007f, kSteel); R(m, 1.46f, 0.29f, -1.4f, 1.46f, 0.29f, 1.4f, 0.007f, kSteel);
    }
    { Mesh& m = bld[27];                                                                 // PILLBOX (1 x 1): a squat concrete dome with firing slits and sandbags
        Y(m, 0, 0.0f, 0, 0.46f, 0.42f, 0.18f, kStoneD, false, 1.0f, 10); Y(m, 0, 0.18f, 0, 0.38f, 0.34f, 0.2f, kStone, false, 1.0f, 10); Y(m, 0, 0.38f, 0, 0.36f, 0.12f, 0.16f, kConc, false, 1.0f, 10);
        for (int k = 0; k < 5; ++k) { const float a = 1.2566f * static_cast<float>(k); B(m, FastTrig::Cos(a) * 0.36f, 0.3f, FastTrig::Sin(a) * 0.36f, 0.04f, 0.025f, 0.07f, kDark); }
        T(m, -0.05f, 0.56f, 0, 0.09f, 0.02f, 0.09f); R(m, -0.2f, 0.45f, -0.15f, -0.2f, 0.8f, -0.15f, 0.008f, kSteel); Sandbags(m, -0.46f, 0.46f, 0.46f, 0.46f, 6, kKhaki);
    }
    { Mesh& m = bld[28];                                                                 // HOWITZER BATTERY: a revetted gun pit with ready ammunition (the turning gun house is drawn by the game)
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); Y(m, 0, 0.1f, 0, 0.66f, 0.6f, 0.14f, kConc, false, 1.0f, 14); Y(m, 0, 0.24f, 0, 0.44f, 0.4f, 0.18f, kSteelD, false, 1.0f, 12);
        Sandbags(m, -0.95f, 0.92f, 0.95f, 0.92f, 12, kKhaki); Sandbags(m, -0.95f, -0.92f, 0.95f, -0.92f, 12, kKhaki); Sandbags(m, -0.92f, -0.8f, -0.92f, 0.8f, 9, kKhaki);
        for (int k = 0; k < 5; ++k) { Y(m, -0.75f + 0.13f * static_cast<float>(k), 0.1f, 0.68f, 0.045f, 0.045f, 0.26f, kYellow, false, 0.85f); Y(m, -0.75f + 0.13f * static_cast<float>(k), 0.36f, 0.68f, 0.045f, 0.004f, 0.09f, kRust); }   // shells standing ready
        B(m, -0.68f, 0.2f, -0.66f, 0.2f, 0.12f, 0.14f, kOlive); B(m, -0.64f, 0.38f, -0.66f, 0.14f, 0.06f, 0.1f, kOlive, 1.1f); T(m, 0.72f, 0.28f, -0.68f, 0.18f, 0.18f, 0.16f); G(m, 0.91f, 0.32f, -0.68f, 0.008f, 0.05f, 0.08f, kBlue);
        Lamp(m, 0.88f, 0.7f, 0.55f);
    }
    { Mesh& m = bld[29];                                                                 // SAM SITE: launcher pedestal (the missiles are drawn by the game), tracking radar, command cabin and cables
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); Y(m, 0, 0.1f, 0, 0.42f, 0.36f, 0.16f, kConc, false, 1.0f, 12); Y(m, 0, 0.26f, 0, 0.16f, 0.13f, 0.44f, kSteelD); T(m, 0, 0.72f, 0, 0.24f, 0.06f, 0.36f);
        T(m, -0.62f, 0.28f, 0.6f, 0.26f, 0.18f, 0.24f); B(m, -0.62f, 0.48f, 0.6f, 0.28f, 0.02f, 0.26f, kStoneD); WinZ(m, -0.62f, 0.3f, 0.845f, 0.14f, 0.1f, 3, 1, 0.045f, 0.045f, 1.0f, 83u);
        Y(m, 0.64f, 0.1f, 0.62f, 0.07f, 0.05f, 0.62f, kSteel); AddTaper(m, MyVector(0.64f, 0.74f, 0.62f), 0.04f, 0.24f, MyVector(0.74f, 0.98f, 0.62f), 0.02f, 0.2f, kWhiteC, 1.0f); G(m, 0.76f, 0.86f, 0.62f, 0.012f, 0.012f, 0.012f, kRed);
        R(m, -0.4f, 0.12f, 0.5f, -0.1f, 0.12f, 0.1f, 0.018f, kBlack); R(m, 0.55f, 0.12f, 0.55f, 0.15f, 0.12f, 0.1f, 0.018f, kBlack);
        for (int k = 0; k < 3; ++k) Missile(m, -0.78f, 0.14f + 0.0f * static_cast<float>(k), -0.82f + 0.14f * static_cast<float>(k), -0.28f, 0.14f, -0.82f + 0.14f * static_cast<float>(k), 0.04f, false);
        Sandbags(m, 0.4f, -0.9f, 0.95f, -0.9f, 4, kKhaki); Lamp(m, 0.9f, -0.5f, 0.5f);
    }
    { Mesh& m = bld[30];                                                                 // TESLA COIL: a ribbed insulator tower with stacked copper rings, capacitor banks and glowing conduits
        B(m, 0, 0.06f, 0, 0.98f, 0.06f, 0.98f, kStoneD); Y(m, 0, 0.12f, 0, 0.55f, 0.42f, 0.26f, kSteelD, false, 1.0f, 12); T(m, 0, 0.46f, 0, 0.3f, 0.1f, 0.3f);
        Y(m, 0, 0.56f, 0, 0.18f, 0.09f, 1.55f, kConc, false, 1.0f, 10);
        for (int k = 0; k < 7; ++k) { const float y = 0.7f + 0.2f * static_cast<float>(k), r = 0.34f - 0.028f * static_cast<float>(k); Y(m, 0, y, 0, r, r * 0.9f, 0.05f, kRust, false, 1.15f, 12); }
        Y(m, 0, 2.1f, 0, 0.1f, 0.26f, 0.08f, kSteel, false, 1.0f, 12); Y(m, 0, 2.18f, 0, 0.26f, 0.08f, 0.1f, kSteel, false, 1.0f, 12);
        for (int k = 0; k < 4; ++k) { const float sx = (k & 1) ? 0.68f : -0.68f, sz = (k & 2) ? 0.68f : -0.68f; Y(m, sx, 0.12f, sz, 0.17f, 0.17f, 0.36f, kArmour); G(m, sx, 0.52f, sz, 0.06f, 0.035f, 0.06f, kBlue); R(m, sx, 0.2f, sz, sx * 0.4f, 0.3f, sz * 0.4f, 0.025f, kBlack); R(m, sx * 0.62f, 0.12f, sz * 0.62f, 0, 1.15f, 0, 0.012f, kSteelD); }
    }
    { Mesh& m = bld[31];                                                                 // LASER TOWER: a faceted armoured tower with heat sinks and a power feed (the head is drawn by the game)
        B(m, 0, 0.06f, 0, 0.9f, 0.06f, 0.9f, kStoneD); AddTaper(m, MyVector(0, 0.12f, 0), 0.52f, 0.52f, MyVector(0, 0.9f, 0), 0.3f, 0.3f, kConc, 1.0f); T(m, 0, 0.96f, 0, 0.34f, 0.06f, 0.34f);
        AddTaper(m, MyVector(0, 1.02f, 0), 0.24f, 0.24f, MyVector(0, 1.78f, 0), 0.16f, 0.16f, kArmour, 1.0f); Y(m, 0, 1.78f, 0, 0.24f, 0.2f, 0.12f, kSteelD, false, 1.0f, 10);
        for (int k = 0; k < 5; ++k) { const float y = 1.12f + 0.13f * static_cast<float>(k); B(m, 0, y, 0, 0.3f - 0.015f * static_cast<float>(k), 0.018f, 0.1f, kSteel); }
        for (int k = 0; k < 4; ++k) { const float a = 1.5708f * static_cast<float>(k) + 0.785f; R(m, FastTrig::Cos(a) * 0.72f, 0.12f, FastTrig::Sin(a) * 0.72f, FastTrig::Cos(a) * 0.3f, 0.95f, FastTrig::Sin(a) * 0.3f, 0.04f, kSteelD); G(m, FastTrig::Cos(a) * 0.72f, 0.16f, FastTrig::Sin(a) * 0.72f, 0.05f, 0.04f, 0.05f, kGreen); }
        G(m, 0, 0.45f, 0.46f, 0.06f, 0.22f, 0.012f, kGreen); B(m, -0.7f, 0.24f, 0, 0.16f, 0.12f, 0.24f, kArmour); R(m, -0.55f, 0.24f, 0, -0.3f, 0.5f, 0, 0.03f, kBlack);
    }
    { Mesh& m = bld[32];                                                                 // SPEC OPS CENTRE: a low camouflaged command block, climbing wall, helipad corner, dishes and netting
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, MyColor(86, 92, 76, 255)); T(m, -0.25f, 0.36f, -0.3f, 0.66f, 0.26f, 0.55f, 0.85f); B(m, -0.25f, 0.65f, -0.3f, 0.7f, 0.03f, 0.59f, kOlive);
        B(m, -0.45f, 0.8f, -0.45f, 0.3f, 0.12f, 0.28f, kOlive, 0.9f); WinZ(m, -0.25f, 0.4f, 0.255f, 0.26f, 0.1f, 4, 1, 0.08f, 0.04f, 1.0f, 85u); B(m, 0.43f, 0.28f, -0.3f, 0.012f, 0.18f, 0.12f, kDark);
        B(m, 0.72f, 0.55f, -0.55f, 0.08f, 0.45f, 0.35f, kKhaki); for (int k = 0; k < 10; ++k) B(m, 0.81f, 0.22f + 0.075f * static_cast<float>(k), -0.82f + 0.07f * static_cast<float>((k * 3) % 8), 0.015f, 0.018f, 0.025f, kRust);   // climbing wall
        Y(m, 0.52f, 0.1f, 0.55f, 0.36f, 0.36f, 0.015f, kStoneD, false, 1.0f, 14); B(m, 0.52f, 0.122f, 0.55f, 0.16f, 0.006f, 0.025f, kWhiteC); B(m, 0.38f, 0.122f, 0.55f, 0.025f, 0.006f, 0.16f, kWhiteC); B(m, 0.66f, 0.122f, 0.55f, 0.025f, 0.006f, 0.16f, kWhiteC);
        Y(m, -0.7f, 0.92f, -0.5f, 0.04f, 0.2f, 0.09f, kSteel, false, 1.0f, 10); R(m, -0.2f, 0.9f, -0.6f, -0.2f, 1.5f, -0.6f, 0.01f, kSteel); G(m, -0.2f, 1.52f, -0.6f, 0.025f, 0.025f, 0.025f, kRed);
        for (int k = 0; k < 4; ++k) R(m, -0.9f + 0.22f * static_cast<float>(k), 0.68f, 0.28f, -0.82f + 0.22f * static_cast<float>(k), 0.1f, 0.72f, 0.006f, kOlive);
        Sandbags(m, -0.95f, 0.88f, -0.15f, 0.88f, 8, kKhaki); Lamp(m, 0.9f, 0.9f, 0.5f);
    }
    { Mesh& m = bld[33];                                                                 // MECH BAY: a tall open assembly hall with a half-built walker on the stand, gantry rails and parts racks
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); T(m, -0.82f, 0.86f, -0.15f, 0.14f, 0.76f, 0.75f); T(m, 0.82f, 0.86f, -0.15f, 0.14f, 0.76f, 0.75f); B(m, 0, 0.86f, -0.86f, 0.7f, 0.76f, 0.07f, kArmour);
        Roof(m, 0, 1.66f, -0.45f, 1.0f, 0.52f, 0.8f, 0.36f, 0.22f, kSteelD); for (int k = 0; k < 6; ++k) B(m, -0.82f, 0.3f + 0.24f * static_cast<float>(k), 0.62f, 0.155f, 0.018f, 0.02f, kSteelD);
        B(m, 0, 1.62f, -0.2f, 0.82f, 0.025f, 0.03f, kYellow); B(m, 0, 1.62f, 0.45f, 0.82f, 0.025f, 0.03f, kYellow);                              // gantry rails
        B(m, -0.14f, 0.34f, -0.35f, 0.07f, 0.24f, 0.09f, kSteel); B(m, 0.14f, 0.34f, -0.35f, 0.07f, 0.24f, 0.09f, kSteel); T(m, 0, 0.78f, -0.35f, 0.26f, 0.2f, 0.18f); G(m, 0, 0.86f, -0.165f, 0.1f, 0.03f, 0.01f, kAmber);   // the walker on the stand
        X(m, -0.5f, -0.26f, 0.8f, -0.35f, 0.07f, kSteelD); R(m, 0.3f, 0.9f, -0.35f, 0.55f, 0.7f, -0.2f, 0.03f, kSteelD);
        for (int k = 0; k < 4; ++k) { B(m, 0.55f, 0.16f, 0.45f + 0.13f * static_cast<float>(k), 0.18f, 0.05f, 0.045f, (k & 1) ? kRust : kSteel); }
        for (int k = 0; k < 9; ++k) B(m, -0.8f + 0.2f * static_cast<float>(k), 0.108f, 0.93f, 0.07f, 0.008f, 0.03f, (k & 1) ? kYellow : kDark);
        WinX(m, 0.965f, 0.9f, -0.15f, 0.3f, 0.3f, 4, 3, 0.07f, 0.07f, 1.0f, 87u); Lamp(m, -0.9f, 0.9f, 0.7f); Lamp(m, 0.9f, 0.9f, 0.7f);
    }
    { Mesh& m = bld[34];                                                                 // STRATEGIC AIRBASE (3 x 3): a runway with markings, two hardened shelters, parked jet, control tower (radar bar drawn by the game), fuel and lights
        B(m, 0, 0.04f, 0, 1.5f, 0.04f, 1.5f, MyColor(54, 58, 66, 255)); B(m, 0, 0.085f, 0.62f, 1.45f, 0.006f, 0.42f, MyColor(34, 36, 44, 255));
        for (int k = 0; k < 9; ++k) B(m, -1.28f + 0.32f * static_cast<float>(k), 0.095f, 0.62f, 0.1f, 0.005f, 0.025f, kWhiteC);
        for (int k = 0; k < 5; ++k) { B(m, -1.36f, 0.095f, 0.34f + 0.14f * static_cast<float>(k), 0.07f, 0.005f, 0.03f, kWhiteC); B(m, 1.36f, 0.095f, 0.34f + 0.14f * static_cast<float>(k), 0.07f, 0.005f, 0.03f, kWhiteC); }
        for (int k = 0; k < 12; ++k) { const float x = -1.4f + 0.255f * static_cast<float>(k); G(m, x, 0.1f, 1.1f, 0.018f, 0.02f, 0.018f, kLamp); G(m, x, 0.1f, 0.14f, 0.018f, 0.02f, 0.018f, kBlue); }
        for (int s = 0; s < 2; ++s)
        {
            const float cx = s ? 0.05f : -0.92f;
            AddTaper(m, MyVector(cx, 0.08f, -0.85f), 0.44f, 0.5f, MyVector(cx, 0.34f, -0.85f), 0.4f, 0.48f, kConc, 1.0f); AddTaper(m, MyVector(cx, 0.34f, -0.85f), 0.4f, 0.48f, MyVector(cx, 0.52f, -0.85f), 0.2f, 0.44f, kWhite, 0.85f); for (size_t i = m.faces.size() - 6; i < m.faces.size(); ++i) m.faces[i].fixedColor = false;
            B(m, cx, 0.22f, -0.34f, 0.32f, 0.14f, 0.015f, kDark); G(m, cx, 0.41f, -0.365f, 0.1f, 0.018f, 0.008f, kAmber);
        }
        AddTaper(m, MyVector(-0.45f, 0.2f, -0.1f), 0.34f, 0.045f, MyVector(-0.45f, 0.28f, -0.1f), 0.26f, 0.03f, kSteel, 1.0f); B(m, -0.55f, 0.22f, -0.1f, 0.1f, 0.012f, 0.3f, kSteelD); T(m, -0.74f, 0.34f, -0.1f, 0.06f, 0.09f, 0.012f); G(m, -0.28f, 0.29f, -0.1f, 0.06f, 0.015f, 0.02f, kBlue);   // parked jet
        Y(m, 1.05f, 0.08f, -1.05f, 0.18f, 0.13f, 1.3f, kConc, false, 1.0f, 10); Y(m, 1.05f, 1.38f, -1.05f, 0.2f, 0.34f, 0.12f, kSteelD, false, 1.0f, 10); Y(m, 1.05f, 1.5f, -1.05f, 0.34f, 0.34f, 0.18f, kGlass, false, 1.2f, 10); Y(m, 1.05f, 1.68f, -1.05f, 0.38f, 0.1f, 0.14f, kWhite, true, 1.0f, 10); R(m, 1.05f, 1.8f, -1.05f, 1.05f, 1.92f, -1.05f, 0.02f, kSteel);
        for (int k = 0; k < 3; ++k) { Y(m, 0.72f + 0.28f * static_cast<float>(k), 0.08f, -0.3f, 0.11f, 0.11f, 0.26f, kWhiteC); Y(m, 0.72f + 0.28f * static_cast<float>(k), 0.34f, -0.3f, 0.11f, 0.02f, 0.06f, kRed); }
    }
    { Mesh& m = bld[35];                                                                 // TRADE POST: a market hall with striped awnings, crates, barrels, a loading crane and a gold sign
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kConc); T(m, -0.2f, 0.4f, -0.35f, 0.66f, 0.3f, 0.45f); Roof(m, -0.2f, 0.7f, -0.35f, 0.74f, 0.52f, 0.56f, 0.04f, 0.34f, kRust);
        for (int k = 0; k < 8; ++k) { const float x = -0.8f + 0.17f * static_cast<float>(k); AddTaper(m, MyVector(x, 0.5f, 0.18f), 0.085f, 0.1f, MyVector(x, 0.56f, 0.1f), 0.085f, 0.02f, (k & 1) ? kRed : kWhiteC, 1.0f); }
        B(m, -0.2f, 0.24f, 0.11f, 0.5f, 0.14f, 0.015f, kDark); WinZ(m, -0.2f, 0.62f, 0.115f, 0.24f, 0.1f, 4, 1, 0.07f, 0.04f, 1.0f, 89u);
        G(m, -0.2f, 1.1f, -0.35f, 0.1f, 0.1f, 0.02f, kYellow); R(m, -0.2f, 0.98f, -0.35f, -0.2f, 1.02f, -0.35f, 0.012f, kSteel);
        for (int k = 0; k < 6; ++k) B(m, -0.75f + 0.22f * static_cast<float>(k % 3), 0.18f + 0.15f * static_cast<float>(k / 3), 0.6f + 0.04f * static_cast<float>(k / 3), 0.09f, 0.075f, 0.09f, kRust, 0.9f + 0.1f * static_cast<float>(k & 1));
        for (int k = 0; k < 4; ++k) Y(m, 0.1f + 0.17f * static_cast<float>(k), 0.1f, 0.78f, 0.065f, 0.065f, 0.2f, (k & 1) ? kOlive : kRust);
        R(m, 0.75f, 0.1f, -0.2f, 0.75f, 1.2f, -0.2f, 0.035f, kYellow); R(m, 0.75f, 1.2f, -0.2f, 0.5f, 1.1f, 0.55f, 0.025f, kYellow); R(m, 0.5f, 1.1f, 0.55f, 0.5f, 0.6f, 0.55f, 0.006f, kSteel); B(m, 0.5f, 0.52f, 0.55f, 0.1f, 0.08f, 0.1f, kKhaki);
        Lamp(m, 0.9f, 0.9f, 0.5f); Lamp(m, -0.92f, 0.9f, 0.5f);
    }
    { Mesh& m = bld[36];                                                                 // FOUNDRY: a furnace hall with a glowing mouth, tall stack, ladle crane, ore bins and ingots
        B(m, 0, 0.05f, 0, 1.0f, 0.05f, 1.0f, kStoneD); T(m, -0.3f, 0.5f, -0.25f, 0.6f, 0.4f, 0.62f); Roof(m, -0.3f, 0.9f, -0.25f, 0.66f, 0.68f, 0.14f, 0.6f, 0.26f, kRust);
        G(m, -0.3f, 0.34f, 0.375f, 0.24f, 0.18f, 0.012f, kAmber); for (int k = 0; k < 4; ++k) B(m, -0.46f + 0.11f * static_cast<float>(k), 0.34f, 0.395f, 0.01f, 0.19f, 0.008f, kBlack); B(m, -0.3f, 0.56f, 0.4f, 0.3f, 0.035f, 0.04f, kSteelD);
        Y(m, 0.55f, 0.1f, -0.5f, 0.24f, 0.19f, 0.8f, kRust, false, 1.0f, 10); Y(m, 0.55f, 0.9f, -0.5f, 0.17f, 0.13f, 0.78f, kStoneD, false, 1.0f, 10); Y(m, 0.55f, 1.66f, -0.5f, 0.16f, 0.16f, 0.06f, kSteelD, false, 1.0f, 10);
        for (int k = 0; k < 3; ++k) Y(m, 0.55f, 0.35f + 0.42f * static_cast<float>(k), -0.5f, 0.245f - 0.035f * static_cast<float>(k), 0.245f - 0.035f * static_cast<float>(k), 0.04f, kSteelD, false, 1.0f, 10);
        G(m, -0.1f, 0.106f, 0.62f, 0.08f, 0.008f, 0.24f, kAmber); Y(m, -0.1f, 0.1f, 0.86f, 0.12f, 0.16f, 0.18f, kSteelD); G(m, -0.1f, 0.285f, 0.86f, 0.1f, 0.008f, 0.1f, kAmber);   // pouring channel and ladle
        for (int k = 0; k < 5; ++k) B(m, 0.42f + 0.12f * static_cast<float>(k % 3), 0.14f + 0.07f * static_cast<float>(k / 3), 0.7f, 0.05f, 0.03f, 0.12f, (k & 1) ? kRust : kYellow);
        B(m, -0.76f, 0.22f, 0.66f, 0.18f, 0.12f, 0.2f, kSteelD); Y(m, -0.76f, 0.34f, 0.66f, 0.14f, 0.02f, 0.14f, kStone); R(m, -0.62f, 0.3f, 0.55f, -0.4f, 0.62f, 0.2f, 0.03f, kSteelD);
        WinX(m, -0.905f, 0.55f, -0.25f, 0.3f, 0.2f, 3, 2, 0.08f, 0.07f, -1.0f, 91u);
    }
    { Mesh& m = bld[37];                                                                 // FUSION REACTOR: a torus of field coils round an open core (the plasma is drawn by the game), coolant towers and busbars
        B(m, 0, 0.06f, 0, 1.0f, 0.06f, 1.0f, kStoneD); Y(m, 0, 0.12f, 0, 0.7f, 0.62f, 0.4f, kConc, false, 1.0f, 16); Y(m, 0, 0.52f, 0, 0.5f, 0.44f, 0.5f, kWhite, true, 1.0f, 16); Y(m, 0, 1.02f, 0, 0.36f, 0.4f, 0.14f, kSteelD, false, 1.0f, 16);
        for (int k = 0; k < 10; ++k) { const float a = 0.6283f * static_cast<float>(k), cx = FastTrig::Cos(a), sz = FastTrig::Sin(a); R(m, cx * 0.44f, 1.1f, sz * 0.44f, cx * 0.62f, 1.55f, sz * 0.62f, 0.035f, kSteel); R(m, cx * 0.62f, 1.55f, sz * 0.62f, cx * 0.4f, 1.98f, sz * 0.4f, 0.035f, kSteel); G(m, cx * 0.63f, 1.55f, sz * 0.63f, 0.045f, 0.045f, 0.045f, kBlue); }
        for (int s = 0; s < 2; ++s) { const float x = s ? 0.72f : -0.72f; Y(m, x, 0.12f, -0.72f, 0.24f, 0.15f, 0.42f, kConc, false, 1.0f, 12); Y(m, x, 0.54f, -0.72f, 0.15f, 0.2f, 0.32f, kConc, false, 1.1f, 12); R(m, x, 0.3f, -0.55f, x * 0.5f, 0.45f, -0.3f, 0.035f, kRust); }
        for (int k = 0; k < 3; ++k) { const float x = -0.5f + 0.5f * static_cast<float>(k); B(m, x, 0.26f, 0.82f, 0.13f, 0.14f, 0.1f, kArmour); G(m, x, 0.42f, 0.82f, 0.08f, 0.02f, 0.05f, kBlue); R(m, x, 0.4f, 0.78f, x * 0.4f, 0.55f, 0.46f, 0.016f, kBlack); }
        Lamp(m, 0.92f, 0.92f, 0.5f);
    }
    // ---- infantry ----
    { Mesh& m = unit[31]; Human(m, true, kOlive, kOlive, 1.05f);                          // ROCKET TROOPER: a shoulder launcher with sight, warhead and spare rounds
        X(m, -0.28f, 0.42f, 0.8f, -0.2f, 0.05f, kOlive); X(m, 0.42f, 0.52f, 0.8f, -0.2f, 0.035f, kRed); X(m, -0.34f, -0.28f, 0.8f, -0.2f, 0.065f, kBlack); B(m, 0.08f, 0.89f, -0.2f, 0.05f, 0.03f, 0.025f, kSteelD); R(m, 0.1f, 0.62f, -0.16f, 0.1f, 0.76f, -0.2f, 0.015f, kBlack);
        for (int k = 0; k < 2; ++k) { Missile(m, -0.18f, 0.4f, 0.06f - 0.12f * static_cast<float>(k), -0.18f, 0.74f, 0.06f - 0.12f * static_cast<float>(k), 0.022f, false); } G(m, 0.09f, 0.88f, 0, 0.01f, 0.025f, 0.055f, kAmber); }
    { Mesh& m = unit[32]; Human(m, true, kKhaki, kOlive, 1.0f);                           // MORTAR TEAM: a gunner beside a mortar tube on bipod and baseplate, with bombs
        Y(m, 0.38f, 0.0f, 0.22f, 0.13f, 0.12f, 0.035f, kSteelD, false, 1.0f, 10); R(m, 0.34f, 0.04f, 0.22f, 0.56f, 0.55f, 0.22f, 0.04f, kBlack); R(m, 0.5f, 0.42f, 0.22f, 0.66f, 0.0f, 0.08f, 0.012f, kSteel); R(m, 0.5f, 0.42f, 0.22f, 0.66f, 0.0f, 0.36f, 0.012f, kSteel);
        B(m, 0.2f, 0.08f, -0.26f, 0.12f, 0.07f, 0.09f, kOlive); for (int k = 0; k < 3; ++k) Y(m, 0.12f + 0.08f * static_cast<float>(k), 0.15f, -0.26f, 0.025f, 0.01f, 0.1f, kYellow); B(m, -0.15f, 0.6f, 0, 0.07f, 0.14f, 0.13f, kOlive, 0.8f); }
    { Mesh& m = unit[33]; Human(m, true, kSteelD, kSteelD, 1.55f);                        // JUGGERNAUT: a heavily plated giant with shoulder plates, a rotary cannon and ammunition drum
        T(m, 0.02f, 0.76f, 0.34f, 0.12f, 0.07f, 0.1f); T(m, 0.02f, 0.76f, -0.34f, 0.12f, 0.07f, 0.1f); B(m, 0.13f, 0.6f, 0, 0.03f, 0.14f, 0.18f, kSteel); G(m, 0.17f, 0.66f, 0, 0.008f, 0.025f, 0.08f, kAmber);
        for (int k = 0; k < 6; ++k) { const float a = 1.0472f * static_cast<float>(k); X(m, 0.18f, 0.72f, 0.5f + 0.045f * FastTrig::Cos(a), 0.32f + 0.045f * FastTrig::Sin(a), 0.016f, kBlack); }
        X(m, 0.04f, 0.22f, 0.5f, 0.32f, 0.085f, kSteelD); Y(m, -0.24f, 0.4f, 0, 0.14f, 0.14f, 0.34f, kOlive); G(m, 0.12f, 0.9f, 0, 0.012f, 0.02f, 0.09f, kRed); B(m, 0.06f, 0.18f, 0.12f, 0.04f, 0.09f, 0.08f, kSteel); B(m, 0.06f, 0.18f, -0.12f, 0.04f, 0.09f, 0.08f, kSteel); }
    { Mesh& m = unit[34]; Human(m, false, MyColor(44, 48, 58, 255), MyColor(30, 32, 40, 255), 0.95f);   // GHOST OPERATIVE: a dark stealth suit with a long rail rifle, goggles, cloak and a team shoulder flash
        T(m, 0.0f, 0.7f, 0.21f, 0.05f, 0.04f, 0.045f); AddTaper(m, MyVector(-0.12f, 0.18f, 0), 0.03f, 0.24f, MyVector(-0.09f, 0.76f, 0), 0.03f, 0.15f, MyColor(30, 34, 44, 255), 1.0f);
        X(m, -0.12f, 0.74f, 0.62f, 0.2f, 0.018f, kBlack); B(m, 0.12f, 0.58f, 0.2f, 0.09f, 0.045f, 0.025f, kSteelD); X(m, 0.18f, 0.42f, 0.69f, 0.2f, 0.025f, kSteelD); G(m, 0.75f, 0.62f, 0.2f, 0.012f, 0.022f, 0.022f, kBlue);
        G(m, 0.085f, 0.88f, 0.035f, 0.008f, 0.018f, 0.018f, kGreen); G(m, 0.085f, 0.88f, -0.035f, 0.008f, 0.018f, 0.018f, kGreen); }
    // ---- walkers (the legs are animated by the game; the body rides from about y = 0.72) ----
    { Mesh& m = unit[35];                                                                // STRIDER: a nimble scout walker - cockpit pod, twin light guns, sensor mast
        T(m, 0, 0.86f, 0, 0.24f, 0.14f, 0.22f); AddTaper(m, MyVector(0.24f, 0.86f, 0), 0.02f, 0.18f, MyVector(0.4f, 0.84f, 0), 0.02f, 0.1f, kGlass, 1.2f); B(m, 0, 0.7f, 0, 0.14f, 0.04f, 0.28f, kSteelD);
        for (int s = -1; s <= 1; s += 2) { const float z = 0.3f * static_cast<float>(s); B(m, 0.02f, 0.86f, z, 0.1f, 0.07f, 0.06f, kArmour); X(m, 0.1f, 0.52f, 0.86f, z, 0.022f, kBlack); }
        R(m, -0.16f, 1.0f, 0.1f, -0.2f, 1.34f, 0.1f, 0.008f, kSteel); G(m, -0.2f, 1.36f, 0.1f, 0.025f, 0.025f, 0.025f, kRed); G(m, 0.25f, 0.95f, 0, 0.012f, 0.018f, 0.1f, kBlue); }
    { Mesh& m = unit[36];                                                                // ASSAULT WALKER: an armoured torso with a rotary cannon arm, a missile pod and exhaust stacks
        B(m, 0, 0.72f, 0, 0.2f, 0.07f, 0.3f, kSteelD); T(m, 0, 0.96f, 0, 0.32f, 0.2f, 0.26f); AddTaper(m, MyVector(0.28f, 0.98f, 0), 0.08f, 0.22f, MyVector(0.44f, 0.94f, 0), 0.03f, 0.14f, kArmour, 1.0f); G(m, 0.45f, 0.98f, 0, 0.012f, 0.035f, 0.11f, kAmber); T(m, -0.04f, 1.21f, 0, 0.2f, 0.06f, 0.18f, 0.85f);
        B(m, 0.04f, 0.96f, 0.4f, 0.17f, 0.12f, 0.11f, kArmour); for (int k = 0; k < 6; ++k) { const float a = 1.0472f * static_cast<float>(k); X(m, 0.2f, 0.86f, 0.96f + 0.045f * FastTrig::Cos(a), 0.4f + 0.045f * FastTrig::Sin(a), 0.015f, kBlack); }
        B(m, 0.02f, 1.0f, -0.42f, 0.18f, 0.15f, 0.13f, kArmour); for (int r = 0; r < 2; ++r) for (int c = 0; c < 3; ++c) G(m, 0.205f, 0.94f + 0.12f * static_cast<float>(r), -0.5f + 0.08f * static_cast<float>(c), 0.01f, 0.028f, 0.025f, kRed);
        Y(m, -0.3f, 1.05f, 0.14f, 0.05f, 0.045f, 0.32f, kBlack); Y(m, -0.3f, 1.05f, -0.14f, 0.05f, 0.045f, 0.32f, kBlack); R(m, -0.1f, 1.27f, 0.1f, -0.16f, 1.55f, 0.1f, 0.008f, kSteel); }
    { Mesh& m = unit[37];                                                                // TITAN: the colossus - layered armour, twin siege cannons, shoulder missile racks, reactor core
        B(m, 0, 0.72f, 0, 0.28f, 0.09f, 0.38f, kSteelD); T(m, -0.02f, 1.02f, 0, 0.4f, 0.24f, 0.34f); AddTaper(m, MyVector(0.32f, 1.06f, 0), 0.12f, 0.3f, MyVector(0.52f, 0.98f, 0), 0.04f, 0.18f, kArmour, 1.0f); G(m, 0.53f, 1.0f, 0, 0.012f, 0.07f, 0.07f, kBlue);
        T(m, -0.06f, 1.34f, 0, 0.26f, 0.09f, 0.22f, 0.85f); B(m, 0.14f, 1.46f, 0, 0.12f, 0.07f, 0.12f, kArmour); G(m, 0.265f, 1.47f, 0, 0.008f, 0.022f, 0.09f, kRed);
        for (int s = -1; s <= 1; s += 2) { const float z = static_cast<float>(s);
            B(m, 0.04f, 1.04f, 0.52f * z, 0.2f, 0.14f, 0.14f, kArmour); X(m, 0.22f, 1.08f, 1.04f, 0.52f * z, 0.06f, kBlack); X(m, 0.98f, 1.14f, 1.04f, 0.52f * z, 0.08f, kSteelD); G(m, 1.145f, 1.04f, 0.52f * z, 0.008f, 0.035f, 0.035f, kAmber);
            T(m, -0.14f, 1.4f, 0.4f * z, 0.2f, 0.12f, 0.13f); for (int c = 0; c < 3; ++c) { G(m, 0.065f, 1.35f, 0.4f * z + 0.07f * static_cast<float>(c - 1), 0.008f, 0.025f, 0.022f, kRed); G(m, 0.065f, 1.45f, 0.4f * z + 0.07f * static_cast<float>(c - 1), 0.008f, 0.025f, 0.022f, kRed); }
            Y(m, -0.4f, 1.12f, 0.18f * z, 0.065f, 0.055f, 0.42f, kBlack); }
        R(m, -0.2f, 1.45f, 0, -0.26f, 1.82f, 0, 0.01f, kSteel); G(m, -0.26f, 1.84f, 0, 0.03f, 0.03f, 0.03f, kRed); }
    // ---- armour: shared running gear (tracks, wheels, team hull with sloped nose, fenders and lamps) ----
    auto chassis = [&](Mesh& m, float len, float half)
    {
        B(m, 0, 0.1f, half, len, 0.1f, 0.1f, kBlack); B(m, 0, 0.1f, -half, len, 0.1f, 0.1f, kBlack);
        for (int k = 0; k < 6; ++k) { const float x = -len * 0.82f + len * 0.328f * static_cast<float>(k); B(m, x, 0.1f, half + 0.105f, 0.06f, 0.06f, 0.008f, kSteelD); B(m, x, 0.1f, -half - 0.105f, 0.06f, 0.06f, 0.008f, kSteelD); }
        B(m, 0, 0.215f, half, len * 1.03f, 0.015f, 0.12f, kArmour); B(m, 0, 0.215f, -half, len * 1.03f, 0.015f, 0.12f, kArmour);
        T(m, -0.04f, 0.3f, 0, len * 0.88f, 0.09f, half - 0.04f); AddTaper(m, MyVector(len * 0.82f, 0.3f, 0), 0.04f, half - 0.04f, MyVector(len * 1.05f, 0.25f, 0), 0.02f, half - 0.1f, kArmour, 1.0f);
        G(m, len * 1.06f, 0.27f, half - 0.16f, 0.012f, 0.025f, 0.04f, kLamp); G(m, len * 1.06f, 0.27f, -half + 0.16f, 0.012f, 0.025f, 0.04f, kLamp);
        for (int k = 0; k < 4; ++k) B(m, -len * 0.75f, 0.4f, -0.15f + 0.1f * static_cast<float>(k), 0.09f, 0.012f, 0.022f, kBlack);
    };
    { Mesh& m = unit[38]; chassis(m, 0.58f, 0.38f);                                       // TESLA TANK: an insulated turret carrying a ringed coil and emitter horns
        B(m, -0.1f, 0.48f, 0, 0.26f, 0.09f, 0.24f, kArmour); Y(m, -0.1f, 0.57f, 0, 0.14f, 0.07f, 0.42f, kConc, false, 1.0f, 10);
        for (int k = 0; k < 4; ++k) Y(m, -0.1f, 0.63f + 0.09f * static_cast<float>(k), 0, 0.2f - 0.025f * static_cast<float>(k), 0.18f - 0.025f * static_cast<float>(k), 0.03f, kRust, false, 1.15f, 10);
        for (int s = -1; s <= 1; s += 2) { const float z = 0.2f * static_cast<float>(s); R(m, 0.1f, 0.52f, z, 0.5f, 0.66f, z, 0.022f, kSteel); G(m, 0.52f, 0.67f, z, 0.035f, 0.035f, 0.035f, kBlue); } G(m, -0.37f, 0.5f, 0, 0.012f, 0.05f, 0.16f, kBlue); }
    { Mesh& m = unit[39]; chassis(m, 0.58f, 0.38f);                                       // FLAME TANK: a squat turret with twin projectors and armoured fuel drums at the back
        T(m, 0.0f, 0.5f, 0, 0.24f, 0.1f, 0.24f, 0.85f); B(m, 0.0f, 0.62f, 0, 0.14f, 0.025f, 0.14f, kSteelD);
        for (int s = -1; s <= 1; s += 2) { const float z = 0.13f * static_cast<float>(s); X(m, 0.2f, 0.66f, 0.52f, z, 0.045f, kSteelD); X(m, 0.66f, 0.74f, 0.52f, z, 0.062f, kBlack); G(m, 0.75f, 0.52f, z, 0.008f, 0.025f, 0.025f, kAmber); X(m, -0.62f, -0.26f, 0.52f, z * 1.8f, 0.11f, kRust); X(m, -0.5f, -0.46f, 0.52f, z * 1.8f, 0.118f, kYellow); R(m, -0.26f, 0.52f, z * 1.8f, -0.1f, 0.56f, z, 0.018f, kBlack); } }
    { Mesh& m = unit[40]; chassis(m, 0.58f, 0.36f);                                       // LASER TANK: a sleek faceted turret with a long focusing barrel and capacitor fins
        AddTaper(m, MyVector(-0.06f, 0.39f, 0), 0.3f, 0.26f, MyVector(-0.06f, 0.64f, 0), 0.18f, 0.15f, kArmour, 1.1f); X(m, 0.14f, 0.7f, 0.55f, 0, 0.04f, kSteel); for (int k = 0; k < 4; ++k) X(m, 0.26f + 0.12f * static_cast<float>(k), 0.29f + 0.12f * static_cast<float>(k), 0.55f, 0, 0.075f, kSteelD); G(m, 0.76f, 0.55f, 0, 0.05f, 0.045f, 0.045f, kGreen);
        for (int s = -1; s <= 1; s += 2) for (int k = 0; k < 3; ++k) B(m, -0.34f + 0.09f * static_cast<float>(k), 0.62f, 0.19f * static_cast<float>(s), 0.018f, 0.09f, 0.045f, kSteel); G(m, -0.4f, 0.46f, 0, 0.012f, 0.03f, 0.14f, kGreen); }
    { Mesh& m = unit[41]; chassis(m, 0.66f, 0.4f);                                        // HEAVY HOWITZER: a self-propelled gun with an enormous elevated barrel, muzzle brake, recoil spades and shell rack
        T(m, -0.28f, 0.54f, 0, 0.28f, 0.15f, 0.32f); B(m, -0.28f, 0.72f, 0, 0.2f, 0.025f, 0.24f, kSteelD); R(m, -0.1f, 0.58f, 0, 0.9f, 0.98f, 0, 0.06f, kSteelD); R(m, 0.9f, 0.98f, 0, 1.08f, 1.05f, 0, 0.082f, kBlack); R(m, -0.02f, 0.5f, 0.12f, 0.42f, 0.72f, 0.05f, 0.025f, kSteel); R(m, -0.02f, 0.5f, -0.12f, 0.42f, 0.72f, -0.05f, 0.025f, kSteel);
        for (int s = -1; s <= 1; s += 2) { const float z = 0.28f * static_cast<float>(s); R(m, -0.6f, 0.3f, z, -0.88f, 0.02f, z, 0.04f, kSteelD); B(m, -0.9f, 0.04f, z, 0.035f, 0.045f, 0.12f, kBlack); }
        for (int k = 0; k < 4; ++k) Y(m, -0.48f + 0.1f * static_cast<float>(k), 0.74f, -0.2f, 0.028f, 0.01f, 0.18f, kYellow); }
    // ---- aircraft (modelled round y = 0; the game lifts them) ----
    { Mesh& m = unit[42];                                                                // STEALTH BOMBER: a broad faceted flying wing with a serrated trailing edge and buried engines
        AddTaper(m, MyVector(0.05f, -0.03f, 0), 0.42f, 0.16f, MyVector(0.0f, 0.09f, 0), 0.2f, 0.07f, kArmour, 0.7f);
        for (int s = -1; s <= 1; s += 2) { const float z = static_cast<float>(s);
            for (int k = 0; k < 6; ++k) { const float f = static_cast<float>(k); B(m, 0.22f - 0.11f * f, 0.0f, z * (0.2f + 0.13f * f), 0.24f - 0.022f * f, 0.028f - 0.0035f * f, 0.07f, MyColor(52, 56, 66, 255), 1.0f - 0.03f * f); }
            T(m, -0.38f, 0.012f, z * 0.86f, 0.05f, 0.012f, 0.1f); B(m, -0.12f, 0.06f, z * 0.2f, 0.16f, 0.03f, 0.065f, kDark); G(m, -0.29f, 0.05f, z * 0.2f, 0.012f, 0.018f, 0.045f, kBlue); G(m, -0.42f, 0.0f, z * 0.96f, 0.018f, 0.014f, 0.018f, z > 0 ? kGreen : kRed); }
        AddTaper(m, MyVector(0.28f, 0.07f, 0), 0.14f, 0.065f, MyVector(0.24f, 0.13f, 0), 0.06f, 0.03f, kGlass, 1.1f); B(m, 0.5f, 0.0f, 0, 0.08f, 0.018f, 0.05f, MyColor(52, 56, 66, 255)); }
    { Mesh& m = unit[43];                                                                // STRIKE JET: pointed nose, bubble canopy, swept wings with missiles, twin tails and nozzles
        AddTaper(m, MyVector(-0.45f, 0, 0), 0.04f, 0.14f, MyVector(0.2f, 0.01f, 0), 0.1f, 0.1f, kSteel, 1.0f); AddTaper(m, MyVector(0.1f, 0.0f, 0), 0.22f, 0.095f, MyVector(0.62f, -0.01f, 0), 0.04f, 0.02f, kSteel, 0.95f); B(m, 0.68f, -0.01f, 0, 0.08f, 0.012f, 0.012f, kBlack);
        AddTaper(m, MyVector(0.2f, 0.07f, 0), 0.17f, 0.055f, MyVector(0.16f, 0.14f, 0), 0.08f, 0.025f, kGlass, 1.2f);
        for (int s = -1; s <= 1; s += 2) { const float z = static_cast<float>(s);
            for (int k = 0; k < 4; ++k) { const float f = static_cast<float>(k); T(m, -0.08f - 0.09f * f, 0.0f, z * (0.18f + 0.11f * f), 0.17f - 0.028f * f, 0.014f, 0.058f); }
            Missile(m, -0.34f, -0.06f, z * 0.42f, 0.0f, -0.06f, z * 0.42f, 0.022f, false); Missile(m, -0.46f, -0.04f, z * 0.58f, -0.18f, -0.04f, z * 0.58f, 0.018f, false);
            T(m, -0.45f, 0.16f, z * 0.12f, 0.09f, 0.1f, 0.012f); T(m, -0.5f, 0.0f, z * 0.24f, 0.09f, 0.012f, 0.09f, 0.85f); X(m, -0.58f, -0.42f, 0.0f, z * 0.07f, 0.055f, kBlack); G(m, -0.59f, 0.0f, z * 0.07f, 0.01f, 0.032f, 0.032f, kAmber); } }
    { Mesh& m = unit[44];                                                                // TANK BUSTER: a rugged straight-winged attack aircraft with a nose rotary cannon, engine pods high at the back and a bomb load
        T(m, -0.08f, 0, 0, 0.46f, 0.09f, 0.1f); AddTaper(m, MyVector(0.38f, 0, 0), 0.04f, 0.1f, MyVector(0.56f, -0.02f, 0), 0.02f, 0.06f, kArmour, 1.0f); AddTaper(m, MyVector(0.24f, 0.09f, 0), 0.13f, 0.06f, MyVector(0.22f, 0.17f, 0), 0.07f, 0.035f, kGlass, 1.2f);
        for (int k = 0; k < 4; ++k) { const float a = 1.5708f * static_cast<float>(k); X(m, 0.5f, 0.74f, -0.05f + 0.022f * FastTrig::Cos(a), 0.022f * FastTrig::Sin(a), 0.008f, kBlack); }
        T(m, -0.04f, -0.02f, 0, 0.15f, 0.018f, 0.82f);
        for (int s = -1; s <= 1; s += 2) { const float z = static_cast<float>(s);
            X(m, -0.4f, -0.08f, 0.12f, z * 0.2f, 0.08f, kArmour); X(m, -0.1f, -0.06f, 0.12f, z * 0.2f, 0.066f, kBlack); G(m, -0.41f, 0.12f, z * 0.2f, 0.01f, 0.036f, 0.036f, kAmber); R(m, -0.24f, 0.06f, z * 0.09f, -0.24f, 0.12f, z * 0.18f, 0.025f, kSteelD);
            for (int k = 0; k < 3; ++k) { const float zz = z * (0.34f + 0.15f * static_cast<float>(k)); Missile(m, -0.16f, -0.09f, zz, 0.1f, -0.09f, zz, 0.028f, false); }
            G(m, -0.04f, -0.02f, z * 0.84f, 0.025f, 0.018f, 0.018f, z > 0 ? kGreen : kRed); T(m, -0.52f, 0.18f, z * 0.24f, 0.08f, 0.14f, 0.012f); }
        T(m, -0.52f, 0.04f, 0, 0.09f, 0.012f, 0.26f, 0.9f); }
    if (rounded)                                                                          // site dressing for the close-up models: a rounded kerb, domed bollards, paving studs and service boxes
        for (int i = 0; i < nB; ++i)
        {
            Mesh& m = bld[i];
            if (m.verts.size() > kRoundVertLimit - 700) continue;
            float half = 0.0f; for (const MyVector& v : m.verts) half = (std::max)(half, (std::max)(std::fabs(v.x), std::fabs(v.z)));
            half = (half > 1.25f) ? 1.47f : ((half > 0.75f) ? 0.98f : 0.49f);                // the footprint: 3 x 3, 2 x 2 or 1 x 1
            if (half < 0.6f) continue;
            R(m, -half + 0.08f, 0.035f, -half, half - 0.08f, 0.035f, -half, 0.028f, kConc); R(m, -half + 0.08f, 0.035f, half, half - 0.08f, 0.035f, half, 0.028f, kConc);
            R(m, -half, 0.035f, -half + 0.08f, -half, 0.035f, half - 0.08f, 0.028f, kConc); R(m, half, 0.035f, -half + 0.08f, half, 0.035f, half - 0.08f, 0.028f, kConc);
            for (int k = 0; k < 4; ++k)
            {
                const float x = (k & 1) ? half - 0.04f : -half + 0.04f, z = (k & 2) ? half - 0.04f : -half + 0.04f;
                Y(m, x, 0.0f, z, 0.075f, 0.065f, 0.12f, kStone, false, 1.0f, 6); Y(m, x, 0.12f, z, 0.058f, 0.012f, 0.05f, kWhite, true, 1.0f, 6);
            }
            for (int k = 0; k < 6; ++k) { const float t = -0.62f + 0.248f * static_cast<float>(k); B(m, t * half, 0.045f, half - 0.09f, 0.045f, 0.008f, 0.03f, kStone, (k & 1) ? 1.15f : 0.85f); }
            Y(m, half - 0.2f, 0.06f, 0.0f, 0.07f, 0.07f, 0.12f, kSteel, false, 1.0f, 8); R(m, half - 0.2f, 0.17f, 0.0f, half - 0.42f, 0.17f, 0.0f, 0.016f, kSteelD);
            B(m, -half + 0.16f, 0.11f, 0.12f, 0.06f, 0.07f, 0.045f, kSteel); G(m, -half + 0.16f, 0.14f, 0.172f, 0.025f, 0.012f, 0.006f, kGreen);
        }
    s_round = false;
    for (int i = 0; i < nB; ++i) FinalizeMesh(bld[i]);
    for (int i = 0; i < nU; ++i) FinalizeMesh(unit[i]);
}

// The NUCLEAR WARHEAD: a staged missile lying along +X (the game stands it up in the silo and steers it in flight).  Also used, scaled down, for the SAM SITE's rounds.
void BuildDominionNuke(Mesh& m)
{
    using namespace DomMesh;
    m = Mesh();
    X(m, -0.62f, 0.34f, 0.0f, 0.0f, 0.15f, kWhiteC, false, 1.0f, 12);                                                    // the main stage
    X(m, 0.34f, 0.42f, 0.0f, 0.0f, 0.155f, kDark, false, 1.0f, 12);                                                      // interstage ring
    X(m, 0.42f, 0.6f, 0.0f, 0.0f, 0.135f, kWhiteC, false, 1.0f, 12);                                                     // upper stage
    X(m, 0.6f, 0.7f, 0.0f, 0.0f, 0.115f, kYellow, false, 1.0f, 12);                                                      // hazard collar
    X(m, 0.7f, 0.8f, 0.0f, 0.0f, 0.092f, kRed, false, 1.0f, 12); X(m, 0.8f, 0.88f, 0.0f, 0.0f, 0.062f, kRed, false, 0.9f, 12); X(m, 0.88f, 0.94f, 0.0f, 0.0f, 0.032f, kSteelD, false, 1.0f, 12);   // the nose, stepped to a point
    X(m, -0.16f, -0.06f, 0.0f, 0.0f, 0.156f, kWhite, true, 1.0f, 12); X(m, -0.5f, -0.46f, 0.0f, 0.0f, 0.155f, kBlack, false, 1.0f, 12);   // team band and a roll stripe
    X(m, -0.72f, -0.62f, 0.0f, 0.0f, 0.12f, kSteelD, false, 1.0f, 12); X(m, -0.82f, -0.72f, 0.0f, 0.0f, 0.09f, kBlack, false, 1.0f, 12); G(m, -0.825f, 0.0f, 0.0f, 0.008f, 0.06f, 0.06f, MyColor(255, 180, 70, 255));   // engine skirt and nozzle
    for (int k = 0; k < 4; ++k)
    {
        const float a = 1.5708f * static_cast<float>(k), cy = FastTrig::Cos(a), cz = FastTrig::Sin(a);
        for (int s = 0; s < 3; ++s) { const float f = static_cast<float>(s), r = 0.17f + 0.06f * f; R(m, -0.42f - 0.1f * f, cy * 0.12f, cz * 0.12f, -0.66f - 0.03f * f, cy * r, cz * r, 0.022f, kSteelD); }   // tail fins
        B(m, 0.12f, cy * 0.158f, cz * 0.158f, 0.18f, std::fabs(cy) * 0.006f + 0.006f, std::fabs(cz) * 0.006f + 0.006f, kSteel);                  // cable raceways
        B(m, 0.46f, cy * 0.16f, cz * 0.16f, 0.025f, std::fabs(cy) * 0.025f + 0.012f, std::fabs(cz) * 0.025f + 0.012f, kBlack);                   // thruster blocks
    }
    FinalizeMesh(m);
}

// ================================================================================================
//  DOMINION SCENERY (BuildDominionScenery): the landscape's own models - tree species, bushes, boulders, mountain massifs and hill mounds - instead of stacked cubes.  Every model stands on
//  y = 0, centred on the origin, about one tile wide.  Models are built twice: the first 22 are the close-up versions (8-sided trunks / crowns, branches, fronds, coconuts, bark bands) and
//  the second 22 the cheap ones (5 sides, no small parts) for the far field.  Rock and mountain faces use the instance colour (the tile's baked ground colour), so a mountain always matches
//  the texture it stands on; everything else has its own fixed colours.
//  Order (the game's RtScn enum): 0-2 pines, 3-5 oaks (green, light, autumn), 6-7 birches, 8-9 palms, 10 dead tree, 11-12 bushes, 13-15 boulders, 16 rock cluster, 17-20 mountains
//  (two bare, two snow-capped), 21 hill mound.
// ================================================================================================
namespace DomScn
{
    using namespace DomMesh;
    const MyColor kBark(94, 64, 40, 255), kGreyBark(116, 98, 82, 255), kBirchW(228, 226, 216, 255), kSnow(240, 244, 252, 255);
    // a deterministic 0..1 hash (every rock and branch is different but the same on every run)
    float Hs(unsigned s) { s *= 2654435761u; s ^= s >> 15; s *= 2246822519u; s ^= s >> 13; return static_cast<float>(s & 0xFFFFu) / 65535.0f; }
    // A faceted boulder: a bottom ring, a middle ring and a small top ring pushed about by a hash, closed by an apex - no two look alike.  inst: use the instance colour (else the fixed colour c).
    void Rock(Mesh& m, float cx, float cz, float r, float h, unsigned seed, const MyColor& c, bool inst, int n)
    {
        const int base = static_cast<int>(m.verts.size());
        const float ry[3] = { 0.0f, h * 0.55f, h * 0.92f }, rr[3] = { r, r * 0.92f, r * 0.45f };
        for (int k = 0; k < 3; ++k)
            for (int j = 0; j < n; ++j)
            {
                const float a = 6.2831853f * static_cast<float>(j) / static_cast<float>(n) + 0.35f * static_cast<float>(k);
                const float rad = rr[k] * (0.72f + 0.56f * Hs(seed + static_cast<unsigned>(j) * 13u + static_cast<unsigned>(k) * 57u));
                const float yy = (k == 0) ? 0.0f : ry[k] * (0.82f + 0.36f * Hs(seed + static_cast<unsigned>(j) * 29u + static_cast<unsigned>(k) * 91u));
                m.verts.push_back(MyVector(cx + FastTrig::Cos(a) * rad, yy, cz + FastTrig::Sin(a) * rad));
            }
        const int apex = static_cast<int>(m.verts.size());
        m.verts.push_back(MyVector(cx + (Hs(seed + 3u) - 0.5f) * r * 0.25f, h, cz + (Hs(seed + 5u) - 0.5f) * r * 0.25f));
        const MyVector mid(cx, h * 0.4f, cz);
        for (int k = 0; k < 2; ++k)
            for (int j = 0; j < n; ++j)
            {
                const int j2 = (j + 1) % n;
                AddFaceAuto(m, { base + k * n + j, base + k * n + j2, base + (k + 1) * n + j2, base + (k + 1) * n + j }, mid, 0.78f + 0.38f * Hs(seed + static_cast<unsigned>(j) * 5u + static_cast<unsigned>(k) * 17u), !inst, c);
            }
        for (int j = 0; j < n; ++j) AddFaceAuto(m, { base + 2 * n + j, base + 2 * n + (j + 1) % n, apex }, mid, 0.95f + 0.2f * Hs(seed + static_cast<unsigned>(j) * 7u), !inst, c);
    }
    // a foliage lump: three stacked frusta, darker underneath and lighter on top
    void Crown(Mesh& m, float cx, float cy, float cz, float r, const MyColor& c, int n)
    {
        Y(m, cx, cy - r * 0.55f, cz, r * 0.5f, r * 0.95f, r * 0.5f, c, false, 0.82f, n);
        Y(m, cx, cy - r * 0.05f, cz, r * 0.95f, r * 0.8f, r * 0.45f, c, false, 1.0f, n);
        Y(m, cx, cy + r * 0.4f, cz, r * 0.8f, r * 0.2f, r * 0.5f, c, false, 1.12f, n);
    }
    // a conifer: a bare trunk and overlapping cones that narrow toward the top
    void Pine(Mesh& m, float h, int tiers, const MyColor& c, int n)
    {
        Y(m, 0.0f, 0.0f, 0.0f, 0.07f, 0.045f, h * 0.45f, kBark, false, 1.0f, 6);
        for (int i = 0; i < tiers; ++i)
        {
            const float f = static_cast<float>(i) / static_cast<float>(tiers), y0 = h * (0.16f + 0.5f * f), th = h * (0.5f / static_cast<float>(tiers) + 0.2f), r0 = 0.5f * (1.0f - 0.78f * f);
            Y(m, 0.0f, y0, 0.0f, r0, 0.03f, th, c, false, 0.84f + 0.28f * f, n);
        }
    }
    void Oak(Mesh& m, float s, const MyColor& c, int n, bool lo)
    {
        Y(m, 0.0f, 0.0f, 0.0f, 0.09f * s, 0.06f * s, 0.7f * s, kBark, false, 1.0f, 6);
        Crown(m, 0.0f, 0.98f * s, 0.0f, 0.5f * s, c, n);
        if (lo) return;
        Crown(m, 0.28f * s, 0.78f * s, 0.12f * s, 0.34f * s, c, n); Crown(m, -0.24f * s, 0.8f * s, -0.18f * s, 0.3f * s, c, n);
        R(m, 0.0f, 0.5f * s, 0.0f, 0.26f * s, 0.7f * s, 0.12f * s, 0.03f * s, kBark); R(m, 0.0f, 0.55f * s, 0.0f, -0.22f * s, 0.74f * s, -0.16f * s, 0.03f * s, kBark);
    }
    void Birch(Mesh& m, float s, int n, bool lo)
    {
        Y(m, 0.0f, 0.0f, 0.0f, 0.055f * s, 0.035f * s, 1.0f * s, kBirchW, false, 1.0f, 6);
        if (!lo) for (int k = 0; k < 4; ++k) B(m, 0.0f, (0.18f + 0.2f * static_cast<float>(k)) * s, 0.0f, 0.056f * s, 0.012f * s, 0.056f * s, MyColor(44, 40, 38, 255));      // the dark bark bands
        const MyColor leaf(138, 172, 62, 255);
        Crown(m, 0.0f, 1.1f * s, 0.0f, 0.36f * s, leaf, n);
        if (!lo) Crown(m, 0.14f * s, 0.82f * s, 0.1f * s, 0.26f * s, leaf, n);
    }
    // a palm: a curved ringed trunk and a rosette of drooping fronds (two membranes each) with coconuts
    void Palm(Mesh& m, float lean, int fronds, bool lo)
    {
        MyVector p(0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 5; ++i)
        {
            const float f = static_cast<float>(i + 1) / 5.0f;
            const MyVector q(lean * f * f * 0.5f, 1.15f * f, 0.02f * f);
            R(m, p.x, p.y, p.z, q.x, q.y, q.z, 0.05f - 0.012f * f, (i & 1) ? kGreyBark : MyColor(138, 108, 70, 255)); p = q;
        }
        const MyColor leaf(62, 144, 58, 255);
        for (int i = 0; i < fronds; ++i)
        {
            const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(fronds), ox = FastTrig::Cos(a), oz = FastTrig::Sin(a);
            const MyVector top(p.x, p.y + 0.04f, p.z), mid(p.x + ox * 0.3f, p.y + 0.2f, p.z + oz * 0.3f), tip(p.x + ox * 0.66f, p.y - 0.12f, p.z + oz * 0.66f), pr(-oz * 0.1f, 0.0f, ox * 0.1f);
            AddMembrane(m, { top, mid + pr, tip }, leaf, 1.0f); AddMembrane(m, { top, tip, mid - pr }, leaf, 0.88f);
        }
        if (!lo) { B(m, p.x + 0.05f, p.y - 0.04f, p.z, 0.04f, 0.04f, 0.04f, kBark); B(m, p.x - 0.04f, p.y - 0.05f, p.z + 0.04f, 0.04f, 0.04f, 0.04f, kBark); }
    }
    void Dead(Mesh& m, int n)
    {
        Y(m, 0.0f, 0.0f, 0.0f, 0.075f, 0.03f, 1.05f, kGreyBark, false, 1.0f, n > 6 ? 6 : n);
        R(m, 0.0f, 0.6f, 0.0f, 0.3f, 0.95f, 0.1f, 0.025f, kGreyBark); R(m, 0.0f, 0.75f, 0.0f, -0.26f, 1.05f, -0.12f, 0.022f, kGreyBark); R(m, 0.0f, 0.45f, 0.0f, 0.05f, 0.7f, -0.3f, 0.02f, kGreyBark);
    }
    void Bush(Mesh& m, const MyColor& c, int n, bool lo)
    {
        Crown(m, 0.0f, 0.2f, 0.0f, 0.25f, c, n);
        if (!lo) { Crown(m, 0.2f, 0.16f, 0.08f, 0.18f, c, n); Crown(m, -0.16f, 0.15f, -0.12f, 0.16f, c, n); }
    }
}

void BuildDominionScenery(Mesh* out, int n)
{
    using namespace DomMesh; using namespace DomScn;
    if (n < 44) return;
    for (int lod = 0; lod < 2; ++lod)
    {
        const bool lo = lod == 1; const int s = lo ? 5 : 8; Mesh* o = out + lod * 22;
        for (int i = 0; i < 22; ++i) o[i] = Mesh();
        Pine(o[0], 1.35f, 3, MyColor(24, 86, 50, 255), s); Pine(o[1], 1.7f, 4, MyColor(30, 100, 58, 255), s); Pine(o[2], 2.05f, 4, MyColor(20, 74, 62, 255), s);
        Oak(o[3], 1.0f, MyColor(58, 128, 52, 255), s, lo); Oak(o[4], 1.12f, MyColor(96, 150, 58, 255), s, lo); Oak(o[5], 1.0f, MyColor(200, 122, 40, 255), s, lo);
        Birch(o[6], 1.0f, s, lo); Birch(o[7], 1.2f, s, lo);
        Palm(o[8], 0.3f, lo ? 5 : 7, lo); Palm(o[9], -0.34f, lo ? 5 : 7, lo);
        Dead(o[10], s);
        Bush(o[11], MyColor(50, 112, 48, 255), s, lo); Bush(o[12], MyColor(76, 122, 40, 255), s, lo);
        Rock(o[13], 0.0f, 0.0f, 0.34f, 0.4f, 101u, MyColor(136, 132, 124, 255), false, s);
        Rock(o[14], 0.0f, 0.0f, 0.3f, 0.5f, 202u, MyColor(150, 142, 128, 255), false, s);
        Rock(o[15], 0.0f, 0.0f, 0.4f, 0.34f, 303u, MyColor(118, 116, 112, 255), false, s);
        Rock(o[16], 0.0f, 0.0f, 0.22f, 0.26f, 11u, MyColor(138, 134, 126, 255), false, s); Rock(o[16], 0.26f, 0.12f, 0.16f, 0.2f, 12u, MyColor(124, 120, 114, 255), false, s); Rock(o[16], -0.16f, 0.26f, 0.14f, 0.16f, 13u, MyColor(150, 144, 132, 255), false, s);
        for (int v = 0; v < 4; ++v)                                                      // mountain massifs: a main peak and two lesser ones; variants 2 and 3 carry a snow cap
        {
            Mesh& m = o[17 + v]; const unsigned sd = 700u + static_cast<unsigned>(v) * 37u;
            Rock(m, 0.0f, 0.0f, 0.58f, 1.15f, sd, kWhite, true, s + 1);
            Rock(m, -0.3f, 0.22f, 0.34f, 0.7f, sd + 5u, kWhite, true, s); Rock(m, 0.32f, -0.2f, 0.3f, 0.6f, sd + 9u, kWhite, true, s);
            if (v >= 2) Y(m, 0.0f, 0.74f, 0.0f, 0.46f, 0.02f, 0.44f, kSnow, false, 1.0f, s + 1);
        }
        Y(o[21], 0.0f, 0.0f, 0.0f, 0.66f, 0.5f, 0.2f, kWhite, true, 0.9f, lo ? 6 : 10); Y(o[21], 0.0f, 0.2f, 0.0f, 0.5f, 0.2f, 0.13f, kWhite, true, 1.08f, lo ? 6 : 10);   // hill mound
        for (int i = 0; i < 22; ++i) FinalizeMesh(o[i]);
    }
}
