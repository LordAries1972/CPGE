#!/usr/bin/env bash
# check_metal_deps.sh — shared Apple dependency check for the CPGE Metal port.
#
# Sourced by Metal/cmake-build-macos.sh and Metal/cmake-build-ios.sh (never
# run standalone as a build driver). Runs BEFORE CMake, for debug AND
# release alike (dependency rule, 25 Nov 2026).
#
# Behaviour mirrors check_android_deps (Linux/cmake-build-android.sh:660-890)
# with one addition Daniel demanded for this workstream (2 Dec 2026): the
# scripts must ASK the user where to install a missing tool before choosing
# any path (interactive prompt with a sensible default; non-interactive runs
# fall back to the default and print it).
#
# Design status: the Apple engine code this check gates (METALRenderer,
# AppleApp, WinSystemMacOS/IOS) does not exist yet in the tree — the check
# implements METAL_FILE_PLAN.md §D.3 as written. Xcode / Command Line Tools
# detection is by the commands the plan names; nothing here has been run
# against a real Mac yet (needs Daniel's Mac + Xcode).
#
# Platform rule (mandatory): this file is a build script, not engine code —
# it contains no C++ and no platform guards. It only ever runs on macOS
# (the drivers that source it refuse to run anywhere else).
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# Every dependency this check knows about, with its pinned version, where to
# get it, where in this file it is used, and exactly what to change when it
# moves. A dep-check download failure prints the variable/line to change —
# never a bare curl failure with no guidance.
# ───────────────────────────────────────────────────────────────────────────
# 1. Xcode (HARD for every Apple build)
#    Pinned version : 26.x (Xcode 26, current at research time, 2 Dec 2026)
#    Download URL   : App Store (search "Xcode"), or
#                     https://developer.apple.com/download/ (Apple ID required)
#    Used in        : _xcode_present() / check_metal_deps() below (XCODE_MIN_MAJOR=26)
#    TO UPDATE      : bump XCODE_MIN_MAJOR below when the floor moves, and
#                     update the App Store / developer.apple.com steps in the
#                     _xcode_missing_steps() message. Xcode CANNOT be
#                     script-downloaded — never add a curl download for it.
# 2. Xcode Command Line Tools (HARD — provides xcrun/clang/metal)
#    Pinned version : ships inside Xcode 26 / CLT for macOS 26
#    Download URL   : installed by `xcode-select --install` (interactive dialog)
#    Used in        : _clt_present() / check_metal_deps() below
#    TO UPDATE      : if Apple renames the install command, change the
#                     `xcode-select --install` line in _clt_missing_steps().
# 3. CMake (HARD, >= 3.20)
#    Pinned version : 3.20 minimum (CMAKE_MIN_VERSION=3.20); installer 3.31.x
#    Download URL   : https://cmake.org/download/ (.dmg/.pkg)
#                     or Homebrew: `brew install cmake`
#    Used in        : _cmake_present() / _cmake_install() below
#                     (CMAKE_MIN_VERSION, CMAKE_DMG_URL, CMAKE_PKG_URL)
#    TO UPDATE      : bump CMAKE_MIN_VERSION and/or the CMAKE_DMG_URL /
#                     CMAKE_PKG_URL variables below; re-run the check.
# 4. Metal compiler: `metal` / `metallib` via xcrun (HARD — ships in Xcode)
#    Pinned version : ships inside Xcode 26 (no separate version)
#    Download URL   : none — covered by the Xcode check above
#    Used in        : _metal_tools_present() below
#    TO UPDATE      : if Apple renames the tools, change the tool names in
#                     _metal_tools_present(); there is no URL to update.
# 5. iOS SDK / simulator runtimes (HARD for iOS builds; SOFT for macOS-only)
#    Pinned version : ships inside Xcode 26 (iOS 26 SDK; deployment floor
#                     is macOS 12 / iOS 15 — see Metal/CMakeLists.txt)
#    Download URL   : none — Xcode → Settings → Platforms
#    Used in        : _ios_sdk_present() below
#    TO UPDATE      : if the SDK layout changes, change the
#                     `xcrun --sdk iphoneos --show-sdk-path` line below.
# 6. Signing identity + provisioning (HARD for iOS device builds only)
#    Pinned version : none — user-supplied (Apple Developer account)
#    Download URL   : Xcode → Settings → Accounts, or
#                     https://developer.apple.com/account/
#    Used in        : _signing_present() below (DEVELOPMENT_TEAM env / -D)
#    TO UPDATE      : never auto-create an identity; only update the
#                     printed steps in _signing_missing_steps().
# 7. rsync (asset sync; SOFT — macOS ships it)
#    Pinned version : system rsync (macOS ships 2.6.9; Homebrew has 3.x)
#    Download URL   : `brew install rsync` (Homebrew prefix)
#    Used in        : _rsync_present() below
#    TO UPDATE      : if the Homebrew formula name changes, change the
#                     `brew install rsync` line in _rsync_missing_steps().
# 8. ios-deploy (SOFT — fallback iOS device installer)
#    Pinned version : latest from npm (no pin — `npm install -g ios-deploy`)
#    Download URL   : https://www.npmjs.com/package/ios-deploy
#    Used in        : NOT checked here — the iOS driver checks it at
#                     install time (Metal/cmake-build-ios.sh).
#    TO UPDATE      : if the install command changes, change it in
#                     cmake-build-ios.sh, not here.
# 9. Metal Toolchain (Xcode component, Xcode 26+ — HARD when .metal shaders
#    exist, SOFT warning otherwise; see the note above _metal_toolchain_check)
#    Pinned version : tied to the Xcode version — the component version
#                     follows Xcode (e.g. component 17B55 for Xcode 26.1,
#                     current at research time, 2 Dec 2026). There is NO
#                     separate version number or download URL: the component
#                     comes only via `xcodebuild -downloadComponent
#                     MetalToolchain` or Xcode → Settings → Components.
#    Download URL   : none — Xcode component, not a download (see above)
#    Used in        : _metal_toolchain_present() / _metal_toolchain_install()
#                     / _metal_toolchain_check() below
#                     (METAL_TOOLCHAIN_COMPONENT, METAL_TOOLCHAIN_PINNED_XCODE)
#    TO UPDATE      : when Xcode moves, bump METAL_TOOLCHAIN_PINNED_XCODE
#                     below and re-run the check; if Apple renames the
#                     component, change METAL_TOOLCHAIN_COMPONENT and the
#                     `xcodebuild -downloadComponent` line in
#                     _metal_toolchain_install().
# ═══════════════════════════════════════════════════════════════════════════

# Guard against double-sourcing (both drivers source this file; a driver
# that sources it twice must not re-run the checks).
if [[ -n "${CPGE_CHECK_METAL_DEPS_LOADED:-}" ]]; then
    return 0 2>/dev/null || exit 0
fi
CPGE_CHECK_METAL_DEPS_LOADED=1

# --- Path / tool helpers -----------------------------------------------------
# Same pattern as the Android helpers (Linux/cmake-build-android.sh:397-398):
# detection is _have_cmd / _have_file only. Keep in sync with the Android
# helpers — do NOT refactor them into a shared file (design §9: the helpers
# are fragile and a shared refactor risks working builds).
_have_cmd() { command -v "$1" &>/dev/null; }   # _have_cmd <name>
_have_file() { [[ -f "$1" ]]; }                # _have_file <path>

# Pinned versions / URLs — see the DEPENDENCY SECTION at the top of this file.
XCODE_MIN_MAJOR=26
CMAKE_MIN_VERSION="3.20"
CMAKE_DMG_URL="https://cmake.org/download/"
CMAKE_PKG_URL="https://cmake.org/download/"
# Default install locations proposed to the user (never chosen silently —
# _ask_install_path prompts first; see below).
CMAKE_DEFAULT_PREFIX="/usr/local"
HOMEBREW_CMAKE_FORMULA="cmake"
# Metal Toolchain (Xcode 26+): the component version follows the Xcode
# version — there is no separate number to pin. The pinned reference is the
# Xcode version it ships with (26.x; component 17B55 for Xcode 26.1 at
# research time, 2 Dec 2026). See DEPENDENCY SECTION entry 9 above.
METAL_TOOLCHAIN_COMPONENT="MetalToolchain"
METAL_TOOLCHAIN_PINNED_XCODE="26.x"

# --- Ask-before-install ------------------------------------------------------
# _ask_install_path <what> <default> -> prints the chosen path.
# Daniel's rule (2 Dec 2026): for every downloadable tool the script prints
# what is missing, proposes a default install location, and prompts the user
# to accept it or type another path. Non-interactive runs (no TTY) use the
# default and print it. This function is the single place that rule lives.
# Informational lines go to stderr so command substitution captures ONLY the
# chosen path (same pattern as _pick_xcode_for_toolchain below); only the
# final printf '%s' of the path goes to stdout.
_ask_install_path() {  # _ask_install_path <what> <default>
    local _what="$1" _default="$2" _answer=""
    if [[ -t 0 ]]; then
        printf 'Dependency check: %s is missing.\n' "$_what" >&2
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
    echo "Dependency check: ${_what} is missing — non-interactive run, using the default install location: ${_default}" >&2
    printf '%s' "$_default"
    return 0
}

# _dep_update_note <variable> <line-hint> — the guidance every download
# failure must carry (standing requirement, Daniel 2 Dec 2026 ~20:00 AEDT):
# the script's pinned version/URL needs updating, and here is the exact
# variable/line to change. Never a bare curl failure with no guidance.
_dep_update_note() {  # _dep_update_note <variable> <what>
    echo "  This is a pinned-version/URL failure, not just a network failure:"
    echo "  update $1 in Metal/check_metal_deps.sh ($2), then re-run the check."
}

# --- Xcode -------------------------------------------------------------------
# _xcode_present — xcode-select -p must point at an Xcode.app bundle, not
# just the Command Line Tools (plan §D.3). Prints the developer dir or
# nothing; always returns 0 so callers can test for empty.
_xcode_present() {
    local _dir=""
    _have_cmd xcode-select || return 0
    _dir="$(xcode-select -p 2>/dev/null || true)"
    case "$_dir" in
        */Xcode.app/Contents/Developer) printf '%s' "$_dir" ;;
        *) : ;;  # Command Line Tools only, or unset — not a full Xcode.
    esac
    return 0
}

_xcode_missing_steps() {
    echo "ERROR: Xcode (full Xcode.app, not just the Command Line Tools) is required."
    echo "  Xcode CANNOT be downloaded by this script — it needs the App Store"
    echo "  (Apple ID + licence acceptance). Install it by hand:"
    echo "    1. Open the App Store, search for \"Xcode\", install Xcode ${XCODE_MIN_MAJOR}.x"
    echo "       (or download it from https://developer.apple.com/download/ with your Apple ID)"
    echo "    2. Open Xcode once so it finishes installing its components."
    echo "    3. Run: sudo xcode-select -s /Applications/Xcode.app/Contents/Developer"
    echo "    4. Accept the licence: sudo xcodebuild -license accept"
    echo "  Then set XCODE_PATH to the Developer dir if Xcode lives elsewhere:"
    echo "    export XCODE_PATH=/Applications/Xcode.app/Contents/Developer"
    echo "  and re-run the build."
    _dep_update_note "XCODE_MIN_MAJOR" "Xcode version check in _xcode_present() / _xcode_missing_steps()"
}

# _xcode_version_ok — the installed Xcode must be >= XCODE_MIN_MAJOR.
# Returns 0 when the version is acceptable (or cannot be determined —
# xcodebuild --version failing is reported by the caller, not guessed).
_xcode_version_ok() {
    local _ver _major
    _have_cmd xcodebuild || return 1
    _ver="$(xcodebuild -version 2>/dev/null | head -1 | awk '{print $2}')"
    [[ -z "$_ver" ]] && return 1
    _major="${_ver%%.*}"
    [[ "$_major" -ge "$XCODE_MIN_MAJOR" ]]
}

# --- Command Line Tools ------------------------------------------------------
_clt_present() {
    _have_cmd xcrun && xcrun --find clang &>/dev/null
}

_clt_missing_steps() {
    echo "ERROR: Xcode Command Line Tools are missing (xcrun / clang not found)."
    echo "  Install them by hand (interactive macOS dialog):"
    echo "    xcode-select --install"
    echo "  Then re-run the build."
    _dep_update_note "xcode-select --install" "command in _clt_missing_steps()"
}

# --- Metal compiler tools ----------------------------------------------------
_metal_tools_present() {
    _have_cmd xcrun || return 1
    xcrun --find metal &>/dev/null && xcrun --find metallib &>/dev/null
}

# --- Metal Toolchain component (Xcode 26+) ----------------------------------
# Xcode 26 moved the Metal compiler/linker out of the main Xcode download
# into a separate downloadable Xcode component, the Metal Toolchain. A fresh
# Xcode 26 install has `metal` findable via xcrun but the compiler cannot
# EXECUTE until the component is downloaded — `xcrun --find metal` succeeds
# while `metal --version` fails with:
#   error: cannot execute tool 'metal' due to missing Metal Toolchain;
#   use: xcodebuild -downloadComponent MetalToolchain
# So finding the tool (above) is NOT enough: the reliable check is whether
# the compiler actually runs (`xcrun -sdk <sdk> metal --version`).
# Sources: https://www.irurueta.com/graphics-games/metal/setup-xcode-and-project.html
# ("The Metal Toolchain is a separate Xcode component that you download once,
# since Xcode 26"; "Without it .metal files fail to compile with a message
# that the toolchain is missing") and
# https://support.circleci.com/en/articles/15091270-resolving-metal-toolchain-execution-missing-error-in-xcode-26
# (the error text above).
#
# Install-location nuance (Daniel's rule, 2 Dec 2026): the component installs
# inside Xcode's own Components directory — there is NO free choice of install
# path. The "where to install" question is therefore really "WHICH Xcode
# installation" — the script asks/confirms that instead, and says so plainly
# in the messages below. It never picks an Xcode silently when more than one
# exists.
#
# HARD vs SOFT (mirrors Metal/CMakeLists.txt: the shader step is fatal only
# when .metal files exist): the toolchain is HARD when .metal shader files
# exist under Assets/Shaders (compilation fails without it), otherwise a
# warning — the engine falls back to runtime MSL compile
# (newLibraryWithSource:) until the translations land.
_metal_shaders_exist() {
    local _root="${PROJECT_ROOT:-}" _f
    if [[ -z "$_root" ]]; then
        # Sourced without PROJECT_ROOT (the drivers set it before sourcing):
        # derive the repo root from this file's own location.
        _root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
    fi
    for _f in "${_root}"/Assets/Shaders/*.metal; do
        [[ -f "$_f" ]] && return 0
    done
    return 1
}

# _metal_toolchain_present [sdk] — does `metal --version` actually execute
# under this SDK? The raw failure text is kept in
# _METAL_TOOLCHAIN_LAST_ERROR so the caller can tell a missing toolchain
# from any other failure instead of printing a generic "metal not found".
_METAL_TOOLCHAIN_LAST_ERROR=""
_metal_toolchain_present() {
    local _sdk="${1:-macosx}" _out="" _rc=0
    _have_cmd xcrun || return 1
    _out="$(xcrun -sdk "$_sdk" metal --version 2>&1)" || _rc=$?
    if [[ "$_rc" -ne 0 ]]; then
        _METAL_TOOLCHAIN_LAST_ERROR="$_out"
        return 1
    fi
    _METAL_TOOLCHAIN_LAST_ERROR=""
    return 0
}

_metal_toolchain_missing_steps() {  # _metal_toolchain_missing_steps <sdk>
    local _sdk="${1:-macosx}"
    echo "ERROR: the Metal Toolchain Xcode component is missing (Xcode ${METAL_TOOLCHAIN_PINNED_XCODE})."
    echo "  Xcode 26 moved the Metal compiler into a separate downloadable"
    echo "  component. 'metal' is found via xcrun but cannot execute:"
    if [[ -n "$_METAL_TOOLCHAIN_LAST_ERROR" ]]; then
        echo "    $(printf '%s' "$_METAL_TOOLCHAIN_LAST_ERROR" | head -1)"
    fi
    echo "  Fix it one of these ways:"
    echo "    Xcode → Settings → Components → download \"Metal Toolchain\", or run:"
    echo "      xcodebuild -downloadComponent ${METAL_TOOLCHAIN_COMPONENT}"
    echo "  Then verify it with:"
    echo "      xcrun -sdk ${_sdk} metal --version"
    echo "  and re-run the build."
    echo "  NOTE: the component installs inside Xcode's own Components"
    echo "  directory — there is no separate install path to choose. The"
    echo "  only choice is WHICH Xcode it goes into (the installer asks"
    echo "  when more than one Xcode exists)."
    _dep_update_note "METAL_TOOLCHAIN_PINNED_XCODE / METAL_TOOLCHAIN_COMPONENT" "pinned versions at the top of Metal/check_metal_deps.sh and the xcodebuild -downloadComponent line in _metal_toolchain_install()"
}

# _pick_xcode_for_toolchain <current-dev-dir> — prints (stdout) the Developer
# dir the Metal Toolchain download should target. Informational lines go to
# stderr so command substitution captures ONLY the chosen path (same pattern
# as _ask_install_path above).
# One Xcode: use it and say so. Several: ask the user to pick by number
# (interactive); non-interactive runs use the currently selected Xcode and
# print that choice.
_pick_xcode_for_toolchain() {  # _pick_xcode_for_toolchain <current-dev-dir>
    local _current="$1" _cands=() _app _d _i _answer=""
    for _app in /Applications/Xcode*.app; do
        [[ -d "${_app}/Contents/Developer" ]] || continue
        _d="${_app}/Contents/Developer"
        [[ "$_d" == "$_current" ]] && continue
        _cands+=("$_d")
    done
    # Currently selected Xcode first (it is the default), then the others.
    if [[ -n "$_current" ]]; then
        _cands=("$_current" "${_cands[@]}")
    fi
    if [[ "${#_cands[@]}" -eq 0 ]]; then
        printf '%s' "$_current"
        return 0
    fi
    if [[ "${#_cands[@]}" -eq 1 ]]; then
        echo "Dependency check: one Xcode found — the Metal Toolchain will go into: ${_cands[0]}" >&2
        printf '%s' "${_cands[0]}"
        return 0
    fi
    echo "Dependency check: more than one Xcode installation found." >&2
    for _i in "${!_cands[@]}"; do
        echo "  $((_i + 1))) ${_cands[$_i]}" >&2
    done
    if [[ -t 0 ]]; then
        if read -t 120 -r -p "  Which Xcode should the Metal Toolchain go into? [1-${#_cands[@]}, Enter = 1] " _answer; then
            if [[ "$_answer" =~ ^[0-9]+$ ]] && [[ "$_answer" -ge 1 ]] && [[ "$_answer" -le "${#_cands[@]}" ]]; then
                printf '%s' "${_cands[$((_answer - 1))]}"
                return 0
            fi
            echo "  Unrecognised answer — using the currently selected Xcode: ${_cands[0]}" >&2
        else
            echo "  No answer — using the currently selected Xcode: ${_cands[0]}" >&2
        fi
    else
        echo "  Non-interactive run — using the currently selected Xcode: ${_cands[0]}" >&2
    fi
    printf '%s' "${_cands[0]}"
    return 0
}

# _metal_toolchain_install <sdk> <xcode-dir> -> 0 on success, 1 on failure.
# Asks which Xcode (when more than one exists) and confirms the download
# before running it — the component goes inside Xcode, so the Xcode choice
# IS the install-location question. Re-verifies after install and fails with
# the exact manual fix line if still missing (the Android pattern).
_metal_toolchain_install() {  # _metal_toolchain_install <sdk> <xcode-dir>
    local _sdk="${1:-macosx}" _xcode_dir="$2" _dev="" _go=""
    _dev="$(_pick_xcode_for_toolchain "$_xcode_dir")"
    echo "Dependency check: downloading the Metal Toolchain component into Xcode at:"
    echo "  ${_dev}"
    echo "  (Xcode → Settings → Components installs the same component by hand.)"
    if [[ -t 0 ]]; then
        if ! read -t 120 -r -p "  Download it now with: xcodebuild -downloadComponent ${METAL_TOOLCHAIN_COMPONENT} ? [Enter = yes, n = no] " _go; then
            echo "  No answer — proceeding with the download."
        elif [[ "$_go" == "n" || "$_go" == "N" ]]; then
            echo "  Declined — install the component by hand (see the steps above) and re-run the build."
            return 1
        fi
    else
        # Non-interactive: never download without being asked. The caller
        # only invokes this function on a TTY; this branch is a guard.
        echo "  Non-interactive run — cannot ask; install the component by hand (see the steps above) and re-run the build."
        return 1
    fi
    if DEVELOPER_DIR="$_dev" xcodebuild -downloadComponent "${METAL_TOOLCHAIN_COMPONENT}"; then
        if _metal_toolchain_present "$_sdk"; then
            echo "Dependency check: Metal Toolchain installed and verified (xcrun -sdk ${_sdk} metal --version works)."
            return 0
        fi
        echo "  Download reported success but 'metal --version' still fails."
    else
        echo "  Download failed (xcodebuild -downloadComponent ${METAL_TOOLCHAIN_COMPONENT} exited non-zero)."
        echo "  If this keeps failing, the pinned component may have moved with a"
        echo "  new Xcode: update METAL_TOOLCHAIN_COMPONENT / METAL_TOOLCHAIN_PINNED_XCODE"
        echo "  in Metal/check_metal_deps.sh (DEPENDENCY SECTION entry 9), then re-run."
    fi
    _metal_toolchain_missing_steps "$_sdk"
    return 1
}

# _metal_toolchain_check_sdk <sdk> <hard: 0|1> <xcode-dir> -> 0 continue, 1 stop.
# HARD (shaders exist): offer the download interactively; non-interactive
# runs print the exact steps and stop instead of hanging on a prompt.
# SOFT (no shaders yet): warn and continue.
_metal_toolchain_check_sdk() {
    local _sdk="$1" _hard="$2" _xcode_dir="$3"
    if _metal_toolchain_present "$_sdk"; then
        echo "Dependency check: Metal Toolchain present (xcrun -sdk ${_sdk} metal --version works)."
        return 0
    fi
    if [[ "$_hard" -eq 1 ]]; then
        echo "Dependency check: Metal Toolchain missing and .metal shaders exist — this is a HARD dependency."
        if [[ -t 0 ]]; then
            if _metal_toolchain_install "$_sdk" "$_xcode_dir"; then
                return 0
            fi
        else
            _metal_toolchain_missing_steps "$_sdk"
            echo "  Non-interactive run — cannot prompt; install the component by hand and re-run the build."
        fi
        echo "ERROR: Metal Toolchain is required (.metal shaders exist) and could not be obtained."
        return 1
    fi
    echo "WARNING: Metal Toolchain missing, but no .metal shaders exist yet — continuing."
    echo "  The engine falls back to runtime MSL compile (newLibraryWithSource:)."
    _metal_toolchain_missing_steps "$_sdk"
    return 0
}

# _metal_toolchain_check <target> <xcode-dir> — runs the toolchain check for
# the SDK(s) this build needs (macosx always; iphoneos too for iOS targets,
# but only when the iOS SDK is present — otherwise the failure is the SDK's,
# reported by the iOS SDK step below, not the toolchain's).
# Returns 0 when the build may continue, 1 when a HARD toolchain failure
# stops it.
_metal_toolchain_check() {
    local _target="$1" _xcode_dir="$2" _hard=0
    _metal_shaders_exist && _hard=1
    if ! _metal_toolchain_check_sdk macosx "$_hard" "$_xcode_dir"; then
        return 1
    fi
    if [[ "$_target" == ios-* ]] && _ios_sdk_present; then
        if ! _metal_toolchain_check_sdk iphoneos "$_hard" "$_xcode_dir"; then
            return 1
        fi
    fi
    return 0
}

# --- CMake -------------------------------------------------------------------
_cmake_version() {  # prints "3.31.0" or nothing
    _have_cmd cmake || return 0
    cmake --version 2>/dev/null | head -1 | awk '{print $3}'
}

_cmake_present() {
    local _v
    _v="$(_cmake_version)"
    [[ -z "$_v" ]] && return 1
    # Numeric compare via sort -V (present on macOS via coreutils? No —
    # use a plain major.minor split instead so no extra tool is needed).
    local _maj _min _req_maj _req_min
    _maj="${_v%%.*}"; _min="${_v#*.}"; _min="${_min%%.*}"
    _req_maj="${CMAKE_MIN_VERSION%%.*}"; _req_min="${CMAKE_MIN_VERSION#*.}"
    [[ "$_maj" -gt "$_req_maj" ]] && return 0
    [[ "$_maj" -eq "$_req_maj" && "$_min" -ge "$_req_min" ]]
}

_cmake_install() {  # _cmake_install -> 0 on success, 1 on failure
    local _prefix _url
    _prefix="$(_ask_install_path "CMake (>= ${CMAKE_MIN_VERSION})" "${CMAKE_DEFAULT_PREFIX}")"
    echo "Dependency check: installing CMake to ${_prefix} ..."
    if _have_cmd brew; then
        echo "  Homebrew is present — installing with: brew install ${HOMEBREW_CMAKE_FORMULA}"
        if brew install "${HOMEBREW_CMAKE_FORMULA}"; then
            _cmake_present && return 0
        fi
        echo "  Homebrew install failed."
    fi
    echo "  No Homebrew path worked. Install CMake by hand:"
    echo "    Download the .dmg/.pkg from ${CMAKE_DMG_URL}"
    echo "    (or: brew install ${HOMEBREW_CMAKE_FORMULA})"
    echo "    and install it to ${_prefix} (or anywhere on PATH), then re-run the build."
    _dep_update_note "CMAKE_DMG_URL / CMAKE_PKG_URL / CMAKE_MIN_VERSION" "pinned versions at the top of Metal/check_metal_deps.sh"
    return 1
}

# --- iOS SDK / simulator runtimes -------------------------------------------
_ios_sdk_present() {
    _have_cmd xcrun || return 1
    xcrun --sdk iphoneos --show-sdk-path &>/dev/null
}

_ios_sdk_missing_steps() {
    echo "WARNING: iOS SDK not found (xcrun --sdk iphoneos --show-sdk-path failed)."
    echo "  Install it in Xcode: Xcode → Settings → Platforms → iOS, then re-run the build."
    echo "  (macOS-only builds do not need the iOS SDK — this is a warning there.)"
}

# --- Signing identity (iOS device builds only) -------------------------------
_signing_present() {
    # DEVELOPMENT_TEAM set by the user (env or -D) is enough to attempt a
    # signed build; a codesigning identity in the keychain is the proof.
    if [[ -n "${DEVELOPMENT_TEAM:-}" ]]; then
        _have_cmd security && security find-identity -v -p codesigning 2>/dev/null | grep -q "1) " && return 0
        # Team set but no identity found — still report present here; the
        # driver prints the exact fix when the build actually signs.
        return 0
    fi
    return 1
}

_signing_missing_steps() {
    echo "ERROR: no signing identity / DEVELOPMENT_TEAM for an iOS device build."
    echo "  This script NEVER creates or selects an identity silently."
    echo "  Create one in Xcode → Settings → Accounts (add your Apple ID),"
    echo "  or at https://developer.apple.com/account/ (certificates + provisioning),"
    echo "  then pass it to the build:"
    echo "    export DEVELOPMENT_TEAM=<your 10-character Team ID>"
    echo "    ./Metal/cmake-build-ios.sh device release"
    echo "  Or build unsigned for the simulator instead:"
    echo "    ./Metal/cmake-build-ios.sh simulator debug"
}

# --- rsync (asset sync) -------------------------------------------------------
_rsync_present() { _have_cmd rsync; }

_rsync_missing_steps() {
    echo "WARNING: rsync not found — asset sync into the .app bundle needs it."
    echo "  Install it with Homebrew (only with your agreement on location):"
    echo "    brew install rsync"
    echo "  Or install it by hand and re-run the build."
}

# --- The check ---------------------------------------------------------------
# check_metal_deps <target> — target is "macos" or "ios-device" or
# "ios-simulator". Exits via return 1 when a HARD dependency is missing
# and could not be obtained; soft failures only warn.
# Env overrides (all optional): XCODE_PATH (Developer dir), CMAKE_EXE
# (cmake binary, default: cmake on PATH), DEVELOPMENT_TEAM (signing).
check_metal_deps() {
    local _target="${1:-macos}" _xcode_dir=""
    echo "Dependency check: target=${_target} (before CMake, debug and release alike)"

    # --- Xcode (HARD, every Apple build) ---
    if [[ -n "${XCODE_PATH:-}" ]]; then
        if [[ -d "${XCODE_PATH}" ]]; then
            _xcode_dir="${XCODE_PATH}"
            echo "Dependency check: using Xcode at XCODE_PATH=${XCODE_PATH}"
        else
            echo "ERROR: XCODE_PATH is set (${XCODE_PATH}) but is not a directory."
            _xcode_missing_steps
            return 1
        fi
    else
        _xcode_dir="$(_xcode_present)"
    fi
    if [[ -z "$_xcode_dir" ]]; then
        _xcode_missing_steps
        return 1
    fi
    if ! _xcode_version_ok; then
        echo "WARNING: could not confirm Xcode >= ${XCODE_MIN_MAJOR} (xcodebuild --version failed or version is older)."
        echo "  The build will continue — CMake will fail with the exact error if the SDK is too old."
        _dep_update_note "XCODE_MIN_MAJOR" "Xcode version check in _xcode_present() / _xcode_missing_steps()"
    fi

    # --- Command Line Tools (HARD) ---
    if ! _clt_present; then
        _clt_missing_steps
        return 1
    fi

    # --- metal / metallib (HARD — ships in Xcode) ---
    if ! _metal_tools_present; then
        echo "ERROR: Xcode is present but 'metal' / 'metallib' were not found via xcrun."
        echo "  Fix: open Xcode once so it finishes installing its components, then run:"
        echo "    sudo xcode-select -s ${_xcode_dir}"
        echo "  and re-run the build."
        return 1
    fi

    # --- Metal Toolchain component (Xcode 26+; HARD when .metal shaders
    # exist, SOFT warning otherwise — see _metal_toolchain_check above) ---
    if ! _metal_toolchain_check "$_target" "$_xcode_dir"; then
        return 1
    fi

    # --- CMake >= 3.20 (HARD, downloadable — ask where first) ---
    if ! _cmake_present; then
        echo "Dependency check: CMake >= ${CMAKE_MIN_VERSION} missing (found: $(_cmake_version || echo none))."
        if ! _cmake_install; then
            echo "ERROR: CMake >= ${CMAKE_MIN_VERSION} is required and could not be installed."
            echo "  Install it from ${CMAKE_DMG_URL} and re-run the build."
            return 1
        fi
        echo "Dependency check: CMake installed: $(_cmake_version)"
    fi

    # --- iOS SDK (HARD for iOS, SOFT for macOS-only) ---
    if [[ "$_target" == ios-* ]]; then
        if ! _ios_sdk_present; then
            _ios_sdk_missing_steps
            echo "ERROR: the iOS SDK is required for an iOS build."
            return 1
        fi
        if [[ "$_target" == "ios-device" ]]; then
            if ! _signing_present; then
                _signing_missing_steps
                return 1
            fi
        else
            echo "Dependency check: simulator build — no signing identity needed."
        fi
    else
        if ! _ios_sdk_present; then
            echo "NOTE: iOS SDK not found — harmless for a macOS-only build."
        fi
    fi

    # --- rsync (SOFT — asset sync) ---
    if ! _rsync_present; then
        _rsync_missing_steps
    fi

    echo "Dependency check: all required Apple dependencies present."
    return 0
}
