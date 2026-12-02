#!/usr/bin/env bash
# cmake-build-macos.sh  [debug|release] [-clean] [-warnings] [-install] [-no-install]
#   config : debug | release  (default: debug)
#
# Options (any position):
#   -clean      fresh compile (wipe the build tree first)
#   -warnings  show compiler warnings (off by default — builds are quiet)
#   -install    offer/install the .app without prompting (see step 5)
#   -no-install skip the install/run prompt entirely (wins over -install)
#
# Examples:
#   ./Metal/cmake-build-macos.sh
#   ./Metal/cmake-build-macos.sh release
#   ./Metal/cmake-build-macos.sh release -clean
#   ./Metal/cmake-build-macos.sh debug -warnings
#
# This driver mirrors Linux/cmake-build.sh in shape. It only runs on macOS
# (Xcode + the macOS SDK are required — there is no cross-compile path here;
# the Linux osxcross route is Metal/check_linux_host.sh, a design proposal).
#
# Deployment floor (decision taken on Daniel's behalf, 2 Dec 2026 — Daniel
# can overturn it at review): macOS 12 / iOS 15 first, non-MTL4 APIs only.
# MTL4 (Metal 4) implies macOS 26 / iOS 26+ and drops Intel Macs in practice
# (design §10 item 7). The floor lives in MACOSX_DEPLOYMENT_TARGET below
# and in Metal/toolchain-apple.cmake and Metal/CMakeLists.txt — the three
# must be kept in sync by hand (the Android minSdk-26 vs android-24 drift
# trap, design §10 item 7).
#
# On success the built .app is installed into the project root (like
# install_to_root() in cmake-build.sh), so it runs from the root where
# Assets/ lives.
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# Every dependency this script knows about, with its pinned version, where
# to get it, where in this script it is used, and exactly what to change
# when it moves. (Full detail lives in Metal/check_metal_deps.sh, which
# owns the dep-check; this section covers what THIS driver itself needs.)
# ───────────────────────────────────────────────────────────────────────────
# 1. Xcode 26.x (HARD) — see Metal/check_metal_deps.sh dependency 1.
#    Used in        : check_metal_deps (step 0, before CMake) — this driver
#                     never calls Xcode directly.
#    TO UPDATE      : bump XCODE_MIN_MAJOR in Metal/check_metal_deps.sh.
# 2. CMake >= 3.20 (HARD) — see Metal/check_metal_deps.sh dependency 3.
#    Used in        : CMAKE_EXE below; the configure + build invocations.
#    TO UPDATE      : bump CMAKE_MIN_VERSION / CMAKE_DMG_URL in
#                     Metal/check_metal_deps.sh.
# 3. macOS SDK (HARD — ships inside Xcode; CMAKE_OSX_SYSROOT=macosx)
#    Pinned version : ships inside Xcode 26 (macOS 26 SDK; deployment
#                     floor is macOS 12.0 — MACOSX_DEPLOYMENT_TARGET below)
#    Download URL   : none — the SDK ships inside Xcode.
#    Used in        : the cmake configure line (CMAKE_OSX_SYSROOT,
#                     CMAKE_OSX_DEPLOYMENT_TARGET).
#    TO UPDATE      : to move the floor, change MACOSX_DEPLOYMENT_TARGET
#                     below AND in Metal/toolchain-apple.cmake AND in
#                     Metal/CMakeLists.txt (all three, by hand).
# 4. Metal compiler `metal` / `metallib` (HARD — ships in Xcode)
#    Used in        : Metal/CMakeLists.txt shader step (not this driver).
#    TO UPDATE      : see Metal/check_metal_deps.sh dependency 4.
# 5. rsync (SOFT — asset sync into the .app; checked by check_metal_deps)
#    TO UPDATE      : see Metal/check_metal_deps.sh dependency 7.
# ═══════════════════════════════════════════════════════════════════════════

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
CMAKE_EXE="${CMAKE_EXE:-cmake}"

# Deployment floor — macOS 12 first (see the header comment). Keep in sync
# with Metal/toolchain-apple.cmake and Metal/CMakeLists.txt by hand.
MACOSX_DEPLOYMENT_TARGET="12.0"
# Architecture: arm64 (Apple Silicon) by default; x86_64 only for legacy
# Intel Macs (design §3.3 — per-arch builds, no universal binary by
# default; Rosetta 2 is a test fallback, never the shipped config).
# Override: CPGE_OSX_ARCH=x86_64 ./Metal/cmake-build-macos.sh release
OSX_ARCH="${CPGE_OSX_ARCH:-arm64}"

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

# --- Help ---
show_help() {
    local me
    me="$(basename "$0")"
    cat <<EOF

${me} - configure and build the engine for macOS (Metal) with CMake

Usage:
  ${me} [debug|release] [-clean] [-warnings] [-install] [-no-install]

Config (first argument):
  debug     Debug build   (default when omitted)
  release   Release build

Options (any position):
  -clean    Deletes the build tree (Metal/build/macos/<Config>) first.
  -warnings
            Shows compiler warnings. Builds are quiet by default.
  -install  Install/run the .app without prompting (see step 5).
  -no-install
            Skips the install/run prompt entirely. Wins over -install.

What a build does:
  0. Checks every dependency the build needs (Xcode, Command Line Tools,
     metal/metallib, CMake >= 3.20, rsync) and downloads any that can be
     downloaded — asking where to install before choosing any path.
     Xcode itself cannot be script-downloaded: the check prints the exact
     install steps and asks for the path once installed. Runs before
     building, for debug and release alike.
  1. Configures with Metal/CMakeLists.txt into Metal/build/macos/<Config>.
  2. Builds with cmake --build --parallel.
  3. On success, installs the built .app into the project root, so it
     runs from the root where Assets/ lives.
  4. On a clean release build only (-clean AND release), resets the high
     scores and their recordings (bash Linux/reset.sh). A failed reset
     stops the build.
  5. Offers to install the .app (copy to /Applications) or run it in
     place. Interactive builds only; non-interactive runs skip with a
     note. Decline / failed install never fails the build.

Environment:
  CMAKE_EXE               Path to the cmake binary (default: cmake on PATH).
  XCODE_PATH              Developer dir if Xcode lives outside /Applications.
  CPGE_OSX_ARCH           Target arch: arm64 (default) or x86_64.
  CPGE_BUNDLE_ID         Bundle identifier (default: com.ultimanium.cpge).
  DEVELOPMENT_TEAM        Apple Developer Team ID (signed builds).

Deployment floor: macOS ${MACOSX_DEPLOYMENT_TARGET} (non-MTL4 APIs first).
This script only runs on macOS — it refuses to run anywhere else.

Examples:
  ${me}
  ${me} release
  ${me} release -clean
  ${me} debug -warnings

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
    echo "ERROR: cmake-build-macos.sh only runs on macOS (Xcode + the macOS SDK are required)."
    echo "  This machine reports: $(uname -s)"
    echo "  Windows: use Metal/cmake-build-metal.bat (shader + syntax workstation — it cannot"
    echo "  link, sign, run or install a Metal binary)."
    echo "  Linux: see Metal/check_linux_host.sh (design proposal — osxcross cross-compile,"
    echo "  no .metallib, no signing, no running)."
    exit 1
fi

# --- Config ---
CONFIG="Debug"
case "${ARG1,,}" in
    release) CONFIG="Release" ;;
    debug|"") CONFIG="Debug" ;;
    *)
        echo "ERROR: Unknown config '${ARG1}' — use debug or release"
        exit 1
        ;;
esac

# --- Dependency check (before building, for debug AND release) -----------
# Source the shared check (same pattern as the Android driver sourcing its
# dep-check). A missing required dependency that cannot be obtained stops
# the build here, before CMake runs.
# shellcheck source=check_metal_deps.sh
source "${SCRIPT_DIR}/check_metal_deps.sh"
check_metal_deps macos || exit 1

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

# --- Build ---
BUILD_DIR="${SCRIPT_DIR}/build/macos/${CONFIG}"
# -clean: wipe this build tree so the compile below starts completely fresh.
if [[ -n "${CLEAN_BUILD}" && -d "${BUILD_DIR}" ]]; then
    echo "-clean: removing ${BUILD_DIR} ..."
    rm -rf "${BUILD_DIR}"
    if [[ -d "${BUILD_DIR}" ]]; then echo "ERROR: Could not remove ${BUILD_DIR}"; exit 1; fi
fi
mkdir -p "${BUILD_DIR}"

echo ""
echo "Building: OS=macOS  Renderer=METAL  GameName=${GAME_NAME_VAL}  Config=${CONFIG}  Arch=${OSX_ARCH}  Dir=${BUILD_DIR}"
echo ""

"${CMAKE_EXE}" \
    -S "${SCRIPT_DIR}" \
    -B "${BUILD_DIR}" \
    -DCMAKE_TOOLCHAIN_FILE="${SCRIPT_DIR}/toolchain-apple.cmake" \
    -DCPGE_APPLE_PLATFORM=macOS \
    -DRENDERER:STRING="METAL" \
    -DGAME_NAME:STRING="${GAME_NAME_VAL}" \
    -DCMAKE_BUILD_TYPE="${CONFIG}" \
    -DCMAKE_OSX_SYSROOT=macosx \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET}" \
    -DCMAKE_OSX_ARCHITECTURES="${OSX_ARCH}" \
    "${CMAKE_CXX_FLAGS_ARG}"

"${CMAKE_EXE}" --build "${BUILD_DIR}" --parallel "$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

echo ""
echo "Build succeeded: METAL macOS ${CONFIG} -- $(date)"

# --- Install to project root (mirrors install_to_root in cmake-build.sh) ---
# The .app bundle is copied to the project root so it runs from the root
# where Assets/ and the other runtime folders live.
APP_NAME="Metal${GAME_NAME_VAL}.app"
BUILT_APP="${BUILD_DIR}/${APP_NAME}"
if [[ -d "${BUILT_APP}" ]]; then
    rm -rf "${PROJECT_ROOT}/${APP_NAME}"
    cp -R "${BUILT_APP}" "${PROJECT_ROOT}/${APP_NAME}" || { echo "ERROR: could not install ${BUILT_APP} to the project root"; exit 1; }
    echo "Installed: ${PROJECT_ROOT}/${APP_NAME}"
else
    echo "WARNING: expected .app bundle not found, skipping install: ${BUILT_APP}"
fi

# --- Reset high scores + recordings (clean release builds only) --------
# Same rule as the Linux driver: only when BOTH -clean and release were
# requested. A failed reset stops the build — a clean release must never
# ship with stale scores. reset.sh is called through bash on purpose:
# the GitHub push tool does not preserve file modes, so a pulled
# reset.sh may be mode 644 — bash runs it either way.
if [[ "${CONFIG}" == "Release" && -n "${CLEAN_BUILD}" ]]; then
    echo "Resetting high scores and recordings for a fresh start (clean release build)..."
    bash "${PROJECT_ROOT}/Linux/reset.sh" || { echo "ERROR: reset failed (Linux/reset.sh) — the build is stopped so a clean release never ships with stale scores."; exit 1; }
fi

# --- Install / run on success (mirrors the Android install-to-device flow) ---
# After a successful build, an interactive build offers to install the .app
# (copy to /Applications) or run it in place. Flags: -install installs
# without prompting; -no-install skips the prompt entirely (-no-install
# wins when both are given). Non-interactive runs skip with a note.
# Decline / failed install NEVER fails the build.
maybe_install_or_run_app() {  # maybe_install_or_run_app <app-path>
    local _app="$1" _answer=""
    if [[ -n "${NO_INSTALL:-}" ]]; then
        echo "NOTE: install/run skipped (-no-install)."
        return 0
    fi
    if [[ ! -d "$_app" ]]; then
        echo "NOTE: .app bundle not found at ${_app} — skipping install/run."
        return 0
    fi
    if [[ -n "${INSTALL_APP:-}" ]]; then
        _answer="install"
    else
        if [[ ! -t 0 ]]; then
            echo "NOTE: not a terminal — skipping install/run. To run by hand: open \"${_app}\""
            return 0
        fi
        echo "Built: ${_app}"
        if ! read -t 60 -r -p "Install to /Applications, run in place, or skip? [i = install, r = run, n = skip] " _answer; then
            echo "NOTE: no answer — skipping install/run. To run by hand: open \"${_app}\""
            return 0
        fi
        case "${_answer,,}" in
            i|install) _answer="install" ;;
            r|run|"")  _answer="run" ;;
            n|no)      echo "NOTE: install/run declined — to run by hand: open \"${_app}\""; return 0 ;;
            *)         echo "NOTE: '${_answer}' is not i/r/n — skipping install/run. To run by hand: open \"${_app}\""; return 0 ;;
        esac
    fi
    case "$_answer" in
        install)
            if ditto "$_app" "/Applications/$(basename "$_app")" 2>/dev/null; then
                echo "Installed to /Applications/$(basename "$_app")"
            else
                echo "NOTE: could not install to /Applications (permissions?) — the build still succeeded. Install by hand with: ditto \"${_app}\" \"/Applications/$(basename "$_app")\""
            fi
            return 0
            ;;
        run)
            if open "$_app" 2>/dev/null; then
                echo "Launched: ${_app}"
            else
                echo "NOTE: could not launch ${_app} — the build still succeeded. Run by hand with: open \"${_app}\""
            fi
            return 0
            ;;
    esac
    return 0
}

maybe_install_or_run_app "${PROJECT_ROOT}/${APP_NAME}" || true
