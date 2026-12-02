/* CPGE host shim — NOT an Apple header.
 *
 * The real IOSurfaceRef.h ships inside Xcode (macOS SDK; IOSurface is
 * not published as a standalone open-source project). metal-cpp uses
 * exactly one type from it: IOSurfaceRef (MTLTexture.hpp, MTLDevice.hpp),
 * which in the real SDK is `typedef CFTypeRef IOSurfaceRef`. On a Mac,
 * or under osxcross with a packaged SDK, the real SDK header is used
 * instead and this file must NOT be on the include path
 * (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_IOSURFACE_IOSURFACEREF_H
#define CPGE_HOST_IOSURFACE_IOSURFACEREF_H

#include <CoreFoundation/CFBase.h>

typedef CFTypeRef IOSurfaceRef;

#endif /* CPGE_HOST_IOSURFACE_IOSURFACEREF_H */
