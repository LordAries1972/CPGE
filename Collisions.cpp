// ================================================================================================
//  Collisions.cpp - see Collisions.h.  Standard library only; no engine dependency.
// ================================================================================================
#include "Collisions.h"

#include <algorithm>   // std::min / std::max are written (std::min)(...) so the Windows macros cannot expand them
#include <cmath>

namespace
{
    constexpr float kEps = 1.0e-6f;

    using V2 = Collisions::Vec2;
    using V3 = Collisions::Vec3;

    inline V2    Add(const V2& a, const V2& b)   { return { a.x + b.x, a.y + b.y }; }
    inline V2    Sub(const V2& a, const V2& b)   { return { a.x - b.x, a.y - b.y }; }
    inline V2    Mul(const V2& a, float s)       { return { a.x * s, a.y * s }; }
    inline float Dot(const V2& a, const V2& b)   { return a.x * b.x + a.y * b.y; }
    inline V3    Add(const V3& a, const V3& b)   { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline V3    Sub(const V3& a, const V3& b)   { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline V3    Mul(const V3& a, float s)       { return { a.x * s, a.y * s, a.z * s }; }
    inline float Dot(const V3& a, const V3& b)   { return a.x * b.x + a.y * b.y + a.z * b.z; }
    inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
    // Twice the signed area of a-b-c: > 0 when c is to the left of a->b.
    inline float Side(const V2& a, const V2& b, const V2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

    // One axis of a slab test: narrows [lo, hi] to the part of the move a + d*t that lies in [mn, mx].
    inline bool Slab(float a, float d, float mn, float mx, float& lo, float& hi)
    {
        if (std::fabs(d) < kEps) return a >= mn && a <= mx;                       // parallel: inside the slab or never
        float t0 = (mn - a) / d, t1 = (mx - a) / d;
        if (t0 > t1) std::swap(t0, t1);
        lo = (std::max)(lo, t0);
        hi = (std::min)(hi, t1);
        return lo <= hi;
    }

    // First root in [0, 1] of |rel + move*t| = radius (shared by the circle and sphere sweeps).
    template <typename V>
    bool SweepBall(const V& rel, const V& move, float radius, float& t)
    {
        const float c = Dot(rel, rel) - radius * radius;
        if (c <= 0.0f) { t = 0.0f; return true; }                                 // already touching at the start
        const float a = Dot(move, move), b = Dot(rel, move);                      // b is half the usual quadratic term
        if (a < kEps * kEps || b >= 0.0f) return false;                           // not moving, or moving away
        const float disc = b * b - a * c;
        if (disc < 0.0f) return false;
        t = (-b - std::sqrt(disc)) / a;
        return t >= 0.0f && t <= 1.0f;
    }

    // Contact between two round bodies; `fallback` is the normal used when the centres coincide.
    template <typename V, typename C>
    bool BallContact(const V& centre, const V& other, float reach, const V& fallback, C& out)
    {
        const V d = Sub(centre, other);
        const float sq = Dot(d, d);
        if (sq >= reach * reach) return false;
        const float len = std::sqrt(sq);
        out.normal = len > kEps ? Mul(d, 1.0f / len) : fallback;
        out.depth = reach - len;
        return true;
    }

    template <typename V>
    float BounceT(V& vel, const V& n, float restitution, float tangentKeep)
    {
        const float vn = Dot(vel, n);
        if (vn >= 0.0f) return 0.0f;                                              // already leaving the surface
        const V tangent = Sub(vel, Mul(n, vn));
        vel = Sub(Mul(tangent, tangentKeep), Mul(n, vn * restitution));
        return -vn;
    }
}

// ---- overlap tests ----------------------------------------------------------------------------

bool Collisions::PointInRect(const Vec2& p, const Rect& r)
{
    return p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1;
}

bool Collisions::RectsOverlap(const Rect& a, const Rect& b)
{
    return a.x0 <= b.x1 && a.x1 >= b.x0 && a.y0 <= b.y1 && a.y1 >= b.y0;
}

bool Collisions::PointInCircle(const Vec2& p, const Vec2& centre, float radius)
{
    const Vec2 d = Sub(p, centre);
    return Dot(d, d) <= radius * radius;
}

bool Collisions::CirclesOverlap(const Vec2& a, float ra, const Vec2& b, float rb)
{
    return PointInCircle(a, b, ra + rb);
}

bool Collisions::CircleRectOverlap(const Vec2& centre, float radius, const Rect& r)
{
    const Vec2 closest{ Clamp(centre.x, r.x0, r.x1), Clamp(centre.y, r.y0, r.y1) };
    return PointInCircle(closest, centre, radius);
}

bool Collisions::PointInTriangle(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c)
{
    const float s0 = Side(a, b, p), s1 = Side(b, c, p), s2 = Side(c, a, p);
    const bool anyNeg = s0 < 0.0f || s1 < 0.0f || s2 < 0.0f;
    const bool anyPos = s0 > 0.0f || s1 > 0.0f || s2 > 0.0f;
    return !(anyNeg && anyPos);                                                   // all on one side (or on an edge)
}

bool Collisions::PointInPolygon(const Vec2& p, const Vec2* ring, std::size_t count)
{
    if (!ring || count < 3) return false;
    bool inside = false;
    for (std::size_t i = 0, j = count - 1; i < count; j = i++)                    // cast a ray toward +x, count edges crossed
    {
        const Vec2& a = ring[i];
        const Vec2& b = ring[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
    }
    return inside;
}

bool Collisions::PointInConvex(const Vec2& p, const Vec2* ring, std::size_t count)
{
    if (!ring || count < 3) return false;
    bool anyNeg = false, anyPos = false;
    for (std::size_t i = 0, j = count - 1; i < count; j = i++)
    {
        const float s = Side(ring[j], ring[i], p);
        anyNeg = anyNeg || s < 0.0f;
        anyPos = anyPos || s > 0.0f;
        if (anyNeg && anyPos) return false;
    }
    return true;
}

bool Collisions::PointInBox(const Vec3& p, const Box& b)
{
    return p.x >= b.x0 && p.x <= b.x1 && p.y >= b.y0 && p.y <= b.y1 && p.z >= b.z0 && p.z <= b.z1;
}

bool Collisions::BoxesOverlap(const Box& a, const Box& b)
{
    return a.x0 <= b.x1 && a.x1 >= b.x0 && a.y0 <= b.y1 && a.y1 >= b.y0 && a.z0 <= b.z1 && a.z1 >= b.z0;
}

bool Collisions::SpheresOverlap(const Vec3& a, float ra, const Vec3& b, float rb)
{
    const Vec3 d = Sub(a, b);
    return Dot(d, d) <= (ra + rb) * (ra + rb);
}

bool Collisions::SphereBoxOverlap(const Vec3& centre, float radius, const Box& b)
{
    const Vec3 closest{ Clamp(centre.x, b.x0, b.x1), Clamp(centre.y, b.y0, b.y1), Clamp(centre.z, b.z0, b.z1) };
    const Vec3 d = Sub(centre, closest);
    return Dot(d, d) <= radius * radius;
}

// ---- distances --------------------------------------------------------------------------------

Collisions::Vec2 Collisions::ClosestPointOnSegment(const Vec2& p, const Vec2& a, const Vec2& b)
{
    const Vec2 ab = Sub(b, a);
    const float len = Dot(ab, ab);
    const float t = len > kEps * kEps ? Clamp(Dot(Sub(p, a), ab) / len, 0.0f, 1.0f) : 0.0f;
    return Add(a, Mul(ab, t));
}

Collisions::Vec3 Collisions::ClosestPointOnSegment(const Vec3& p, const Vec3& a, const Vec3& b)
{
    const Vec3 ab = Sub(b, a);
    const float len = Dot(ab, ab);
    const float t = len > kEps * kEps ? Clamp(Dot(Sub(p, a), ab) / len, 0.0f, 1.0f) : 0.0f;
    return Add(a, Mul(ab, t));
}

float Collisions::DistanceSqToSegment(const Vec2& p, const Vec2& a, const Vec2& b)
{
    const Vec2 d = Sub(p, ClosestPointOnSegment(p, a, b));
    return Dot(d, d);
}

float Collisions::DistanceSqToSegment(const Vec3& p, const Vec3& a, const Vec3& b)
{
    const Vec3 d = Sub(p, ClosestPointOnSegment(p, a, b));
    return Dot(d, d);
}

float Collisions::DistanceToSegment(const Vec2& p, const Vec2& a, const Vec2& b) { return std::sqrt(DistanceSqToSegment(p, a, b)); }
float Collisions::DistanceToSegment(const Vec3& p, const Vec3& a, const Vec3& b) { return std::sqrt(DistanceSqToSegment(p, a, b)); }

// ---- segments ---------------------------------------------------------------------------------

bool Collisions::SegmentsCross(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d)
{
    return ((Side(a, b, c) > 0.0f) != (Side(a, b, d) > 0.0f)) && ((Side(c, d, a) > 0.0f) != (Side(c, d, b) > 0.0f));
}

bool Collisions::SegmentIntersection(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d, float& t, float& u)
{
    const Vec2 r = Sub(b, a), s = Sub(d, c), q = Sub(c, a);
    const float den = r.x * s.y - r.y * s.x;
    if (std::fabs(den) < kEps * kEps) return false;                               // parallel or degenerate
    t = (q.x * s.y - q.y * s.x) / den;
    u = (q.x * r.y - q.y * r.x) / den;
    return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

bool Collisions::SegmentHitsPolygon(const Vec2& a, const Vec2& b, const Vec2* ring, std::size_t count)
{
    if (!ring || count < 3) return false;
    for (std::size_t i = 0, j = count - 1; i < count; j = i++)
        if (SegmentsCross(a, b, ring[j], ring[i])) return true;
    return PointInPolygon(a, ring, count);                                        // no edge crossed: wholly in or wholly out
}

// ---- swept tests ------------------------------------------------------------------------------

bool Collisions::SweptCircleVsCircle(const Vec2& from, const Vec2& to, float r, const Vec2& centre, float radius, float& t)
{
    return SweepBall(Sub(from, centre), Sub(to, from), r + radius, t);
}

bool Collisions::SweptPointVsEllipse(const Vec2& from, const Vec2& to, const Vec2& centre, float rx, float ry, float& t)
{
    if (rx <= 0.0f || ry <= 0.0f) return false;
    // Scale space so the ellipse is the unit circle: t is unchanged by the scaling.
    const Vec2 a{ (from.x - centre.x) / rx, (from.y - centre.y) / ry };
    const Vec2 b{ (to.x - centre.x) / rx, (to.y - centre.y) / ry };
    return SweepBall(a, Sub(b, a), 1.0f, t);
}

bool Collisions::SweptCircleVsRect(const Vec2& from, const Vec2& to, float r, const Rect& rect, float& t)
{
    float lo = 0.0f, hi = 1.0f;
    if (!Slab(from.x, to.x - from.x, rect.x0 - r, rect.x1 + r, lo, hi)) return false;
    if (!Slab(from.y, to.y - from.y, rect.y0 - r, rect.y1 + r, lo, hi)) return false;
    t = lo;
    return true;
}

bool Collisions::SegmentVsBox(const Vec3& a, const Vec3& b, const Box& box, float& t)
{
    float lo = 0.0f, hi = 1.0f;
    if (!Slab(a.x, b.x - a.x, box.x0, box.x1, lo, hi)) return false;
    if (!Slab(a.y, b.y - a.y, box.y0, box.y1, lo, hi)) return false;
    if (!Slab(a.z, b.z - a.z, box.z0, box.z1, lo, hi)) return false;
    t = lo;
    return true;
}

bool Collisions::RayVsSphere(const Vec3& origin, const Vec3& dir, const Vec3& centre, float radius, float& distance)
{
    const Vec3 rel = Sub(origin, centre);
    const float a = Dot(dir, dir), b = Dot(rel, dir), c = Dot(rel, rel) - radius * radius;
    if (a < kEps * kEps) return false;
    const float disc = b * b - a * c;
    if (disc < 0.0f) return false;
    const float root = std::sqrt(disc);
    distance = (-b - root) / a;
    if (distance < 0.0f) distance = (-b + root) / a;                              // origin inside: report the exit
    return distance >= 0.0f;
}

bool Collisions::SweptSphereVsSphere(const Vec3& from, const Vec3& to, float r, const Vec3& centre, float radius, float& t)
{
    return SweepBall(Sub(from, centre), Sub(to, from), r + radius, t);
}

// ---- contacts ---------------------------------------------------------------------------------

bool Collisions::CircleVsCircle(const Vec2& centre, float radius, const Vec2& other, float otherRadius, Contact2& out)
{
    return BallContact(centre, other, radius + otherRadius, Vec2{ 0.0f, 1.0f }, out);
}

bool Collisions::CircleVsSegment(const Vec2& centre, float radius, const Vec2& a, const Vec2& b, Contact2& out)
{
    const Vec2 ab = Sub(b, a);
    const float len = std::sqrt(Dot(ab, ab));
    // Centre exactly on the line: push out along the segment's perpendicular.
    const Vec2 fallback = len > kEps ? Vec2{ -ab.y / len, ab.x / len } : Vec2{ 0.0f, 1.0f };
    return BallContact(centre, ClosestPointOnSegment(centre, a, b), radius, fallback, out);
}

bool Collisions::CircleVsRect(const Vec2& centre, float radius, const Rect& rect, Contact2& out)
{
    const Vec2 closest{ Clamp(centre.x, rect.x0, rect.x1), Clamp(centre.y, rect.y0, rect.y1) };
    if (closest.x != centre.x || closest.y != centre.y)                           // centre outside: nearest point is enough
        return BallContact(centre, closest, radius, Vec2{ 0.0f, 1.0f }, out);

    // Centre inside the rectangle: leave by the nearest side.
    const float left = centre.x - rect.x0, right = rect.x1 - centre.x, low = centre.y - rect.y0, high = rect.y1 - centre.y;
    const float m = (std::min)((std::min)(left, right), (std::min)(low, high));
    out.normal = (m == left) ? Vec2{ -1.0f, 0.0f } : (m == right) ? Vec2{ 1.0f, 0.0f } : (m == low) ? Vec2{ 0.0f, -1.0f } : Vec2{ 0.0f, 1.0f };
    out.depth = m + radius;
    return true;
}

bool Collisions::SphereVsSphere(const Vec3& centre, float radius, const Vec3& other, float otherRadius, Contact3& out)
{
    return BallContact(centre, other, radius + otherRadius, Vec3{ 0.0f, 1.0f, 0.0f }, out);
}

bool Collisions::SphereVsBox(const Vec3& centre, float radius, const Box& box, Contact3& out)
{
    const Vec3 closest{ Clamp(centre.x, box.x0, box.x1), Clamp(centre.y, box.y0, box.y1), Clamp(centre.z, box.z0, box.z1) };
    if (closest.x != centre.x || closest.y != centre.y || closest.z != centre.z)
        return BallContact(centre, closest, radius, Vec3{ 0.0f, 1.0f, 0.0f }, out);

    // Centre inside the box: leave by the nearest face.
    const float dist[6] = { centre.x - box.x0, box.x1 - centre.x, centre.y - box.y0, box.y1 - centre.y, centre.z - box.z0, box.z1 - centre.z };
    static constexpr float kFace[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
    int best = 0;
    for (int i = 1; i < 6; ++i) if (dist[i] < dist[best]) best = i;
    out.normal = Vec3{ kFace[best][0], kFace[best][1], kFace[best][2] };
    out.depth = dist[best] + radius;
    return true;
}

// ---- response ---------------------------------------------------------------------------------

Collisions::Vec2 Collisions::Reflect(const Vec2& v, const Vec2& n) { return Sub(v, Mul(n, 2.0f * Dot(v, n))); }
Collisions::Vec3 Collisions::Reflect(const Vec3& v, const Vec3& n) { return Sub(v, Mul(n, 2.0f * Dot(v, n))); }

float Collisions::Bounce(Vec2& vel, const Vec2& n, float restitution, float tangentKeep) { return BounceT(vel, n, restitution, tangentKeep); }
float Collisions::Bounce(Vec3& vel, const Vec3& n, float restitution, float tangentKeep) { return BounceT(vel, n, restitution, tangentKeep); }

bool Collisions::ResolveCirclePair(Vec2& posA, Vec2& velA, float radiusA, float massA,
                                   Vec2& posB, Vec2& velB, float radiusB, float massB, float restitution)
{
    Contact2 c;
    if (!CircleVsCircle(posA, radiusA, posB, radiusB, c)) return false;
    const float invA = massA > 0.0f ? 1.0f / massA : 0.0f, invB = massB > 0.0f ? 1.0f / massB : 0.0f;
    const float invSum = invA + invB;
    if (invSum <= 0.0f) return true;                                              // two immovable discs: report only

    posA = Add(posA, Mul(c.normal, c.depth * invA / invSum));                     // lighter disc moves further
    posB = Sub(posB, Mul(c.normal, c.depth * invB / invSum));

    const float closing = Dot(Sub(velA, velB), c.normal);
    if (closing < 0.0f)                                                           // impulse only while approaching
    {
        const float j = -(1.0f + restitution) * closing / invSum;
        velA = Add(velA, Mul(c.normal, j * invA));
        velB = Sub(velB, Mul(c.normal, j * invB));
    }
    return true;
}

bool Collisions::BounceInsideRect(Vec2& pos, Vec2& vel, float radius, const Rect& arena, float restitution)
{
    bool hit = false;
    auto wall = [&](const Vec2& n) { if (Bounce(vel, n, restitution, restitution) > 0.0f) hit = true; };
    if (pos.x < arena.x0 + radius) { pos.x = arena.x0 + radius; wall({ 1.0f, 0.0f }); }
    if (pos.x > arena.x1 - radius) { pos.x = arena.x1 - radius; wall({ -1.0f, 0.0f }); }
    if (pos.y < arena.y0 + radius) { pos.y = arena.y0 + radius; wall({ 0.0f, 1.0f }); }
    if (pos.y > arena.y1 - radius) { pos.y = arena.y1 - radius; wall({ 0.0f, -1.0f }); }
    return hit;
}

bool Collisions::BounceOffRect(Vec2& pos, Vec2& vel, float radius, const Rect& block, float restitution)
{
    Contact2 c;
    if (!CircleVsRect(pos, radius, block, c)) return false;
    pos = Add(pos, Mul(c.normal, c.depth));
    return Bounce(vel, c.normal, restitution, restitution) > 0.0f;
}
