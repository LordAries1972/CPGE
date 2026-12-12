# Collisions - Example Usage

`Collisions.h` / `Collisions.cpp` is a universal 2D and 3D collision library. It includes only the
C++17 standard library, so it works inside CPGE or in any other project. No engine, renderer,
vector-system or game type is used.

## Contents

1. [Setup](#setup)
2. [Types and conventions](#types-and-conventions)
3. [Function reference](#function-reference)
4. [Examples](#examples)
5. [Choosing the right test](#choosing-the-right-test)
6. [Using it with engine types](#using-it-with-engine-types)
7. [Limits](#limits)

## Setup

Add both files to your build (they are already in the CPGE Visual Studio and CMake lists), then:

```cpp
#include "Collisions.h"

using Col = Collisions;   // optional short alias
```

There is nothing to construct or initialise. Every function is static, holds no state, allocates no
memory and is safe to call from any thread.

## Types and conventions

| Type | Fields | Meaning |
|---|---|---|
| `Col::Vec2` | `x, y` | 2D point or vector |
| `Col::Vec3` | `x, y, z` | 3D point or vector |
| `Col::Rect` | `x0, y0, x1, y1` | Axis-aligned rectangle, `x0 <= x1`, `y0 <= y1` |
| `Col::Box` | `x0, y0, z0, x1, y1, z1` | Axis-aligned 3D box |
| `Col::Contact2` / `Contact3` | `normal, depth` | How far a body is inside an obstacle, and which way is out |

- A contact **normal** is unit length and points from the obstacle toward the tested body. Add
  `normal * depth` to the body's position to separate it.
- A sweep **time** `t` runs from 0 (start of the move) to 1 (end of the move).
- Exact touching counts as overlapping for the yes / no tests, but not as penetrating for contacts.
- Output arguments (`t`, `u`, `distance`, contact) are only meaningful when the function returns `true`.
- `unitNormal` arguments must already be unit length.

## Function reference

### Overlap tests

| Function | Answers |
|---|---|
| `PointInRect(p, r)` | Is the point in the rectangle? |
| `RectsOverlap(a, b)` | Do two rectangles overlap? |
| `PointInCircle(p, centre, radius)` | Is the point in the circle? |
| `CirclesOverlap(a, ra, b, rb)` | Do two circles overlap? |
| `CircleRectOverlap(centre, radius, r)` | Does a circle overlap a rectangle (true rounded corners)? |
| `PointInTriangle(p, a, b, c)` | Point in triangle, either winding |
| `PointInPolygon(p, ring, count)` | Point in any simple polygon, concave allowed |
| `PointInConvex(p, ring, count)` | Point in a convex polygon (faster, exits early) |
| `PointInBox(p, box)` | Point in 3D box |
| `BoxesOverlap(a, b)` | Do two 3D boxes overlap? |
| `SpheresOverlap(a, ra, b, rb)` | Do two spheres overlap? |
| `SphereBoxOverlap(centre, radius, box)` | Does a sphere overlap a box? |

### Distances and segments

| Function | Result |
|---|---|
| `ClosestPointOnSegment(p, a, b)` | Nearest point of segment `a-b` to `p` (2D and 3D) |
| `DistanceSqToSegment(p, a, b)` | Squared distance (2D and 3D); compare with `r * r` |
| `DistanceToSegment(p, a, b)` | Distance (2D and 3D) |
| `SegmentsCross(a, b, c, d)` | Do the segments properly cross? Cheapest test |
| `SegmentIntersection(a, b, c, d, t, u)` | Where they meet: `t` along `a-b`, `u` along `c-d` |
| `SegmentHitsPolygon(a, b, ring, count)` | Does the segment cross, or lie inside, the polygon? |

### Swept tests (for fast bodies)

| Function | Tests |
|---|---|
| `SweptCircleVsCircle(from, to, r, centre, radius, t)` | Moving circle against a still circle |
| `SweptPointVsEllipse(from, to, centre, rx, ry, t)` | Moving point against an ellipse |
| `SweptCircleVsRect(from, to, r, rect, t)` | Moving circle against a rectangle (corners treated as square) |
| `SegmentVsBox(a, b, box, t)` | Segment against a 3D box |
| `RayVsSphere(origin, dir, centre, radius, distance)` | Ray against a sphere; `distance` is in multiples of `dir` |
| `SweptSphereVsSphere(from, to, r, centre, radius, t)` | Moving sphere against a still sphere |

### Contacts

`CircleVsCircle`, `CircleVsSegment`, `CircleVsRect`, `SphereVsSphere`, `SphereVsBox`. Each returns
`true` when penetrating and fills a contact. A centre that is exactly on the obstacle still gets a
usable normal.

### Response

| Function | Does |
|---|---|
| `Reflect(v, n)` | Mirrors a vector about a surface normal (2D and 3D) |
| `Bounce(vel, n, restitution, tangentKeep)` | Bounces only when heading into the surface; returns the impact speed |
| `ResolveCirclePair(...)` | Separates two discs and exchanges momentum by mass; mass `<= 0` is immovable |
| `BounceInsideRect(pos, vel, radius, arena, restitution)` | Keeps a circle inside walls |
| `BounceOffRect(pos, vel, radius, block, restitution)` | Keeps a circle outside a solid block |

In the last two, `restitution` scales both the normal and the sliding part of the velocity.

## Examples

### 1. Picking and area triggers

```cpp
Col::Vec2 mouse{ 412.0f, 230.0f };
Col::Rect button{ 380.0f, 210.0f, 500.0f, 250.0f };
if (Col::PointInRect(mouse, button)) { /* hovered */ }

const Col::Vec2 zone[] = { {0, 0}, {10, 0}, {10, 4}, {4, 4}, {4, 10}, {0, 10} };   // L shaped
if (Col::PointInPolygon({ 2.0f, 8.0f }, zone, 6)) { /* inside the trigger */ }
```

### 2. Ball against walls and a block

```cpp
Col::Vec2 pos{ 5.0f, 5.0f }, vel{ 12.0f, 7.0f };
const Col::Rect arena{ 0.0f, 0.0f, 40.0f, 30.0f };
const Col::Rect pillar{ 18.0f, 12.0f, 22.0f, 18.0f };

void Step(float dt)
{
    pos.x += vel.x * dt;
    pos.y += vel.y * dt;
    Col::BounceInsideRect(pos, vel, 0.5f, arena, 0.9f);
    Col::BounceOffRect(pos, vel, 0.5f, pillar, 0.9f);
}
```

### 3. Ball against an angled wall (flipper, rail, slope)

```cpp
Col::Contact2 c;
if (Col::CircleVsSegment(pos, radius, wallA, wallB, c))
{
    pos.x += c.normal.x * c.depth;                       // separate
    pos.y += c.normal.y * c.depth;
    const float impact = Col::Bounce(vel, c.normal, 0.8f, 0.98f);
    if (impact > 3.0f) { /* play a hit sound scaled by impact */ }
}
```

### 4. Fast bullet that must not tunnel

```cpp
const Col::Vec2 from = bullet.pos;
const Col::Vec2 to{ from.x + bullet.vel.x * dt, from.y + bullet.vel.y * dt };
float t;
if (Col::SweptCircleVsCircle(from, to, 0.1f, enemy.pos, enemy.radius, t))
{
    bullet.pos = { from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t };   // impact point
}
else bullet.pos = to;
```

For a moving target, pass the relative motion: subtract the target's movement this frame from `to`.

### 5. Two balls with different weights

```cpp
Col::ResolveCirclePair(a.pos, a.vel, a.radius, a.mass,
                       b.pos, b.vel, b.radius, b.mass, 0.95f);
// mass 0 makes a body immovable (a bumper or a post)
```

### 6. Line of sight in 3D

```cpp
bool CanSee(const Col::Vec3& eye, const Col::Vec3& target, const std::vector<Col::Box>& walls)
{
    float t;
    for (const Col::Box& w : walls)
        if (Col::SegmentVsBox(eye, target, w, t)) return false;
    return true;
}
```

### 7. Character sphere against level boxes

```cpp
for (const Col::Box& box : level)
{
    Col::Contact3 c;
    if (!Col::SphereVsBox(player.pos, player.radius, box, c)) continue;
    player.pos.x += c.normal.x * c.depth;
    player.pos.y += c.normal.y * c.depth;
    player.pos.z += c.normal.z * c.depth;
    Col::Bounce(player.vel, c.normal, 0.0f);             // restitution 0: slide along the surface
    if (c.normal.y > 0.7f) player.onGround = true;
}
```

### 8. Mouse ray picking a sphere

```cpp
float distance;
if (Col::RayVsSphere(camPos, rayDir, object.centre, object.radius, distance)) { /* selected */ }
```

## Choosing the right test

- Only need yes or no: use the overlap tests (no square roots).
- Need to push a body out: use a contact function, then `Bounce`.
- Body moves more than its own radius per frame: use a swept test, or step in smaller slices.
- Many objects: reject pairs first with a grid or `RectsOverlap` on their bounds. This library does
  single-pair tests only and has no broad phase.

## Using it with engine types

The library deliberately knows nothing about `MyVector`, `XMFLOAT3` or any other type. Convert at the
call:

```cpp
const Col::Vec3 p{ myVector.x, myVector.y, myVector.z };
const Col::Vec2 ground{ myVector.x, myVector.z };        // top-down game on the XZ plane
```

It sits beside the existing systems and does not replace them: `Physics` still handles rigid bodies,
and `MyGeom::BounceArena` / `BounceBlock` in the vector system keep their current behaviour.

## Limits

- Rectangles and boxes are axis-aligned. For rotated shapes use polygons or segments, or rotate the
  test point into the shape's local space.
- `SweptCircleVsRect` treats the grown corners as square, so it can report a hit slightly early at a
  corner.
- `SegmentsCross` does not report segments that only touch or overlap along one line.
- All values are single-precision `float`.
