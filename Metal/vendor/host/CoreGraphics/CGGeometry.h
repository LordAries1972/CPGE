/* CPGE host shim — NOT an Apple header.
 *
 * The real CGGeometry.h ships inside Xcode (macOS SDK; CoreGraphics is
 * not open source). metal-cpp uses exactly one type from it: CGSize
 * (CAMetalLayer.hpp: drawableSize). The definitions below match the
 * real SDK's public types on 64-bit (CGFloat is double; CGSize is two
 * CGFloats). CGPoint/CGRect are included because they are the same
 * header's sibling structs and cost three lines; nothing else from
 * CoreGraphics is declared here. On a Mac, or under osxcross with a
 * packaged SDK, the real SDK header is used instead and this file must
 * NOT be on the include path (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_COREGRAPHICS_CGGEOMETRY_H
#define CPGE_HOST_COREGRAPHICS_CGGEOMETRY_H

typedef double CGFloat;

struct CGPoint {
    CGFloat x;
    CGFloat y;
};
typedef struct CGPoint CGPoint;

struct CGSize {
    CGFloat width;
    CGFloat height;
};
typedef struct CGSize CGSize;

struct CGRect {
    CGPoint origin;
    CGSize size;
};
typedef struct CGRect CGRect;

#endif /* CPGE_HOST_COREGRAPHICS_CGGEOMETRY_H */
