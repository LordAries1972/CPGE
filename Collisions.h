// ================================================================================================
//  Collisions - universal, self-contained 2D / 3D collision routines.
//
//  Independent on purpose: only the C++17 standard library is included.  No engine, renderer,
//  vector-system or game type is referenced, so Collisions.h / Collisions.cpp can be dropped into
//  any project.  Every routine is a static function with no state: thread safe, no allocation.
//
//  Conventions
//    * Vectors are the plain structs Collisions::Vec2 / Vec3.  From any other vector type: { v.x, v.y }.
//    * "Normal" outputs are unit length and point from the obstacle toward the moving body:
//      add normal * depth to the body's position to separate it.
//    * Sweep times t are fractions of the tested move: 0 = start, 1 = end.
//    * Touching exactly (distance == radius) counts as NOT penetrating for contact routines
//      and as overlapping for the boolean overlap tests.
//
//  See Docs/Collisions-example-usage.md.
// ================================================================================================
#pragma once

#include <cstddef>

class Collisions
{
public:
    // ---- plain data types ---------------------------------------------------------------------
    struct Vec2  { float x = 0.0f, y = 0.0f; };
    struct Vec3  { float x = 0.0f, y = 0.0f, z = 0.0f; };
    struct Rect  { float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f; };                             // axis aligned, x0 <= x1, y0 <= y1
    struct Box   { float x0 = 0.0f, y0 = 0.0f, z0 = 0.0f, x1 = 0.0f, y1 = 0.0f, z1 = 0.0f; };       // axis aligned 3D box
    struct Contact2 { Vec2 normal; float depth = 0.0f; };                                           // how to push the body out
    struct Contact3 { Vec3 normal; float depth = 0.0f; };

    Collisions() = delete;                                                                          // static routines only

    // ---- overlap tests (yes / no) -------------------------------------------------------------
    static bool PointInRect(const Vec2& p, const Rect& r);
    static bool RectsOverlap(const Rect& a, const Rect& b);
    static bool PointInCircle(const Vec2& p, const Vec2& centre, float radius);
    static bool CirclesOverlap(const Vec2& a, float ra, const Vec2& b, float rb);
    static bool CircleRectOverlap(const Vec2& centre, float radius, const Rect& r);
    static bool PointInTriangle(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c);        // either winding
    static bool PointInPolygon(const Vec2& p, const Vec2* ring, std::size_t count);                 // any simple polygon (even-odd rule)
    static bool PointInConvex(const Vec2& p, const Vec2* ring, std::size_t count);                  // convex only, either winding; cheaper
    static bool PointInBox(const Vec3& p, const Box& b);
    static bool BoxesOverlap(const Box& a, const Box& b);
    static bool SpheresOverlap(const Vec3& a, float ra, const Vec3& b, float rb);
    static bool SphereBoxOverlap(const Vec3& centre, float radius, const Box& b);

    // ---- distances ----------------------------------------------------------------------------
    static Vec2  ClosestPointOnSegment(const Vec2& p, const Vec2& a, const Vec2& b);
    static Vec3  ClosestPointOnSegment(const Vec3& p, const Vec3& a, const Vec3& b);
    static float DistanceSqToSegment(const Vec2& p, const Vec2& a, const Vec2& b);                  // compare against r*r: no sqrt
    static float DistanceSqToSegment(const Vec3& p, const Vec3& a, const Vec3& b);
    static float DistanceToSegment(const Vec2& p, const Vec2& a, const Vec2& b);
    static float DistanceToSegment(const Vec3& p, const Vec3& a, const Vec3& b);

    // ---- segments -----------------------------------------------------------------------------
    static bool SegmentsCross(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d);          // proper crossing only (cheapest)
    // Intersection of a-b with c-d.  t is the position along a-b, u along c-d.  False if parallel or apart.
    static bool SegmentIntersection(const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d, float& t, float& u);
    static bool SegmentHitsPolygon(const Vec2& a, const Vec2& b, const Vec2* ring, std::size_t count);   // crosses an edge or starts / ends inside

    // ---- swept tests (no tunnelling for fast bodies) --------------------------------------------
    // Circle of radius r moving from -> to against a still circle.  t = first contact.
    static bool SweptCircleVsCircle(const Vec2& from, const Vec2& to, float r, const Vec2& centre, float radius, float& t);
    // Point moving from -> to against an ellipse of half sizes rx, ry (grow rx / ry by a body radius for a fat point).
    static bool SweptPointVsEllipse(const Vec2& from, const Vec2& to, const Vec2& centre, float rx, float ry, float& t);
    // Circle against a rectangle grown by r (slab method; the grown corners are square).
    static bool SweptCircleVsRect(const Vec2& from, const Vec2& to, float r, const Rect& rect, float& t);
    // Segment against a 3D box (slab method).  t = entry point (0 if it starts inside).
    static bool SegmentVsBox(const Vec3& a, const Vec3& b, const Box& box, float& t);
    // Ray against a sphere.  dir need not be unit length; distance is in multiples of dir.
    static bool RayVsSphere(const Vec3& origin, const Vec3& dir, const Vec3& centre, float radius, float& distance);
    static bool SweptSphereVsSphere(const Vec3& from, const Vec3& to, float r, const Vec3& centre, float radius, float& t);

    // ---- contacts (normal + penetration depth) --------------------------------------------------
    static bool CircleVsCircle(const Vec2& centre, float radius, const Vec2& other, float otherRadius, Contact2& out);
    static bool CircleVsSegment(const Vec2& centre, float radius, const Vec2& a, const Vec2& b, Contact2& out);   // a == b acts as a circle / post
    static bool CircleVsRect(const Vec2& centre, float radius, const Rect& rect, Contact2& out);
    static bool SphereVsSphere(const Vec3& centre, float radius, const Vec3& other, float otherRadius, Contact3& out);
    static bool SphereVsBox(const Vec3& centre, float radius, const Box& box, Contact3& out);

    // ---- response -----------------------------------------------------------------------------
    static Vec2 Reflect(const Vec2& v, const Vec2& unitNormal);
    static Vec3 Reflect(const Vec3& v, const Vec3& unitNormal);
    // Bounce velocity off a surface, only if it is heading into it.  restitution scales the normal part,
    // tangentKeep the sliding part (1 = frictionless).  Returns the impact speed (0 = no bounce).
    static float Bounce(Vec2& vel, const Vec2& unitNormal, float restitution, float tangentKeep = 1.0f);
    static float Bounce(Vec3& vel, const Vec3& unitNormal, float restitution, float tangentKeep = 1.0f);
    // Two moving discs: separates them and exchanges momentum.  Mass <= 0 means immovable.
    static bool ResolveCirclePair(Vec2& posA, Vec2& velA, float radiusA, float massA,
                                  Vec2& posB, Vec2& velB, float radiusB, float massB, float restitution);
    // Keep a circle inside an arena (walls).  True if it bounced.
    static bool BounceInsideRect(Vec2& pos, Vec2& vel, float radius, const Rect& arena, float restitution);
    // Keep a circle outside a solid block.  True if it bounced.
    static bool BounceOffRect(Vec2& pos, Vec2& vel, float radius, const Rect& block, float restitution);
};
