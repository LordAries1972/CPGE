/* CPGE host shim — NOT an Apple header.
 *
 * The real Availability.h ships inside Xcode (macOS SDK). The vendored
 * Apple headers only need the availability macros to expand to nothing on
 * a host that cannot run Apple code anyway: availability attributes are
 * meaningless for a Linux/Windows syntax check. Every macro below is
 * therefore defined empty. On a Mac, or under osxcross with a packaged
 * SDK, the real SDK header is used instead and this file must NOT be on
 * the include path (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_AVAILABILITY_H
#define CPGE_HOST_AVAILABILITY_H

/* Darwin sys/cdefs.h defines __unused as __attribute__((unused)); the
 * vendored objc headers use it without including sys/cdefs.h, so the
 * host shim provides it here. */
#ifndef __unused
#define __unused __attribute__((unused))
#endif

#define __OSX_AVAILABLE_STARTING(...)
#define __OSX_AVAILABLE(...)
#define __OSX_AVAILABLE_BUT_DEPRECATED(...)
#define __IOS_AVAILABLE_STARTING(...)
#define __IOS_AVAILABLE(...)
#define __IOS_AVAILABLE_BUT_DEPRECATED(...)
#define __TVOS_AVAILABLE_STARTING(...)
#define __TVOS_AVAILABLE(...)
#define __WATCHOS_AVAILABLE_STARTING(...)
#define __WATCHOS_AVAILABLE(...)
#define API_AVAILABLE(...)
#define API_UNAVAILABLE(...)
#define __API_AVAILABLE(...)
#define __API_UNAVAILABLE(...)
#define NS_AVAILABLE(...)
#define NS_AVAILABLE_MAC(...)
#define NS_AVAILABLE_IOS(...)
#define NS_DEPRECATED(...)
#define NS_DEPRECATED_MAC(...)
#define NS_DEPRECATED_IOS(...)
#define __OSX_DEPRECATED(...)
#define __IOS_DEPRECATED(...)
#define __TVOS_DEPRECATED(...)
#define __WATCHOS_DEPRECATED(...)
#define __BRIDGEOS_DEPRECATED(...)
#define __OSX_UNAVAILABLE
#define __IOS_UNAVAILABLE
#define __TVOS_UNAVAILABLE
#define __WATCHOS_UNAVAILABLE
#define __BRIDGEOS_UNAVAILABLE
#define __AVAILABILITY_INTERNAL_DEPRECATED
#define __AVAILABILITY_INTERNAL_UNAVAILABLE

#endif /* CPGE_HOST_AVAILABILITY_H */
