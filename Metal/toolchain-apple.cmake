# toolchain-apple.cmake — Apple toolchain file (macOS + iOS)
#
# Thin wrapper, same shape as Linux/toolchain-android.cmake: locate Xcode,
# set defaults, then delegate to CMake's built-in Apple support. There is
# no NDK-style vendor toolchain to include — the SDK ships inside Xcode.
#
# Usage:
#   cmake -DCMAKE_TOOLCHAIN_FILE=Metal/toolchain-apple.cmake \
#         -DCPGE_APPLE_PLATFORM=macOS|iOS                   \
#         -DRENDERER=METAL                                    \
#         -S Metal -B Metal/build/macos/Debug
#
# All variables below can be overridden from the cmake command line.
# (The drivers pass CMAKE_OSX_SYSROOT / CMAKE_OSX_DEPLOYMENT_TARGET /
# CMAKE_OSX_ARCHITECTURES explicitly, so a driver invocation always wins
# over the defaults here.)
#
# Deployment floor (decision taken on Daniel's behalf, 2 Dec 2026 — Daniel
# can overturn it at review): macOS 12 / iOS 15 first, non-MTL4 APIs only.
# MTL4 (Metal 4) implies macOS 26 / iOS 26+ and drops Intel Macs in
# practice (design §10 item 7). The floor lives here AND in
# Metal/CMakeLists.txt AND in the two drivers — the three must be kept in
# sync by hand. (Android drift trap to avoid: the Android toolchain
# defaults to android-24 while the driver + manifest use android-26 /
# minSdk 26. Do not let the Apple floor drift the same way.)
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# ───────────────────────────────────────────────────────────────────────────
# 1. Xcode 26.x (HARD — the SDK ships inside it)
#    Download URL   : App Store / https://developer.apple.com/download/
#    Used in        : _locate_xcode() below (xcode-select -p /
#                     DEVELOPER_DIR / /Applications/Xcode.app).
#    TO UPDATE      : if Apple moves the default Xcode location, change
#                     the /Applications/Xcode.app fallback path below.
# 2. macOS SDK / iOS SDK (HARD — ship inside Xcode)
#    Pinned version : Xcode 26 SDKs; deployment floor macOS 12.0 / iOS 15.0
#    Used in        : CMAKE_OSX_SYSROOT / CMAKE_OSX_DEPLOYMENT_TARGET
#                     defaults below.
#    TO UPDATE      : to move the floor, change
#                     CPGE_MACOS_DEPLOYMENT_TARGET / CPGE_IOS_DEPLOYMENT_TARGET
#                     below AND in Metal/CMakeLists.txt AND in the two
#                     drivers (all three, by hand).
# ═══════════════════════════════════════════════════════════════════════════

# ── Locate Xcode ──────────────────────────────────────────────────────────────
# xcode-select -p first, then DEVELOPER_DIR, then the standard location.
# Prints nothing on failure — the caller (CMake's Apple support / the
# drivers' dep-check) reports the missing Xcode with the exact fix.
if(NOT DEFINED DEVELOPER_DIR)
    if(DEFINED ENV{DEVELOPER_DIR} AND IS_DIRECTORY "$ENV{DEVELOPER_DIR}")
        set(DEVELOPER_DIR "$ENV{DEVELOPER_DIR}")
    elseif(DEFINED ENV{XCODE_PATH} AND IS_DIRECTORY "$ENV{XCODE_PATH}")
        set(DEVELOPER_DIR "$ENV{XCODE_PATH}")
    elseif(EXISTS "/Applications/Xcode.app/Contents/Developer")
        set(DEVELOPER_DIR "/Applications/Xcode.app/Contents/Developer")
    endif()
endif()
if(DEFINED DEVELOPER_DIR)
    message(STATUS "Xcode (DEVELOPER_DIR): ${DEVELOPER_DIR}")
endif()

# ── Defaults (override from command line as needed) ───────────────────────────

# Target platform — "macOS" or "iOS". The drivers set CPGE_APPLE_PLATFORM;
# a hand configure defaults to macOS (the machine in front of you).
if(NOT DEFINED CPGE_APPLE_PLATFORM)
    set(CPGE_APPLE_PLATFORM "macOS")
endif()

# System name: Darwin for macOS, iOS for iOS. (iOS-first ordering matters
# in the engine code — PLATFORM_IOS is tested before PLATFORM_MACOS —
# but here it is just the CMake system name for the target.)
if(CPGE_APPLE_PLATFORM STREQUAL "iOS")
    if(NOT DEFINED CMAKE_SYSTEM_NAME)
        set(CMAKE_SYSTEM_NAME "iOS")
    endif()
else()
    if(NOT DEFINED CMAKE_SYSTEM_NAME)
        set(CMAKE_SYSTEM_NAME "Darwin")
    endif()
endif()

# SDK: macosx / iphoneos / iphonesimulator. CPGE_IOS_TARGET ("device" or
# "simulator", set by the iOS driver) selects the iOS SDK.
if(NOT DEFINED CMAKE_OSX_SYSROOT)
    if(CPGE_APPLE_PLATFORM STREQUAL "iOS")
        if(DEFINED CPGE_IOS_TARGET AND CPGE_IOS_TARGET STREQUAL "simulator")
            set(CMAKE_OSX_SYSROOT "iphonesimulator")
        else()
            set(CMAKE_OSX_SYSROOT "iphoneos")
        endif()
    else()
        set(CMAKE_OSX_SYSROOT "macosx")
    endif()
endif()

# Deployment floor — macOS 12 / iOS 15 first (see the header comment).
# TO UPDATE: change these two variables AND the matching values in
# Metal/CMakeLists.txt and the two drivers (all three, by hand).
if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    if(CPGE_APPLE_PLATFORM STREQUAL "iOS")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0")
    else()
        set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0")
    endif()
endif()

# Architecture: arm64 (Apple Silicon) by default; x86_64 only for legacy
# Intel Macs (design §3.3 — per-arch builds, no universal binary by
# default; Rosetta 2 is a test fallback, never the shipped config).
if(NOT DEFINED CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
endif()

message(STATUS "Apple platform : ${CPGE_APPLE_PLATFORM}")
message(STATUS "System name    : ${CMAKE_SYSTEM_NAME}")
message(STATUS "SDK (sysroot)  : ${CMAKE_OSX_SYSROOT}")
message(STATUS "Deploy target  : ${CMAKE_OSX_DEPLOYMENT_TARGET}")
message(STATUS "Architectures  : ${CMAKE_OSX_ARCHITECTURES}")

# Delegate to CMake's built-in Apple support (there is no vendor toolchain
# file to include — the SDK ships inside Xcode).
