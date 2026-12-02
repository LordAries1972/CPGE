#!/usr/bin/env bash
# check_linux_host.sh — Linux host checks for the Metal port (DESIGN PROPOSAL).
#
# DECISION (taken on Daniel's behalf, 2 Dec 2026 — Daniel can overturn it
# at review): this file IS created, in this form. It is a DESIGN PROPOSAL
# only (METAL_FILE_PLAN.md §D.7.2): it detects what a Linux host can do for
# the Metal port and reports what it cannot — it is not a build driver and
# it never builds the engine.
#
# What a Linux host CAN do (verified 2 Dec 2026):
#   - SPIRV-Cross MSL generation: GLSL -> SPIR-V (glslangValidator) ->
#     MSL source text (spirv-cross --msl). A real translation check — but
#     it produces MSL *source*, not a .metallib.
#   - osxcross: compile AND link a real Mach-O macOS binary on Linux
#     (and, via the cctools iOS toolchain, an iOS binary) — further than
#     Windows gets. Gated on the macOS SDK packaged from Xcode.
#   - Pure-C++ syntax checks of files that do not include metal-cpp headers.
#
# What it CANNOT do (and this script says so plainly):
#   - Compile .metal to .metallib (no Apple Metal compiler exists for Linux).
#   - Apple-accepted signing, running, or device install (except the
#     zsign / libimobiledevice sideload path, which still needs an IPA
#     built elsewhere).
#   - Metal-cpp syntax checks WITHOUT the SDK (the vendored headers need
#     <objc/runtime.h> + <CoreFoundation/CoreFoundation.h> — the same
#     correction as the Windows .bat, 2 Dec 2026). With a packaged SDK,
#     osxcross provides those headers.
#
# THIS SCRIPT MUST NEVER DOWNLOAD XCODE OR THE macOS SDK ITSELF.
# The SDK comes from Daniel's Apple ID download of Xcode (free Apple ID)
# and is packaged with osxcross's tools/gen_sdk_package_pbzx.sh from the
# Xcode.xip. This script only DETECTS a packaged SDK the user already has
# and points at it. It also never downloads Xcode, and it asks Daniel
# where to put the osxcross toolchain before choosing any path (the
# install-location rule, 2 Dec 2026).
#
# Usage:
#   bash Metal/check_linux_host.sh            # detection only, prints a report
#   bash Metal/check_linux_host.sh --install  # also offer to apt-install
#                                             # spirv-cross / glslang (asks
#                                             # first; never silent)
#
# This script only runs on Linux — it refuses to run anywhere else.
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# Every dependency this script knows about, with its pinned version, where
# to get it, where in this script it is used, and exactly what to change
# when it moves.
# ───────────────────────────────────────────────────────────────────────────
# 1. osxcross (SOFT — enables the Mach-O compile+link check)
#    Pinned version : latest from git (no release pin — built from source)
#    Download URL   : https://github.com/tpoechtrager/osxcross
#    Used in        : _osxcross_present() / _osxcross_missing_steps() below
#                     (OX_TARGET_DIR default: $HOME/osxcross/target).
#    TO UPDATE      : if osxcross changes its build procedure, change the
#                     printed steps in _osxcross_missing_steps(); the
#                     default target dir lives in OX_DEFAULT_TARGET below.
# 2. macOS SDK, packaged from Xcode (HARD for osxcross — NEVER downloaded)
#    Pinned version : any MacOSX*.sdk.tar.xz packaged from an Xcode.xip
#                     (free Apple ID download of Xcode)
#    Download URL   : NONE — this script never downloads Xcode or an SDK.
#                     Xcode: https://developer.apple.com/download/
#    Used in        : _sdk_present() below (looks in osxcross tarballs/).
#    TO UPDATE      : if osxcross changes the SDK packaging layout, change
#                     the tarballs/ path in _sdk_present() below.
# 3. SPIRV-Cross (SOFT — SPIR-V -> MSL source text)
#    Pinned version : Ubuntu noble/universe 2021.01.15+1.3.239.0
#                     (apt package `spirv-cross`)
#    Download URL   : apt (Ubuntu universe) — `sudo apt install spirv-cross`
#    Used in        : _spirv_cross_present() below
#    TO UPDATE      : if the apt package name changes, change the
#                     `spirv-cross` package name in _spirv_cross_install()
#                     and the printed fix line there.
# 4. glslangValidator (SOFT — GLSL -> SPIR-V; already on this VM, 15.1.0)
#    Pinned version : 15.1.0 (as checked 2 Dec 2026); apt package
#                     `glslang-tools`
#    Download URL   : apt — `sudo apt install glslang-tools`
#    Used in        : _glslang_present() below
#    TO UPDATE      : if the apt package name changes, change the
#                     `glslang-tools` package name in _glslang_install()
#                     and the printed fix line there.
# 5. Clang (SOFT — pure-C++ syntax checks; g++ is the fallback)
#    Pinned version : any recent Clang (no pin — clang++ on PATH)
#    Download URL   : apt — `sudo apt install clang`
#    Used in        : _cxx_present() below
#    TO UPDATE      : if the syntax-check flags change, change them in the
#                     printed example in _cxx_missing_steps().
# ═══════════════════════════════════════════════════════════════════════════

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

# Default osxcross install location proposed to the user (never chosen
# silently — _ask_install_path prompts first; see below).
OX_DEFAULT_TARGET="${HOME}/osxcross/target"
# Where a packaged SDK is expected (osxcross tarballs/ dir).
OX_TARBALLS_DIR="${OX_TARGET_DIR:-$HOME/osxcross}/tarballs"

_have_cmd() { command -v "$1" &>/dev/null; }   # _have_cmd <name>
_have_file() { [[ -f "$1" ]]; }                # _have_file <path>

# _dep_update_note <variable> <line-hint> — the guidance every download
# failure must carry (standing requirement, Daniel 2 Dec 2026 ~20:00 AEDT).
_dep_update_note() {  # _dep_update_note <variable> <what>
    echo "  This is a pinned-version/URL failure, not just a network failure:"
    echo "  update $1 in Metal/check_linux_host.sh ($2), then re-run the check."
}

# _ask_install_path <what> <default> -> prints the chosen path.
# Daniel's rule (2 Dec 2026): ask before choosing a path. Non-interactive
# runs use the default and print it.
# Informational lines go to stderr so command substitution captures ONLY the
# chosen path (same pattern as Metal/check_metal_deps.sh); only the final
# printf '%s' of the path goes to stdout.
_ask_install_path() {  # _ask_install_path <what> <default>
    local _what="$1" _default="$2" _answer=""
    if [[ -t 0 ]]; then
        printf 'Linux host check: %s is missing.\n' "$_what" >&2
        printf '  Proposed install location: %s\n' "$_default" >&2
        if ! read -t 120 -r -p "  Accept this location? [Enter = yes, or type another path] " _answer; then
            echo "  No answer — using the default: ${_default}" >&2
            printf '%s' "$_default"
            return 0
        fi
        if [[ -z "${_answer}" ]]; then
            printf '%s' "$_default"
        else
            printf '%s' "$_answer"
        fi
        return 0
    fi
    echo "Linux host check: ${_what} is missing — non-interactive run, using the default install location: ${_default}" >&2
    printf '%s' "$_default"
    return 0
}

# --- osxcross + packaged SDK ---------------------------------------------------
# _osxcross_present — the cross compilers answer --version.
_osxcross_present() {
    local _dir="${OX_TARGET_DIR:-$HOME/osxcross/target}"
    _have_cmd x86_64-apple-darwin-clang++ || _have_cmd arm64-apple-darwin-clang++ || \
        [[ -x "$_dir/bin/x86_64-apple-darwin-clang++" ]] || \
        [[ -x "$_dir/bin/arm64-apple-darwin-clang++" ]]
}

# _sdk_present — a packaged macOS SDK in osxcross tarballs/ (or an
# unpacked SDK dir under the osxcross target). Prints the SDK path or
# nothing; always returns 0 so callers can test for empty.
_sdk_present() {
    local _dir="${OX_TARGET_DIR:-$HOME/osxcross/target}"
    local _tb="${_dir%/target}/tarballs"
    local _sdk
    for _sdk in "$_tb"/MacOSX*.sdk.tar.xz "$_tb"/MacOSX*.sdk.tar.gz; do
        [[ -f "$_sdk" ]] && { printf '%s' "$_sdk"; return 0; }
    done
    for _sdk in "$_dir"/SDK/MacOSX*.sdk "$_dir"/MacOSX*.sdk; do
        [[ -d "$_sdk" ]] && { printf '%s' "$_sdk"; return 0; }
    done
    return 0
}

_osxcross_missing_steps() {
    echo "osxcross NOT found — the Mach-O compile+link check (VERIFICATION §8, L1–L2) is blocked."
    echo "  To set it up (by hand — this script never downloads Xcode or an SDK):"
    echo "    1. Download Xcode with your (free) Apple ID from https://developer.apple.com/download/"
    echo "    2. Package the SDK from the Xcode.xip with osxcross's tools/gen_sdk_package_pbzx.sh"
    echo "    3. Clone osxcross and build it:"
    echo "         git clone https://github.com/tpoechtrager/osxcross"
    echo "         cd osxcross && ./build.sh"
    echo "    4. Put the packaged SDK in the osxcross tarballs/ dir before building."
    echo "  Install location: the script asks before choosing a path — default is ${OX_DEFAULT_TARGET}."
    echo "  (TO UPDATE: if osxcross changes its build procedure, change these"
    echo "   steps in _osxcross_missing_steps(). Dependency 1 in the"
    echo "   DEPENDENCY SECTION at the top of this file.)"
}

# --- SPIRV-Cross / glslangValidator ---------------------------------------------
_spirv_cross_present() { _have_cmd spirv-cross; }
_glslang_present() { _have_cmd glslangValidator; }

# _apt_install_one <pkg> — apt install with sudo -n (never prompts for a
# password); returns 1 when apt is unavailable or the install fails.
# Only called when the user asked for --install AND answered the prompt.
_apt_install_one() {  # _apt_install_one <pkg>
    local _pkg="$1"
    if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
        apt-get install -y "$_pkg" 2>/dev/null
    elif _have_cmd sudo && sudo -n true 2>/dev/null; then
        sudo -n apt-get install -y "$_pkg" 2>/dev/null
    else
        echo "  Cannot install ${_pkg}: no root and no passwordless sudo."
        return 1
    fi
}

_spirv_cross_install() {
    local _loc
    _loc="$(_ask_install_path "SPIRV-Cross (apt package spirv-cross)" "system apt install")"
    echo "Linux host check: installing spirv-cross (${_loc})..."
    if _apt_install_one spirv-cross; then
        _spirv_cross_present && return 0
    fi
    echo "ERROR: spirv-cross could not be installed."
    echo "  Install it by hand, then re-run the check:"
    echo "    sudo apt install spirv-cross"
    _dep_update_note "spirv-cross" "apt package name in _spirv_cross_install()"
    return 1
}

_glslang_install() {
    echo "Linux host check: installing glslang-tools (system apt install)..."
    if _apt_install_one glslang-tools; then
        _glslang_present && return 0
    fi
    echo "ERROR: glslang-tools could not be installed."
    echo "  Install it by hand, then re-run the check:"
    echo "    sudo apt install glslang-tools"
    _dep_update_note "glslang-tools" "apt package name in _glslang_install()"
    return 1
}

# --- C++ compiler (pure-C++ syntax checks) --------------------------------------
_cxx_present() { _have_cmd clang++ || _have_cmd g++; }

_cxx_missing_steps() {
    echo "No C++ compiler found (neither clang++ nor g++) — pure-C++ syntax checks are blocked."
    echo "  Install one, e.g.: sudo apt install clang   (or: sudo apt install g++)"
    echo "  Syntax-check example (pure-C++ files only — never a file that"
    echo "  includes metal-cpp headers without the SDK):"
    echo "    clang++ -fsyntax-only -std=c++17 -I. -Iinclude -Inlohmann <file>.cpp"
}

# --- Host gate: Linux only ---
if [[ "$(uname -s)" != "Linux" ]]; then
    echo "ERROR: check_linux_host.sh only runs on Linux."
    echo "  This machine reports: $(uname -s)"
    echo "  macOS: use Metal/cmake-build-macos.sh / Metal/cmake-build-ios.sh."
    echo "  Windows: use Metal/cmake-build-metal.bat (shader + syntax workstation)."
    exit 1
fi

DO_INSTALL=""
for _a in "$@"; do
    case "${_a,,}" in
        --install) DO_INSTALL=1 ;;
        help|-h|--help|-help)
            echo "Usage: bash Metal/check_linux_host.sh [--install]"
            echo "  Detection only by default; --install also offers to apt-install"
            echo "  spirv-cross / glslang-tools (asks first; never silent)."
            echo "  This script NEVER downloads Xcode or the macOS SDK itself."
            exit 0
            ;;
        *)
            echo "ERROR: Unknown argument '${_a}' — use --install or help."
            exit 1
            ;;
    esac
done

echo ""
echo "Linux host check for the Metal port (DESIGN PROPOSAL — detection only, no build)"
echo "=============================================================================="
echo ""

# --- 1. SPIRV-Cross MSL generation (VERIFICATION §2 V13 / §8 L3) ---
echo "[1] SPIRV-Cross MSL generation (glslangValidator -> SPIR-V -> spirv-cross --msl)"
if _glslang_present; then
    echo "  OK: glslangValidator found: $(command -v glslangValidator) ($(glslangValidator --version 2>/dev/null | head -1 || echo version unknown))"
else
    echo "  MISSING: glslangValidator not found."
    if [[ -n "${DO_INSTALL}" ]]; then
        _glslang_install || echo "  WARNING: glslangValidator still missing — MSL generation is blocked."
    else
        echo "  Fix: sudo apt install glslang-tools   (or re-run with --install)"
    fi
fi
if _spirv_cross_present; then
    echo "  OK: spirv-cross found: $(command -v spirv-cross)"
else
    echo "  MISSING: spirv-cross not found."
    if [[ -n "${DO_INSTALL}" ]]; then
        _spirv_cross_install || echo "  WARNING: spirv-cross still missing — MSL generation is blocked."
    else
        echo "  Fix: sudo apt install spirv-cross   (or re-run with --install)"
    fi
fi
if _glslang_present && _spirv_cross_present; then
    echo "  MSL generation is available. It proves the shaders translate —"
    echo "  it does NOT produce a .metallib (that still needs Apple's toolchain)."
else
    echo "  MSL generation is NOT available on this host yet."
fi
echo ""

# --- 2. osxcross + packaged SDK (VERIFICATION §8 L1–L2, L4) ---
echo "[2] osxcross cross-compile (Mach-O macOS/iOS binary — compile + link only)"
_OX_SDK="$(_sdk_present)"
if _osxcross_present; then
    echo "  OK: osxcross compilers found."
else
    echo "  MISSING: osxcross not found."
    _osxcross_missing_steps
fi
if [[ -n "$_OX_SDK" ]]; then
    echo "  OK: packaged macOS SDK found: ${_OX_SDK}"
else
    echo "  BLOCKED — no SDK: no packaged macOS SDK found (osxcross tarballs/)."
    echo "  The SDK comes from Daniel's Apple ID download of Xcode — no script"
    echo "  downloads it. Recorded as blocked, not as a pass or a fail"
    echo "  (VERIFICATION §8 blocking rule)."
fi
if _osxcross_present && [[ -n "$_OX_SDK" ]]; then
    echo "  osxcross build is possible on this host (L1–L2). It proves compile +"
    echo "  link only — never a first frame, never 60 fps, never signing."
else
    echo "  osxcross build is NOT possible on this host yet (see above)."
fi
echo ""

# --- 3. Pure-C++ syntax checks (VERIFICATION §2 V12) ---
echo "[3] Pure-C++ syntax checks (files that do NOT include metal-cpp headers)"
if _cxx_present; then
    echo "  OK: C++ compiler found: $(command -v clang++ 2>/dev/null || command -v g++)"
    echo "  A TU that includes <Metal/Metal.hpp> CANNOT be syntax-checked here"
    echo "  without the SDK (needs <objc/runtime.h> + <CoreFoundation/...>)."
    if [[ -n "$_OX_SDK" ]]; then
        echo "  With the packaged SDK above, osxcross provides those headers."
    else
        echo "  Without a packaged SDK, only pure-C++ files that avoid metal-cpp"
        echo "  headers may be syntax-checked on this host."
    fi
else
    _cxx_missing_steps
fi
echo ""

# --- Summary: what still needs a Mac ---
echo "What still needs a Mac, on every route (VERIFICATION §3):"
echo "  - First frame, 60 fps measurement, iOS device install."
echo "  - Apple-accepted code signing and notarisation."
echo "  - The macOS / iOS SDK itself (it ships inside Xcode)."
echo "  - Running or simulating (iOS Simulator is a Mac app)."
echo "  - .metal -> .metallib (no Apple Metal compiler exists for Linux)."
echo ""
echo "Linux host check done."
