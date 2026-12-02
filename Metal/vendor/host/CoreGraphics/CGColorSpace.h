/* CPGE host shim — NOT an Apple header.
 *
 * The real CGColorSpace.h ships inside Xcode (macOS SDK; CoreGraphics
 * is not open source). metal-cpp uses exactly one type from it:
 * CGColorSpaceRef (CAMetalLayer.hpp: colorspace), which in the real SDK
 * is `typedef CFTypeRef CGColorSpaceRef`. On a Mac, or under osxcross
 * with a packaged SDK, the real SDK header is used instead and this
 * file must NOT be on the include path (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_COREGRAPHICS_CGCOLORSPACE_H
#define CPGE_HOST_COREGRAPHICS_CGCOLORSPACE_H

#include <CoreFoundation/CFBase.h>

typedef CFTypeRef CGColorSpaceRef;

#endif /* CPGE_HOST_COREGRAPHICS_CGCOLORSPACE_H */
