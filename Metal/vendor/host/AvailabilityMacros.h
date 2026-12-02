/* CPGE host shim — NOT an Apple header.
 *
 * The real AvailabilityMacros.h ships inside Xcode (macOS SDK). Only the
 * version-number constants the vendored objc4 headers compare against are
 * defined here, with the real Apple's numbering (10.5 = 1050, 26.0 =
 * 260000). The deployment-target macros are set to the newest value so
 * the "older than 10.5" fallback arms in objc-api.h stay off on the host.
 * On a Mac, or under osxcross with a packaged SDK, the real SDK header
 * is used instead and this file must NOT be on the include path
 * (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_AVAILABILITYMACROS_H
#define CPGE_HOST_AVAILABILITYMACROS_H

#define __MAC_10_0 1000
#define __MAC_10_1 1010
#define __MAC_10_2 1020
#define __MAC_10_3 1030
#define __MAC_10_4 1040
#define __MAC_10_5 1050
#define __MAC_10_6 1060
#define __MAC_10_7 1070
#define __MAC_10_8 1080
#define __MAC_10_9 1090
#define __MAC_10_10 101000
#define __MAC_10_11 101100
#define __MAC_10_12 101200
#define __MAC_10_13 101300
#define __MAC_10_14 101400
#define __MAC_10_15 101500
#define __MAC_11_0 110000
#define __MAC_12_0 120000
#define __MAC_13_0 130000
#define __MAC_14_0 140000
#define __MAC_15_0 150000
#define __MAC_26_0 260000
#define __MAC_NA 999999
#define __IPHONE_NA 999999
#define __IPHONE_2_0 20000
#define __IPHONE_3_0 30000
#define __IPHONE_4_0 40000
#define __IPHONE_5_0 50000
#define __IPHONE_6_0 60000
#define __IPHONE_7_0 70000
#define __IPHONE_8_0 80000
#define __IPHONE_9_0 90000
#define __IPHONE_10_0 100000
#define __IPHONE_11_0 110000
#define __IPHONE_12_0 120000
#define __IPHONE_13_0 130000
#define __IPHONE_14_0 140000
#define __IPHONE_15_0 150000
#define __IPHONE_26_0 260000

#define __MAC_OS_X_VERSION_MIN_REQUIRED __MAC_26_0
#define __MAC_OS_X_VERSION_MAX_ALLOWED __MAC_26_0
#define __IPHONE_OS_VERSION_MIN_REQUIRED __IPHONE_26_0
#define __IPHONE_OS_VERSION_MAX_ALLOWED __IPHONE_26_0

#endif /* CPGE_HOST_AVAILABILITYMACROS_H */
