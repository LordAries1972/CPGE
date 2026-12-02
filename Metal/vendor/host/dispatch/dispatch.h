/* CPGE host shim — NOT an Apple header.
 *
 * The real dispatch/dispatch.h ships inside Xcode (macOS SDK; the
 * open-source form is swift-corelibs-libdispatch, whose umbrella pulls
 * in the full libdispatch header set plus os/object.h and Blocks
 * support). metal-cpp uses exactly two opaque types from it:
 * dispatch_queue_t (MTLEvent.hpp, MTL4CommandQueue.hpp) and
 * dispatch_data_t (MTLDevice.hpp: newLibrary). Their definitions below
 * match the real SDK's public shape (opaque pointers to incomplete
 * struct types). On a Mac, or under osxcross with a packaged SDK, the
 * real SDK header is used instead and this file must NOT be on the
 * include path (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_DISPATCH_DISPATCH_H
#define CPGE_HOST_DISPATCH_DISPATCH_H

typedef struct dispatch_queue_s *dispatch_queue_t;
typedef struct dispatch_data_s *dispatch_data_t;

#endif /* CPGE_HOST_DISPATCH_DISPATCH_H */
