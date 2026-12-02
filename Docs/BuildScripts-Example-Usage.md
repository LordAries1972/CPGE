# Build Scripts — cmake-build.sh, cmake-build-android.sh, cmake-build.bat, reset.sh / reset.bat

How CPGE is built on each platform, and the reset scripts that return the
game to a fresh start on clean release builds.

## Files

- `Linux/cmake-build.sh` — Linux desktop build (OpenGL / Vulkan).
  `./cmake-build.sh <renderer> [debug|release] [-clean] [-warnings]`
- `Linux/cmake-build-android.sh` — Android cross-compile (OpenGL ES /
  Vulkan) with the NDK, plus aapt2 APK packaging and the optional
  device install. `./cmake-build-android.sh <renderer> [debug|release]
  [abi] [-clean] [-warnings] [-install] [-no-install]`
- `cmake-build.bat` — Windows build (DX11 / DX12 / OpenGL / Vulkan).
  `cmake-build <renderer> [Debug|Release] [-clean]`
- `Linux/reset.sh` — reset the high scores and their recordings
  (POSIX shell; also runs under Git Bash on Windows).
  `./reset.sh [assets-dir]`
- `reset.bat` — the same reset for Windows. `reset.bat [assets-dir]`

Run each script's `help` directive for the full option list. The
dependency check (both scripts verify every dependency and download
what is missing before building, debug and release alike) and the
Android dex auto-build + device install are documented in
`Android/README.md` and `ReleaseInfo.md` (25 November 2026).

## What a build does

Linux (`cmake-build.sh`): checks dependencies, configures and builds
into `Linux/build/<Renderer>/<Config>`, and on success installs the
executable and its shaders into the project root, so the executable
runs from the root where `Assets/` lives. `all` builds OpenGL then
Vulkan and installs once at the end, only if every pipeline passed.

Android (`cmake-build-android.sh`): checks dependencies, builds
`libCPGE.so` with the NDK toolchain into
`Linux/build-android/<abi>/<Renderer>/<Config>`, and on success
installs the `.so` to the project root and to the Gradle project's
`jniLibs/<abi>/`, syncs `Assets/` to the Gradle project's `assets/`
(`AIHistory` excluded), verifies the NativeActivity manifest entry,
builds `classes.dex`, packages the APK with aapt2 (arm64-v8a only),
and offers to install it on a connected device. Release builds are
stripped with `llvm-strip` and are not debuggable.

Windows (`cmake-build.bat`): increments the build number, patches
`Includes.h` for the chosen renderer, configures and builds into
`build\<Renderer>\<Config>` (Visual Studio 17 2022, x64), and on
success runs `install-debug.bat` / `install-release.bat`. `all` builds
every pipeline in turn. `clean` deletes the build trees and exits.

## Reset — high scores and recordings (25 November 2026)

On a **clean release build only** — both `-clean` AND `release` — the
build scripts reset the game to a fresh start (Daniel, 25 November
2026): the high-score table and its recordings are deleted, so a clean
release build never ships with stale scores. Debug builds, builds
without `-clean`, and the bare `clean` directive (which only deletes
build trees) never reset.

What the reset deletes, both inside the `Assets` tree:

1. `<assets>/highscores.txt` — the `MyHighScores` table
   (`Docs/Vectors-Example-Usage.md`: the table is saved as
   `S <game> <score> <wave> <name> ...` / `W <game> <bestWave>` lines
   with a `CPGE_HIGHSCORES_2` header; the engine binds it with
   `scores.SetFile(assetsDir / "highscores.txt")`).
2. The recording files in `<assets>/Playbacks/` — the videos the table
   references: `<id>.mp4`, the `<id>.json` manifest sidecar, and the
   dated object-state files `<scene>-<YYYY-MM-DD_HH-MM-SS>-<id>.cpr`
   (`Vectors.cpp`: `MyHighScores::RecordingPath` /
   `DiscardRecording` / `PruneRecordings`). Only those three patterns
   are removed; anything else in `Playbacks/` is left alone, exactly
   as the engine's own `PruneRecordings()` never touches unrelated
   files. Once the table file is gone every `Playbacks/` file is
   unreferenced, so deleting them is consistent with the engine's own
   semantics.

The `Playbacks/` **folder itself is kept**, and the recordings are
deleted by contents only: nothing in the engine creates `Playbacks/`
on demand (no `create_directories` call for it anywhere; the FFmpeg
`avio_open` and the MediaCodec `fopen` writers both fail when the
parent directory does not exist), so removing the folder would break
the next recording.

Manual screen captures (`Assets/recording_YYYYMMDD_HHMMSS.mp4`,
written by `main.cpp`) are NOT table recordings and are NOT deleted.

Both scripts are idempotent (exit 0 when there is nothing to remove),
print what they removed, and anchor every path to the script's own
location — never to the caller's working directory. A different assets
dir may be passed as the first argument; it must be a folder named
`Assets`, or the script refuses to touch it. Nothing outside an
`Assets` tree is ever deleted.

### Where the reset runs

- `Linux/cmake-build.sh` — after a successful build and install, when
  `CONFIG` is `Release` and `-clean` was given. For `all`, each
  pipeline resets after its own build (idempotent, so later runs find
  nothing to do).
- `Linux/cmake-build-android.sh` — at the start of
  `install_and_package_android()`, before the `Assets/` sync, when
  `CONFIG` is `Release` and `-clean` was given — so the staged
  `Assets/` (and the APK packaged from it) carry a fresh table. The
  build-machine reset is a hard failure: a failed reset stops the
  build before packaging, the same way a failed dex build or a
  missing `llvm-strip` does.
- `cmake-build.bat` — after a successful build, before the install
  script, when `CONFIG` is `Release` and `-clean` was given. A failed
  or missing `reset.bat` stops the build. For `all`, each pipeline
  resets after its own build.

`reset.sh` is invoked through `bash` on purpose: the GitHub push tool
does not preserve file modes, so a pulled `reset.sh` may be mode 644 —
`bash` runs it either way.

### Android: on-device reset

A fresh install starts clean, but `adb install -r` preserves internal
storage, so a clean release build also clears the on-device table when
a device is connected (`reset_android_device()` in
`Linux/cmake-build-android.sh`, every connected device in state
`device`, best effort — it never fails the build).

Paths: the engine's writable home on Android is internal storage
(`AndroidApp::GetInternalDataPath()`, `/data/data/<pkg>/files`) and
its runtime `Assets/` is `baseDir + "/Assets"` (`main.cpp`), so the
table is `<files>/Assets/highscores.txt` with recordings in
`<files>/Assets/Playbacks/`. The `<files>/` root copies are cleared
too — the `SetFile` binding has no caller in the current code, so both
locations are plausible and both live inside the app's own storage.
The package defaults to `com.ultimanium.cpge`
(`CPGE_ANDROID_PACKAGE` overrides it).

Access: `/data/data/<pkg>` is not readable by the `adb shell` user,
so the reset uses `run-as <pkg>` — which only works for debuggable
apps (debug builds). A release build is not debuggable, so on a
release install the device step prints a note and the build still
succeeds; a debug build on a connected device is cleared properly.
No device, or no `adb`, prints a one-line note and skips. If the game
is running on the device, close it first — it would rewrite the table
when it exits.

### Known gaps (25 November 2026)

- The high-score binding has no caller in the current code:
  `MyHighScores::SetFile()` is defined in `Vectors.cpp` but nothing
  calls it, so the engine does not write `highscores.txt` yet — the
  reset targets the location the docs and the class define, and will
  take effect as soon as the binding is wired up.
- Nothing creates `Playbacks/` on demand (see above). On a fresh
  checkout — or after a reset that emptied it — the folder exists in
  the repo tree, but a runtime that has never recorded has no
  `Playbacks/` directory at all, and the first recording would fail
  to open its output file. That is a pre-existing engine gap, not
  something the reset scripts fix: they delete, they never create.
- `reset.bat` is Windows-unverified: there is no Windows machine in
  this VM, so it was reviewed against `cmake-build.bat`'s conventions
  only. Daniel's Windows run proves it.

## Verification (25 November 2026)

- Scratch `Assets/` tree: a fake `highscores.txt`
  (`CPGE_HIGHSCORES_2` header, `S`/`W` lines), `Playbacks/` holding
  `<id>.mp4`, `<id>.json`, a `<scene>-<date>-<id>.cpr`, and an unrelated
  `keep-me.txt` inside `Playbacks/` plus an unrelated `notes.txt` in
  `Assets/` — `reset.sh` removed exactly the table and the three
  recording files, kept the `Playbacks/` folder and both unrelated
  files; a second run exited 0 with "nothing to remove"; a run with
  no files present exited 0. A non-`Assets` target was refused.
- Wiring: a real `./cmake-build.sh opengl release -clean` build
  end-to-end showed the reset running in the log and the planted
  scores gone afterwards; an incremental `./cmake-build.sh opengl
  release` (no `-clean`) left planted scores untouched and printed
  no reset line. The gate (`Release` AND `-clean`) was verified by
  inspection in all three drivers, including the bare `clean`
  directive in each (exits before any build, never resets).
- The Android on-device reset was verified with a fake `adb` shim
  (one hardware device + one emulator): the exact `run-as` removal
  commands ran for both devices; no devices and a missing `adb` both
  printed a one-line note and exited 0. A real-device reset is
  unverified — no device in this VM.
- `bash -n` clean on `reset.sh`, `cmake-build.sh` and
  `cmake-build-android.sh`. Full record: `scope/RESET_VERIFICATION.md`.

## Metal build scripts — macOS and iOS (2 December 2026)

All scripts for macOS and all related platforms live in `Metal/`, per
Daniel's instruction (2 December 2026). The full step-by-step guide is
`Docs/building-macos-system.md` — this section is the summary for the
build-scripts doc.

- `Metal/cmake-build-macos.sh` — macOS build (Metal only).
  `Metal/cmake-build-macos.sh [debug|release] [-clean] [-warnings]
  [-install] [-no-install]`. Steps: (0) `check_metal_deps` before CMake,
  debug and release alike; (1) configure with `Metal/CMakeLists.txt`
  (`-DRENDERER:STRING=METAL`, `CMAKE_OSX_SYSROOT=macosx`,
  `CMAKE_OSX_DEPLOYMENT_TARGET=12.0`); (2) `cmake --build … --parallel`;
  (3) install to the repo root, so the `.app` sits where `Assets/` lives;
  (4) clean-release-only reset (`bash Linux/reset.sh`, fails the build if
  it fails); (5) install/run on success, like the Android
  install-to-device offer — an interactive build offers to install the
  `.app` (copy to `/Applications`) or run it in place; `-install`
  installs without prompting, `-no-install` skips; non-interactive runs
  skip with a note; declining or a failed install never fails the build.
- `Metal/cmake-build-ios.sh` — iOS build.
  `Metal/cmake-build-ios.sh <device|simulator> [debug|release] [-clean]
  [-warnings] [-install] [-no-install]`. Same shape, with
  `CMAKE_OSX_SYSROOT=iphoneos` (device) or `iphonesimulator` (simulator),
  `CMAKE_SYSTEM_NAME=iOS` (via `Metal/toolchain-apple.cmake`), bundle
  identifier, `Info.plist`, `DEVELOPMENT_TEAM` / signing identity for
  device builds (unsigned simulator builds need none), `Assets/` staged
  into the `.app` bundle (`rsync -a --delete --exclude AIHistory`), and
  the `.metallib` bundled into `Resources/`. Device install after a
  successful build: devices listed from `xcrun devicectl list devices`,
  picked by number (`xcrun devicectl device install app --device <UDID>
  <app>`, `ios-deploy` as fallback); simulator via `xcrun simctl install
  booted <app>`. Same `-install` / `-no-install` flags, same
  never-fails-the-build rule.
- `Metal/check_metal_deps.sh` — shared dependency check, sourced by both
  drivers, before CMake for debug and release alike (the dependency rule,
  25 November 2026). Mirrors `check_android_deps` in behaviour, with the
  addition Daniel demanded for this workstream: **the scripts ask where a
  missing tool should be installed, before choosing any path** — via
  `_ask_install_path()`, which prints what is missing, proposes a default,
  and prompts (Enter = accept, or type another path); non-interactive runs
  use the default and print it. Xcode itself cannot be downloaded by a
  script (App Store / Apple Developer download, Apple ID + licence
  acceptance) — the check prints the exact steps and asks for the path
  once installed. HARD deps (Xcode, Command Line Tools, `xcrun`/`metal`,
  CMake ≥ 3.20, signing identity for device builds) stop the build before
  CMake when missing and unobtainable; simulator runtimes are SOFT for a
  macOS-only build. Nothing in the check downloads an SDK — SDKs ship
  inside Xcode. **Metal Toolchain (Xcode 26+):** Xcode 26 moved the Metal
  compiler into a separate downloadable component — `xcrun --find metal`
  succeeds while `metal --version` fails with "cannot execute tool 'metal'
  due to missing Metal Toolchain", so the check runs `xcrun -sdk <sdk>
  metal --version` to prove the compiler actually executes, and offers
  the download (`xcodebuild -downloadComponent MetalToolchain`) — asking
  which Xcode it goes into when more than one exists, since the component
  installs inside Xcode's own Components directory and there is no free
  choice of path. The toolchain is HARD when `.metal` shaders exist under
  `Assets/Shaders/` (compilation fails without it), otherwise a warning —
  the engine falls back to runtime MSL compile (`newLibraryWithSource:`).
- `Metal/cmake-build-metal.bat` — Windows host: shader + syntax
  **workstation, not a build host** (revised verdict, 2 December 2026).
  `Metal\cmake-build-metal.bat [shaders] [syntax] [convert] [all] [help]`.
  It compiles `.metal` → `.air` → `.metallib` with Apple's Metal
  Developer Tools for Windows (free, Apple developer account; version 4.0
  current at research time), converts DXIL/HLSL with the Metal Shader
  Converter if installed, and syntax-checks C++ files that do **not**
  include the metal-cpp headers with a Windows Clang if installed — files
  that include metal-cpp headers are refused with the exact reason (the
  vendored headers need `<objc/runtime.h>` +
  `<CoreFoundation/CoreFoundation.h>`, which do not exist on Windows).
  It explicitly refuses to produce a binary — it cannot link, bundle,
  sign, notarise, run, or install a macOS/iOS app — and prints the
  supported routes (a real Mac, a rented Mac, GitHub Actions macOS
  runners, the Linux osxcross route, Mac Remote Developer Tools driving a
  real Mac). It must not patch `Includes.h`, must not bump `Version.id`,
  and must not claim a build succeeded. **Not executed on the Linux VM**
  (no `cmd.exe` here) — the `.bat` is read-through-verified only
  (all labels present, `call :label` / `exit /b` balanced); Daniel's
  Windows machine runs it.
- `Metal/check_linux_host.sh` — Linux host check (created 2 December
  2026; was a design proposal in the file plan, now a real script). It
  detects `osxcross` + packaged SDK, `spirv-cross`, and
  `glslangValidator`, offers to install the apt packages, and asks Daniel
  where to put the osxcross toolchain before choosing a path. It never
  downloads Xcode or an SDK itself — the SDK comes from Daniel's Apple ID
  download, and the script only points at the packaged result.
- `Metal/CMakeLists.txt` — the Apple CMake file (`RENDERER` cache, only
  `METAL` accepted; `__USE_METAL__` via `target_compile_definitions`;
  `MACOSX_BUNDLE`; framework links; shader step; vendored-GLM check).
  Its include path is `${SRC_DIR}`, `${SRC_DIR}/include`,
  `${SRC_DIR}/nlohmann`, `${SRC_DIR}/Metal` — it must **never** add
  `Metal/vendor` (host-only headers; on a Mac the real Xcode SDK headers
  are used instead, and the host shims would shadow them).
- `Metal/toolchain-apple.cmake` — Apple toolchain file: locates Xcode,
  sets the deployment floor (**macOS 12.0 / iOS 15.0**, decision taken on
  Daniel's behalf 2 December 2026 — Daniel can overturn it at review;
  non-MTL4 APIs only, so the Intel-Mac build stays meaningful) and the
  per-arch default (`arm64`), then delegates to CMake's built-in Apple
  support. The floor lives in the toolchain file AND in
  `Metal/CMakeLists.txt` AND in the two drivers — the three must be kept
  in sync by hand (the Android `minSdk 26` vs `android-24` drift trap).

**Dependency sections + TO UPDATE notes (Daniel, 2 December 2026):** every
script the Metal pile touched carries a `DEPENDENCY SECTION` at the top
(pinned version / URL / where used / exactly what to change when it moves)
and every download failure names the variable/line to change — see
`Docs/building-macos-system.md`, "Updating dependencies (2 December
2026)", for the per-dependency instructions.

**Verification (2 December 2026):** `bash -n` clean on all eight scripts
the pile touched or created (`Metal/check_metal_deps.sh`,
`Metal/check_linux_host.sh`, `Metal/cmake-build-macos.sh`,
`Metal/cmake-build-ios.sh`, `Linux/cmake-build-android.sh`,
`Linux/cmake-build.sh`, `Android/build-dex.sh`,
`Android/package-apk.sh`, plus `Linux/reset.sh`). The `.bat` is
read-through-verified only (see above). `_ask_install_path()` stdout
leak fixed 2 December 2026: its informational lines went to stdout, so
the `$(...)` capture at the CMake-install call site swallowed them into
the prefix variable — they now go to stderr (same pattern as
`_pick_xcode_for_toolchain`), verified by a harness run of the
CMake-install path (captured prefix exactly `/usr/local`, non-interactive
run); the identical copy in `Metal/check_linux_host.sh` had the same leak
and was fixed the same way. No macOS/iOS build has run — that needs
Daniel's Mac + Xcode.
