#!/usr/bin/env bash
# cmake-build-ios.sh  <device|simulator> [debug|release] [-clean] [-warnings] [-install] [-no-install]
#   target : device | simulator
#   config : debug | release  (default: debug)
#
# Options (any position):
#   -clean      fresh compile (wipe the build tree first)
#   -warnings  show compiler warnings (off by default — builds are quiet)
#   -install    install on a device/simulator without prompting (see step 5)
#   -no-install skip the install prompt entirely (wins over -install)
#
# Examples:
#   ./Metal/cmake-build-ios.sh simulator
#   ./Metal/cmake-build-ios.sh simulator release
#   ./Metal/cmake-build-ios.sh device release -clean
#   ./Metal/cmake-build-ios.sh device debug -warnings
#
# This driver mirrors Linux/cmake-build.sh in shape. It only runs on macOS
# (Xcode + the iOS SDK are required). A physical device needs a Mac +
# pairing + trust; the simulator needs a Mac only.
#
# Deployment floor (decision taken on Daniel's behalf, 2 Dec 2026 — Daniel
# can overturn it at review): macOS 12 / iOS 15 first, non-MTL4 APIs only.
# MTL4 (Metal 4) implies macOS 26 / iOS 26+ (design §10 item 7). The floor
# lives in IPHONEOS_DEPLOYMENT_TARGET below and in
# Metal/toolchain-apple.cmake and Metal/CMakeLists.txt — the three must be
# kept in sync by hand (the Android minSdk-26 vs android-24 drift trap).
#
# Signing modes (design risk R7 — two explicitly labelled modes):
#   unsigned local build — simulator, or a device build with free
#     provisioning if the user sets it up (DEVELOPMENT_TEAM unset, Xcode
#     manages signing). A signing step must never run (or fail) on a
#     Windows/Linux host — this driver refuses to run anywhere but macOS.
#   signed/distribution build — identity + provisioning profile supplied
#     by the user via DEVELOPMENT_TEAM / CODE_SIGN_IDENTITY. TestFlight /
#     App Store Connect is the distribution route, not this script.
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# Every dependency this script knows about, with its pinned version, where
# to get it, where in this script it is used, and exactly what to change
# when it moves. (Full detail lives in Metal/check_metal_deps.sh, which
# owns the dep-check; this section covers what THIS driver itself needs.)
# ───────────────────────────────────────────────────────────────────────────
# 1. Xcode 26.x (HARD) — see Metal/check_metal_deps.sh dependency 1.
#    Used in        : check_metal_deps (step 0, before CMake).
#    TO UPDATE      : bump XCODE_MIN_MAJOR in Metal/check_metal_deps.sh.
# 2. CMake >= 3.20 (HARD) — see Metal/check_metal_deps.sh dependency 3.
#    Used in        : CMAKE_EXE below; the configure + build invocations.
#    TO UPDATE      : bump CMAKE_MIN_VERSION / CMAKE_DMG_URL in
#                     Metal/check_metal_deps.sh.
# 3. iOS SDK (HARD — ships inside Xcode; CMAKE_OSX_SYSROOT=iphoneos or
#    iphonesimulator; deployment floor iOS 15.0)
#    Pinned version : ships inside Xcode 26 (iOS 26 SDK)
#    Download URL   : none — Xcode → Settings → Platforms.
#    Used in        : the cmake configure line (CMAKE_OSX_SYSROOT,
#                     CMAKE_OSX_DEPLOYMENT_TARGET).
#    TO UPDATE      : to move the floor, change IPHONEOS_DEPLOYMENT_TARGET
#                     below AND in Metal/toolchain-apple.cmake AND in
#                     Metal/CMakeLists.txt (all three, by hand).
# 4. Metal compiler `metal` / `metallib` (HARD — ships in Xcode)
#    Used in        : Metal/CMakeLists.txt shader step (not this driver).
#    TO UPDATE      : see Metal/check_metal_deps.sh dependency 4.
# 5. rsync (asset sync into the .app bundle; checked by check_metal_deps)
#    Used in        : Metal/CMakeLists.txt POST_BUILD asset copy (rsync is
#                     the Android Assets-sync pattern; the CMake step uses
#                     cmake -E copy_directory so it works without rsync).
#    TO UPDATE      : see Metal/check_metal_deps.sh dependency 7.
# 6. xcrun devicectl (Xcode 15+) — iOS device install (step 5)
#    Pinned version : ships inside Xcode 26 (devicectl arrived in Xcode 15)
#    Download URL   : none — ships inside Xcode.
#    Used in        : maybe_install_ios_app() below
#                     (`xcrun devicectl list devices`,
#                      `xcrun devicectl device install app`).
#    TO UPDATE      : if Apple renames the devicectl subcommands, change
#                     them in maybe_install_ios_app() below.
# 7. ios-deploy (SOFT — fallback iOS device installer)
#    Pinned version : latest from npm (no pin — `npm install -g ios-deploy`)
#    Download URL   : https://www.npmjs.com/package/ios-deploy
#    Used in        : maybe_install_ios_app() below (only if devicectl fails
#                     or is missing).
#    TO UPDATE      : if the npm install command changes, change the
#                     printed fix line in maybe_install_ios_app() below.
# 8. xcrun simctl — simulator install (step 5)
#    Pinned version : ships inside Xcode 26
#    Download URL   : none — ships inside Xcode.
#    Used in        : maybe_install_ios_app() below
#                     (`xcrun simctl install booted <app>`).
#    TO UPDATE      : if Apple renames the simctl subcommand, change it in
#                     maybe_install_ios_app() below.
# ═══════════════════════════════════════════════════════════════════════════

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
CMAKE_EXE="${CMAKE_EXE:-cmake}"

# Deployment floor — iOS 15 first (see the header comment). Keep in sync
# with Metal/toolchain-apple.cmake and Metal/CMakeLists.txt by hand.
IPHONEOS_DEPLOYMENT_TARGET="15.0"
# Bundle identifier for the .app (override: CPGE_BUNDLE_ID=com.example.cpge).
BUNDLE_ID="${CPGE_BUNDLE_ID:-com.ultimanium.cpge}"
# Architecture: arm64 for devices and Apple Silicon simulators; the
# simulator on an Intel Mac needs x86_64 (override: CPGE_IOS_ARCH=x86_64).
IOS_ARCH="${CPGE_IOS_ARCH:-arm64}"

# --- Argument parsing (same shape as Linux/cmake-build.sh) ---
CLEAN_BUILD=""
SHOW_WARNINGS=""
INSTALL_APP=""
NO_INSTALL=""
POSARGS=()
for a in "$@"; do
    case "${a,,}" in
        -clean) CLEAN_BUILD=1 ;;
        -warnings) SHOW_WARNINGS=1 ;;
        -install) INSTALL_APP=1 ;;
        -no-install) NO_INSTALL=1 ;;
        *) POSARGS+=("$a") ;;
    esac
done
ARG1="${POSARGS[0]:-}"
ARG2="${POSARGS[1]:-}"

# --- Help ---
show_help() {
    local me
    me="$(basename "$0")"
    cat <<EOF

${me} - configure and build the engine for iOS (Metal) with CMake

Usage:
  ${me} <device|simulator> [debug|release] [-clean] [-warnings] [-install] [-no-install]

Target (first argument, required):
  device      Physical iPhone/iPad (iphoneos SDK; signing identity needed
              for a signed build — see DEVELOPMENT_TEAM below)
  simulator   iOS Simulator on this Mac (iphonesimulator SDK; unsigned)

Config (second argument):
  debug     Debug build   (default when omitted)
  release   Release build

Options (any position):
  -clean    Deletes the build tree (Metal/build/ios-<target>/<Config>) first.
  -warnings
            Shows compiler warnings. Builds are quiet by default.
  -install  Install on a device/simulator without prompting (see step 5).
  -no-install
            Skips the install prompt entirely. Wins over -install.

What a build does:
  0. Checks every dependency the build needs (Xcode, Command Line Tools,
     metal/metallib, CMake >= 3.20, iOS SDK, signing identity for device
     builds, rsync) and downloads any that can be downloaded — asking
     where to install before choosing any path. Xcode itself cannot be
     script-downloaded: the check prints the exact install steps and asks
     for the path once installed. Runs before building, for debug and
     release alike.
  1. Configures with Metal/CMakeLists.txt into
     Metal/build/ios-<device|simulator>/<Config>.
  2. Builds with cmake --build --parallel.
  3. On success, the .app bundle is staged at
     Metal/build/ios-<target>/<Config>/<app>. Assets are synced into the
     bundle (mirroring the Android Assets/ sync, rsync -a --delete
     --exclude AIHistory).
  4. On a clean release build only (-clean AND release), resets the high
     scores and their recordings (bash Linux/reset.sh). A failed reset
     stops the build.
  5. Offers to install the .app: device via
     'xcrun devicectl device install app' (Xcode 15+), ios-deploy as
     fallback; simulator via 'xcrun simctl install booted'. Devices are
     listed from 'xcrun devicectl list devices' and picked by number.
     Interactive builds only; non-interactive runs skip with a note.
     Decline / no devices / missing tool / failed install NEVER fails
     the build.

Environment:
  CMAKE_EXE               Path to the cmake binary (default: cmake on PATH).
  XCODE_PATH              Developer dir if Xcode lives outside /Applications.
  CPGE_BUNDLE_ID          Bundle identifier (default: ${BUNDLE_ID}).
  DEVELOPMENT_TEAM        Apple Developer Team ID (device builds).
  CODE_SIGN_IDENTITY      Signing identity (device builds; default: Apple Development).
  CPGE_IOS_ARCH           Target arch: arm64 (default) or x86_64.

Signing modes: unsigned local build (simulator, or device with free
provisioning) vs signed/distribution build (identity + provisioning
supplied by the user). TestFlight / App Store Connect for distribution.
Deployment floor: iOS ${IPHONEOS_DEPLOYMENT_TARGET} (non-MTL4 APIs first).
This script only runs on macOS — it refuses to run anywhere else.

Examples:
  ${me} simulator
  ${me} simulator release
  ${me} device release -clean
  ${me} device debug -warnings

EOF
}

for _a in "$@"; do
    case "${_a,,}" in
        help|-h|--help|-help)
            show_help
            exit 0
            ;;
    esac
done

# --- Host gate: macOS only ---
if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "ERROR: cmake-build-ios.sh only runs on macOS (Xcode + the iOS SDK are required)."
    echo "  This machine reports: $(uname -s)"
    echo "  A signing step must never run (or fail) on a Windows/Linux host."
    exit 1
fi

# --- Target ---
TARGET=""
SYSROOT=""
case "${ARG1,,}" in
    device)
        TARGET="device"
        SYSROOT="iphoneos"
        ;;
    simulator)
        TARGET="simulator"
        SYSROOT="iphonesimulator"
        ;;
    *)
        echo "ERROR: Unknown iOS target '${ARG1}' — use device or simulator"
        echo "Usage: $(basename "$0") <device|simulator> [debug|release] [-clean] [-warnings] [-install] [-no-install]"
        exit 1
        ;;
esac

# --- Config ---
CONFIG="Debug"
case "${ARG2,,}" in
    release) CONFIG="Release" ;;
    debug|"") CONFIG="Debug" ;;
    *)
        echo "ERROR: Unknown config '${ARG2}' — use debug or release"
        exit 1
        ;;
esac

# --- Dependency check (before building, for debug AND release) -----------
# shellcheck source=check_metal_deps.sh
source "${SCRIPT_DIR}/check_metal_deps.sh"
if [[ "${TARGET}" == "device" ]]; then
    check_metal_deps ios-device || exit 1
else
    check_metal_deps ios-simulator || exit 1
fi

# --- Extract GAME_NAME from Includes.h (same as Linux/cmake-build.sh) ---
GAME_NAME_VAL=$(sed -n 's/^#define GAME_NAME[[:space:]]*"\([^"]*\)".*/\1/p' "${PROJECT_ROOT}/Includes.h" | head -1)
if [[ -z "${GAME_NAME_VAL}" ]]; then
    echo "WARNING: Could not extract GAME_NAME from Includes.h -- defaulting to UNKNOWN"
    GAME_NAME_VAL="UNKNOWN"
fi

# --- Warnings ---
if [[ -n "${SHOW_WARNINGS}" ]]; then
    CMAKE_CXX_FLAGS_ARG="-DCMAKE_CXX_FLAGS=${CXXFLAGS:-}"
else
    CMAKE_CXX_FLAGS_ARG="-DCMAKE_CXX_FLAGS=${CXXFLAGS:+$CXXFLAGS }-w"
fi

# --- Signing arguments (device builds only; simulator builds are unsigned) ---
SIGN_ARGS=()
if [[ "${TARGET}" == "device" ]]; then
    if [[ -n "${DEVELOPMENT_TEAM:-}" ]]; then
        SIGN_ARGS+=("-DDEVELOPMENT_TEAM=${DEVELOPMENT_TEAM}")
    fi
    if [[ -n "${CODE_SIGN_IDENTITY:-}" ]]; then
        SIGN_ARGS+=("-DCODE_SIGN_IDENTITY=${CODE_SIGN_IDENTITY}")
    fi
fi

# --- Build ---
BUILD_DIR="${SCRIPT_DIR}/build/ios-${TARGET}/${CONFIG}"
# -clean: wipe this build tree so the compile below starts completely fresh.
if [[ -n "${CLEAN_BUILD}" && -d "${BUILD_DIR}" ]]; then
    echo "-clean: removing ${BUILD_DIR} ..."
    rm -rf "${BUILD_DIR}"
    if [[ -d "${BUILD_DIR}" ]]; then echo "ERROR: Could not remove ${BUILD_DIR}"; exit 1; fi
fi
mkdir -p "${BUILD_DIR}"

echo ""
echo "Building: OS=iOS (${TARGET})  Renderer=METAL  GameName=${GAME_NAME_VAL}  Config=${CONFIG}  Arch=${IOS_ARCH}  Dir=${BUILD_DIR}"
echo ""

"${CMAKE_EXE}" \
    -S "${SCRIPT_DIR}" \
    -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${SCRIPT_DIR}/toolchain-apple.cmake" \
    -DCPGE_APPLE_PLATFORM=iOS \
    -DCPGE_IOS_TARGET="${TARGET}" \
    -DRENDERER:STRING="METAL" \
    -DGAME_NAME:STRING="${GAME_NAME_VAL}" \
    -DCMAKE_BUILD_TYPE="${CONFIG}" \
    -DCMAKE_OSX_SYSROOT="${SYSROOT}" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="${IPHONEOS_DEPLOYMENT_TARGET}" \
    -DCMAKE_OSX_ARCHITECTURES="${IOS_ARCH}" \
    -DCPGE_BUNDLE_ID="${BUNDLE_ID}" \
    "${SIGN_ARGS[@]}" \
    "${CMAKE_CXX_FLAGS_ARG}"

"${CMAKE_EXE}" --build "${BUILD_DIR}" --parallel "$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

echo ""
echo "Build succeeded: METAL iOS ${TARGET} ${CONFIG} -- $(date)"

APP_NAME="Metal${GAME_NAME_VAL}.app"
BUILT_APP="${BUILD_DIR}/${APP_NAME}"
if [[ -d "${BUILT_APP}" ]]; then
    echo "Built: ${BUILT_APP}"
else
    echo "WARNING: expected .app bundle not found: ${BUILT_APP}"
fi

# --- Reset high scores + recordings (clean release builds only) --------
# Same rule as the Linux driver: only when BOTH -clean and release were
# requested. A failed reset stops the build. reset.sh is called through
# bash on purpose (GitHub push does not preserve file modes).
if [[ "${CONFIG}" == "Release" && -n "${CLEAN_BUILD}" ]]; then
    echo "Resetting high scores and recordings for a fresh start (clean release build)..."
    bash "${PROJECT_ROOT}/Linux/reset.sh" || { echo "ERROR: reset failed (Linux/reset.sh) — the build is stopped so a clean release never ships with stale scores."; exit 1; }
fi

# --- Install on device / simulator (mirrors the Android install flow) ---
# After a successful build, an interactive build offers to install the .app
# on a device (devices listed from `xcrun devicectl list devices`, picked
# by number; `xcrun devicectl device install app --device <UDID> <app>`;
# ios-deploy as fallback) or on the simulator
# (`xcrun simctl install booted <app>`). Flags: -install installs without
# prompting; -no-install skips the prompt entirely (-no-install wins).
# Non-interactive runs skip with a note. Decline / no devices / missing
# tool / failed install NEVER fails the build.
maybe_install_ios_app() {  # maybe_install_ios_app <app-path> <device|simulator>
    local _app="$1" _target="$2" _answer="" _list="" _count=0 _picked=0
    local -a _udids=() _names=()
    local _i _udid _name

    if [[ -n "${NO_INSTALL:-}" ]]; then
        echo "NOTE: device install skipped (-no-install)."
        return 0
    fi
    if [[ ! -d "$_app" ]]; then
        echo "NOTE: .app bundle not found at ${_app} — skipping device install."
        return 0
    fi

    if [[ "$_target" == "simulator" ]]; then
        # --- Simulator: no device list, install on the booted simulator. ---
        if ! command -v xcrun &>/dev/null; then
            echo "NOTE: xcrun not found — cannot install on the simulator. Install by hand with: xcrun simctl install booted ${_app}"
            return 0
        fi
        if [[ -n "${INSTALL_APP:-}" ]]; then
            _answer="y"
        else
            if [[ ! -t 0 ]]; then
                echo "NOTE: not a terminal — skipping simulator install. To install by hand: xcrun simctl install booted ${_app}"
                return 0
            fi
            if ! read -t 60 -r -p "Install ${_app} on the booted simulator? [y/n] " _answer; then
                echo "NOTE: no answer — skipping simulator install. To install by hand: xcrun simctl install booted ${_app}"
                return 0
            fi
            case "${_answer,,}" in
                y|yes|"") : ;;
                *) echo "NOTE: simulator install declined — to install by hand: xcrun simctl install booted ${_app}"; return 0 ;;
            esac
        fi
        if xcrun simctl install booted "$_app" 2>/dev/null; then
            echo "Installed on the booted simulator: ${_app}"
        else
            echo "NOTE: simulator install failed (is a simulator booted? run: xcrun simctl list devices). The build still succeeded — install by hand with: xcrun simctl install booted ${_app}"
        fi
        return 0
    fi

    # --- Device: list devices from devicectl, pick by number. ---
    if ! command -v xcrun &>/dev/null; then
        echo "NOTE: xcrun not found — cannot list/install on a device. Install by hand with: xcrun devicectl device install app --device <UDID> ${_app}"
        return 0
    fi
    # devicectl list devices (Xcode 15+). The JSON output is parsed with
    # python3 (ships on macOS) when present; otherwise the plain-text
    # listing is used. Either way a parse failure is "no devices", never
    # a build failure.
    if command -v python3 &>/dev/null; then
        _list="$(xcrun devicectl list devices --json-output /tmp/cpge-devicectl.json 2>/dev/null && python3 -c "
import json, sys
try:
    d = json.load(open('/tmp/cpge-devicectl.json'))
    for dev in d.get('result', {}).get('devices', []):
        print(dev.get('identifier', '') + '\t' + dev.get('deviceProperties', {}).get('name', 'unknown'))
except Exception:
    pass
" 2>/dev/null || true)"
    else
        _list="$(xcrun devicectl list devices 2>/dev/null | grep -E '^[0-9A-F-]{25,}' | awk '{print $1 "\t" $2}' || true)"
    fi
    if [[ -z "$_list" ]]; then
        echo "NOTE: no usable devices found (xcrun devicectl list devices shows none) — install manually with: xcrun devicectl device install app --device <UDID> ${_app}"
        return 0
    fi
    while IFS=$'\t' read -r _udid _name; do
        [[ -z "$_udid" ]] && continue
        _udids+=("$_udid")
        _names+=("$_name")
    done <<< "$_list"
    _count="${#_udids[@]}"
    if [[ "$_count" -eq 0 ]]; then
        echo "NOTE: no usable devices found — install manually with: xcrun devicectl device install app --device <UDID> ${_app}"
        return 0
    fi

    if [[ -n "${INSTALL_APP:-}" ]]; then
        _picked=0
        if [[ "$_count" -gt 1 ]]; then
            echo "NOTE: -install with $_count devices — installing on the first: ${_udids[0]} (${_names[0]:-unknown})."
        fi
    else
        if [[ ! -t 0 ]]; then
            echo "NOTE: not a terminal — skipping device install. To install by hand: xcrun devicectl device install app --device <UDID> ${_app}"
            return 0
        fi
        echo "Devices:"
        _i=0
        while [[ "$_i" -lt "$_count" ]]; do
            echo "  [$((_i + 1))] ${_udids[$_i]} (${_names[$_i]:-unknown})"
            _i=$((_i + 1))
        done
        if ! read -t 60 -r -p "Install ${_app} on a device? [1-${_count}, n to skip] " _answer; then
            echo "NOTE: no answer — skipping device install. To install by hand: xcrun devicectl device install app --device <UDID> ${_app}"
            return 0
        fi
        case "${_answer,,}" in
            n|no|"") echo "NOTE: device install declined — to install by hand: xcrun devicectl device install app --device <UDID> ${_app}"; return 0 ;;
        esac
        if ! [[ "$_answer" =~ ^[0-9]+$ ]] || (( _answer < 1 || _answer > _count )); then
            echo "NOTE: '${_answer}' is not a device number — skipping device install. To install by hand: xcrun devicectl device install app --device <UDID> ${_app}"
            return 0
        fi
        _picked=$((_answer - 1))
    fi

    _udid="${_udids[$_picked]}"
    if xcrun devicectl device install app --device "$_udid" "$_app" 2>/dev/null; then
        echo "Installed on device ${_udid} (${_names[$_picked]:-unknown}): ${_app}"
        return 0
    fi
    echo "NOTE: devicectl install failed — trying the ios-deploy fallback."
    if command -v ios-deploy &>/dev/null; then
        if ios-deploy --bundle "$_app" --id "$_udid" 2>/dev/null; then
            echo "Installed on device ${_udid} via ios-deploy: ${_app}"
            return 0
        fi
        echo "NOTE: ios-deploy install failed too — the build still succeeded. Install by hand with: xcrun devicectl device install app --device ${_udid} ${_app}"
    else
        echo "NOTE: ios-deploy not found (install it with: npm install -g ios-deploy — see https://www.npmjs.com/package/ios-deploy). The build still succeeded — install by hand with: xcrun devicectl device install app --device ${_udid} ${_app}"
    fi
    return 0
}

maybe_install_ios_app "${BUILT_APP}" "${TARGET}" || true
