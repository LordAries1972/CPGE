# Building the macOS System — Metal Renderer, macOS and iOS

How to build CPGE for macOS and iOS with the Metal renderer, from a Mac, and what
can (and cannot) be done from Windows or Linux instead. The build scripts live in
`Metal/`; the Apple CMake file is `Metal/CMakeLists.txt`.

## Status (2 December 2026)

**IMPLEMENTATION LANDED 2 December 2026 — the `Metal/` build scripts, the
Metal renderer, the Apple platform layer and the shared recording feature
now exist in the working tree (unpushed pile, awaiting Daniel's review).
Nothing in this document has been *run* for CPGE on a Mac yet: no macOS or
iOS build has compiled, no first frame has presented, no 60 fps measurement
exists. The commands below are the implemented scripts (verified by
read-through and, where the Linux VM can run them, by `bash -n` and host
checks — see "Verification status"), not design proposals; anything that
still needs a Mac run is labelled as such. The vendor-tool commands
(Xcode, `xcrun`, Apple's Windows tools, osxcross, SPIRV-Cross) are per
vendor documentation, not yet run for CPGE — each section says which is
which.

Decisions taken 2 December 2026 (Daniel, or on his behalf for his review):
deployment floor **macOS 12 / iOS 15** (non-MTL4 APIs first); the Windows
`.bat` **is** wanted, as a shader + syntax workstation; recording defaults
**iOS OFF / Windows+Linux ON** (Android and macOS OFF, per Daniel); the
Linux host check `Metal/check_linux_host.sh` **exists** (created 2 December
2026 — it was a design proposal in the file plan, now a real script).

The Metal design itself is recorded in the workstream scope docs
(`METAL_DESIGN.md`, `METAL_FILE_PLAN.md`, `METAL_VERIFICATION_PLAN.md`); this
document is the build guide a reader needs with only this file in hand. Nothing in
this document changes Windows, Linux, or Android behaviour — the Apple build lives
entirely in `Metal/` plus guarded Apple branches, and the platform rule applies:
Apple code sits behind `PLATFORM_IOS` (tested first) / `PLATFORM_MACOS`, Windows
behaviour never changes.

## Prerequisites — on a Mac

### Xcode and Command Line Tools

- **Xcode 26 or later.** The Mac needs Xcode itself, not just the Command Line
  Tools — the Metal compiler (`metal`, `metallib`), the macOS/iOS SDKs, the
  simulator runtimes, and code signing all ship inside Xcode. (Apple's remote-build
  documentation requires macOS Sequoia 15.4+ and Xcode 26+ on the build Mac; the
  same floor applies here.)
- Install from the App Store, or download from
  `https://developer.apple.com/download/` (needs a free Apple ID login).
- After installing, point the tools at Xcode and accept the licence:

```sh
sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
sudo xcodebuild -license accept
xcode-select -p
```

`xcode-select -p` must print an `Xcode.app/Contents/Developer` path. If it prints
a bare `/Library/Developer/CommandLineTools` path, Xcode is not selected — the
dependency check (§ "What the dependency check does") will stop the build and
print this exact fix.

- **Command Line Tools** come with Xcode. If `xcrun --find clang` fails on a Mac
  that has Xcode, run `xcode-select --install` (interactive macOS dialog).

### CMake

- **CMake 3.20 or later.** The Apple CMake file requires it
  (`cmake_minimum_required(VERSION 3.20)`). Check with `cmake --version`.
- If it is missing or too old, the dependency check asks where to install it
  before choosing any path (default: the `.dmg`/`.pkg` from
  `https://cmake.org/download/` into `/usr/local`, or Homebrew
  `brew install cmake` if Homebrew is present and you agree).

### Signing and Apple ID

Two explicitly labelled signing modes — a signing step must never run (or fail) on
a Windows/Linux host.

- **Unsigned local build (simulator, or a first macOS run).** No signing identity
  needed. iOS Simulator builds need none at all; a macOS `.app` built unsigned
  runs locally on the Mac that built it.
- **Signed / distribution build (iOS device, or a macOS build for anyone else).**
  Needs an Apple ID and a signing identity + provisioning profile. With a **free
  Apple ID** (personal team, set up in Xcode → Settings → Accounts) you can sign
  and install on your own devices, with Apple's free-provisioning limits: about
  3 apps, 7-day certificates — re-sign and re-install to renew. With a **paid
  Apple Developer Program membership** those limits go away and distribution
  (TestFlight / App Store Connect) opens up. The build scripts never create or
  select an identity silently — they ask, and print how to create one
  (Xcode → Settings → Accounts, or the Apple Developer portal), and the exact
  `DEVELOPMENT_TEAM` / identity to pass.

### Deployment-target floor — decided (2 December 2026)

Decision taken on Daniel's behalf, 2 December 2026 (Daniel can overturn it
at review): **macOS 12 / iOS 15, non-MTL4 APIs first**. No deployment target
is set anywhere else in the repo, so the Metal build sets it explicitly —
it cannot inherit one. Metal 4 (MTL4) becomes a later optimisation. The low
floor is the only floor that keeps the Intel-Mac (x86_64) build meaningful
— macOS 26 drops most Intel Macs, so choosing the MTL4 floor (macOS 26 /
iOS 26+) would drop Intel support in practice, and any MTL4 API implies a
deployment target of macOS 26 / iOS 26 or later.

The chosen floor is recorded in three places that must be kept in sync by
hand (the Android port had the same trap: `minSdk 26` in the manifest vs
`android-24` in the toolchain file):

| Place | What it sets |
|---|---|
| `Metal/toolchain-apple.cmake:101-105` | `CMAKE_OSX_DEPLOYMENT_TARGET` — `"15.0"` for iOS, `"12.0"` for macOS (defaults when the driver does not pass one) |
| `Metal/CMakeLists.txt` (dependency section, item 2) | `CPGE_MACOS_DEPLOYMENT_TARGET` / `CPGE_IOS_DEPLOYMENT_TARGET` |
| `Metal/cmake-build-macos.sh` / `Metal/cmake-build-ios.sh` | `MACOSX_DEPLOYMENT_TARGET` / the `-DCMAKE_OSX_DEPLOYMENT_TARGET=` passed to CMake |

To move the floor, change all three, by hand, and re-run the dependency
check (see "Updating dependencies" below). Do not assume either option
until Daniel confirms the decision.

### Architecture — Apple Silicon and Intel

- **Apple Silicon (arm64) is the primary target**
  (`CMAKE_OSX_ARCHITECTURES arm64`).
- **Intel (x86_64) is a per-arch build only**, for legacy Intel Macs. There is no
  universal (fat) binary by default — that is a later packaging decision, not an
  implementation default.
- Rosetta 2 will run the x86_64 build on an Apple Silicon Mac, but that is a
  fallback for testing only — never the shipped configuration, and never a
  substitute for a native arm64 build (Rosetta adds translation overhead the
  60 fps budget cannot afford).

## The Metal/ build scripts

All scripts for macOS and all related platforms live in `Metal/`. Run them from
the repo root. Run any script's `help` directive for its full option list.
The scripts exist (2 December 2026) and are `bash -n` clean; what has not
happened yet is a run on a Mac.

### macOS build

```sh
Metal/cmake-build-macos.sh [debug|release] [-clean] [-warnings]
```

One renderer only: Metal. There is no `all` — macOS builds Metal and nothing else.

What a macOS build does, in order:

0. **Dependency check** (`Metal/check_metal_deps.sh`) — before CMake, debug and
   release alike. See "What the dependency check does" below.
1. **Configure** with `Metal/CMakeLists.txt`:
   `cmake -S Metal -B Metal/build/<Config> -DRENDERER:STRING=METAL
   -DCMAKE_BUILD_TYPE=<Config> -DCMAKE_OSX_SYSROOT=macosx
   -DCMAKE_OSX_DEPLOYMENT_TARGET=<chosen floor>`.
2. **Build** with `cmake --build … --parallel`.
3. **Install to the repo root** (mirroring `install_to_root()` in
   `Linux/cmake-build.sh`), so the `.app` sits where `Assets/` lives.
4. **Clean-release-only reset:** on a clean release build only (both `-clean`
   AND `release`), `bash Linux/reset.sh` runs and deletes the high-score table
   (`Assets/highscores.txt`) and its recordings, so a clean release build never
   ships with stale scores. Debug builds, builds without `-clean`, and the bare
   `clean` directive never reset. A failed reset stops the build.
5. **Install/run on success, like the Android install-to-device offer:** an
   interactive build offers to install the `.app` (copy to `/Applications`) or
   run it in place. Flags `-install` (install, no prompt) and `-no-install`
   (skip). Non-interactive runs skip with a note. Declining, or a failed
   install, never fails the build.

Examples:

```sh
Metal/cmake-build-macos.sh debug
Metal/cmake-build-macos.sh release -clean
Metal/cmake-build-macos.sh release -clean -install
```

The renderer define is `-DRENDERER=METAL` → `__USE_METAL__` via
`target_compile_definitions` in the Apple CMake file. **Never uncomment the
`//#define __USE_METAL__` lines in `Includes.h`** — the define is injected by
CMake; `Includes.h` is never patched. The build number is reused from
`cmake/IncrementVersion.cmake` via `PRE_BUILD`, with the same
`SKIP_VERSION_INCREMENT=1` pattern as the Linux driver. Never patch
`Includes.h`, and never edit `GameConfig.cfg` by hand — it is
checksum-protected and the engine will reject a hand-edited copy.

### iOS build — device vs simulator

```sh
Metal/cmake-build-ios.sh <device|simulator> [debug|release] [-clean] [-warnings]
```

What an iOS build does, in order: the same shape as the macOS build, with
`CMAKE_OSX_SYSROOT=iphoneos` (device) or `iphonesimulator` (simulator),
`CMAKE_SYSTEM_NAME=iOS` (via `Metal/toolchain-apple.cmake`), a bundle identifier
and `Info.plist`, `DEVELOPMENT_TEAM` / signing identity for device builds
(unsigned simulator builds need none), `Assets/` staged into the `.app` bundle
(mirroring the Android `Assets/` sync, `rsync -a --delete --exclude AIHistory`),
and the `.metallib` bundled into `Resources/`.

Examples:

```sh
Metal/cmake-build-ios.sh simulator debug
Metal/cmake-build-ios.sh simulator release -clean
Metal/cmake-build-ios.sh device debug
Metal/cmake-build-ios.sh device release -clean -install
```

**Simulator first, device second.** The simulator build is the first iOS proof
target (no signing, no device, no provisioning); the device build is the second.
A simulator pass is never presented as a device pass.

## What the dependency check does

`Metal/check_metal_deps.sh` is sourced by both drivers and runs **before CMake**,
for debug and release alike (the dependency rule, 25 November 2026: the scripts
must check that all dependencies are present and download them if not found,
before building). Behaviour mirrors `check_android_deps` in
`Linux/cmake-build-android.sh`, with one addition Daniel demanded for this
workstream: **the scripts must ask where a missing tool should be installed,
before choosing any path for the given system.**

| Tool | Check | If missing |
|---|---|---|
| Xcode | `xcode-select -p` exists and points at an `Xcode.app/Contents/Developer` (not just the Command Line Tools) | **Cannot be downloaded by a script** (App Store / Apple Developer download, Apple ID + licence acceptance). Prints the exact steps, then **asks for the path once installed** and records it. Never guesses. |
| Command Line Tools | `xcrun --find clang` / `xcode-select --install` state | Offers `xcode-select --install` (interactive macOS dialog). |
| `xcrun`, `metal`, `metallib` | `xcrun --find metal` | Covered by the Xcode/CLT check; if Xcode is present and these are missing, fails with the exact fix line. |
| CMake ≥ 3.20 | `command -v cmake` + version | Downloadable: **asks where to install it** (default `/usr/local` via the `.dmg`/`.pkg` from `https://cmake.org/download/`, or Homebrew if present and you agree). Installs there, re-verifies, else fails with the exact manual fix line. |
| iOS SDK / simulator runtimes | `xcrun --sdk iphoneos --show-sdk-path`, `xcrun simctl list` | Covered by Xcode; if a runtime is missing, prints the Xcode → Settings → Platforms path and asks you to install it. |
| Signing identity + provisioning (device builds only) | `security find-identity -v -p codesigning`, profile presence | **Asks you** — never creates or selects an identity silently. Prints how to create one and the exact `DEVELOPMENT_TEAM` / identity to pass. |
| `rsync` (asset sync) | `command -v rsync` | macOS ships it; if missing, `brew install rsync` only with your agreement on location (Homebrew prefix). |

Rules for the check (all three Apple scripts):

- Detection is `_have_cmd` / `_have_file` only (the Android pattern).
- **Ask before choosing a path.** For every downloadable tool, the script prints
  what is missing, proposes a default install location, and prompts you to
  accept it or type another path. Non-interactive runs (no TTY) use the default
  and print it. The Android pattern silently installs under `SDK_ROOT`; the
  Apple pattern does not.
- **Re-verify every hard dep after install** and fail with the exact manual fix
  line if still missing.
- HARD vs SOFT: Xcode, CLT, `xcrun`/`metal`, CMake, and (for device builds) the
  signing identity are HARD — missing + unobtainable stops the build before CMake
  runs. Simulator runtimes are SOFT for a macOS-only build (warn, continue).
  Nothing in the check downloads an SDK — SDKs ship inside Xcode.

### The Metal Toolchain Xcode component (Xcode 26+)

Xcode 26 moved the Metal compiler/linker out of the main Xcode download
into a separate downloadable Xcode component, the **Metal Toolchain**. A
fresh Xcode 26 install has `metal` findable via `xcrun` but the compiler
cannot **execute** until the component is downloaded — `xcrun --find metal`
succeeds while `metal --version` fails with:

```
error: cannot execute tool 'metal' due to missing Metal Toolchain;
use: xcodebuild -downloadComponent MetalToolchain
```

So finding the tool is NOT enough: the check's reliable test is whether
the compiler actually runs — `xcrun -sdk <sdk> metal --version`
(`_metal_toolchain_present()` in `Metal/check_metal_deps.sh`). If it fails,
the check offers the download (`_metal_toolchain_install()`):

```
xcodebuild -downloadComponent MetalToolchain
```

or Xcode → Settings → Components → download "Metal Toolchain", then verify
with `xcrun -sdk macosx metal --version` and re-run the build.

**HARD vs SOFT:** the toolchain is **HARD when `.metal` shader files exist**
under `Assets/Shaders/` (compilation fails without it — the shader step in
`Metal/CMakeLists.txt` is fatal then), otherwise a warning — the engine
falls back to runtime MSL compile (`newLibraryWithSource:`) until the
translations land. The pinned reference is the Xcode version it ships with
(`METAL_TOOLCHAIN_PINNED_XCODE="26.x"`, component `MetalToolchain` —
`METAL_TOOLCHAIN_COMPONENT` in `Metal/check_metal_deps.sh`, dependency
section entry 9).

**Install-location nuance (Daniel's rule, 2 December 2026):** the component
installs inside Xcode's own Components directory — there is NO free choice
of install path. The "where to install" question is therefore really
"WHICH Xcode installation" — the script asks/confirms that instead (via
`_pick_xcode_for_toolchain()`, which lists every `Xcode*.app` and asks by
number when more than one exists; non-interactive runs use the currently
selected Xcode and print that choice), and says so plainly. It never picks
an Xcode silently when more than one exists.

## JDK handling — Android builds (what the scripts guarantee)

The Metal scripts do not use a JDK. This section is here because the same
build-system rules (dependency check downloads what is missing; scripts
find and set `JAVA_HOME` on Windows and say so) govern the Android drivers,
and the Metal workstream's script-maintenance rule applies to them too.
The JDK in question is the **Temurin JDK 17** the Android build needs for
`javac` / `d8` / `apksigner` (not a JRE — a JRE has no `javac` and never
counts).

**What the scripts guarantee (2 December 2026):**

1. **Auto-discovery, in this order** (`_jdk_present()` in
   `Linux/cmake-build-android.sh`, mirrored in `Android/build-dex.sh` and
   `Android/package-apk.sh`): `JAVA_HOME` first (validated — it must hold
   a JDK 17+ `javac` in its `bin/`); then any `jdk-17*` dir in the SDK
   tree (the Temurin install, `$SDK_ROOT/jdk-17.0.21.1+2`); then `javac`
   on PATH (version 17+); then the well-known install locations — on
   Windows `Program Files\Java`, `Eclipse Adoptium`, `Microsoft`, `Amazon
   Corretto`, `Zulu` (both `Program Files` and `Program Files (x86)`),
   plus Android Studio's bundled `jbr`; on Linux `/usr/lib/jvm/java-*/`.
   Every candidate is validated the same way (a JDK 17+ `javac` must be
   in its `bin/`), so a JRE, an old JDK, or a half-installed dir never
   counts. When one is found the check prints `Dependency check: found
   JDK 17 at <path> — JAVA_HOME set to it for this build.`
2. **A bad `JAVA_HOME` can no longer fail the dex build** (26 November
   2026 — Daniel's Windows release build failed at `classes.dex` because
   his `JAVA_HOME` pointed at the Oracle JRE shim dir, which has no
   `javac`; the check had found a good JDK but never exported it, so
   `d8.bat` read the bad value). The main script now exports
   `JAVA_HOME="$JDK_DIR"` after the JDK check (with a NOTE naming the bad
   value it overrode), and `build-dex.sh` + `package-apk.sh` export the
   JDK they resolve themselves (`export JAVA_HOME="$JDK"` next to the
   existing `PATH` export), so `d8` and `apksigner` get a real JDK even
   when the scripts run standalone. A standalone `build-dex.sh` run
   prints `NOTE: JAVA_HOME (<path>) has no JDK 17 javac (a JRE, or an
   older JDK) — trying the next JDK.` and moves on.
3. **Download + install if missing:** when no JDK 17+ is found anywhere,
   the check downloads Temurin 17 from
   `https://api.adoptium.net/v3/binary/latest/17/ga/<os>/x64/jdk/hotspot/normal/eclipse`
   and installs it to `$SDK_ROOT/jdk-17.0.21.1+2`, then exports
   `JAVA_HOME` to it. The build still succeeds. If even the download
   fails, the error names the exact path instead of a placeholder:
   install Temurin 17 to `<SDK>/jdk-17.0.21.1+2` and run `export
   JAVA_HOME=<SDK>/jdk-17.0.21.1+2` — on Windows 10/11 that is Settings
   → System → About → Advanced system settings → Environment Variables →
   New System variable `JAVA_HOME` = the JDK folder (then close and
   reopen Git Bash), or `setx /M JAVA_HOME "<path>"` from an admin
   PowerShell.
4. **The user is never asked to hunt for `JAVA_HOME` by hand.** If the
   scripts cannot find or download a JDK, they print the path plus the
   Windows 10/11 instructions above (Daniel's rule, 26 November 2026).

Pinned variables (see "Updating dependencies" below):
`JDK_MAJOR="17"` / `JDK_INSTALL_DIR="jdk-17.0.21.1+2"` in
`Linux/cmake-build-android.sh`, `Android/build-dex.sh` and
`Android/package-apk.sh` (all three must agree). Caveat: the Linux `d8`
tolerates a bad `JAVA_HOME`, so a bad-`JAVA_HOME` failure only reproduces
on Windows (`d8.bat`) — Daniel's log is the reproduction; his Windows run
proves the fix.

## Vendored Metal/ files — what is in the tree and what is host-only

`Metal/` holds two different things. Do not confuse them:

- **Vendored metal-cpp headers** (`Metal/Foundation/`, `Metal/Metal/`,
  `Metal/MetalFX/`, `Metal/QuartzCore/`, `Metal/SingleHeader/`) — the
  upstream Apple metal-cpp (136 `.hpp` at vendoring, 2 December 2026),
  read-only. The Apple build includes from here (`${SRC_DIR}/Metal` on
  the include path in `Metal/CMakeLists.txt`). Daniel manages updates by
  replacing the vendored headers.
- **Vendored Apple headers for host syntax-checking** (`Metal/vendor/`) —
  real Apple headers where they exist, plus clearly-marked CPGE-written
  shims where no standalone open-source form exists. Full record:
  `Metal/vendor/README-CPGE.md` (read it before touching anything here).

| Directory | Contents | Source / licence |
|---|---|---|
| `Metal/vendor/objc/` | `objc.h`, `objc-api.h`, `runtime.h`, `message.h` (the only four headers metal-cpp includes) + `APPLE_LICENSE` | Apple objc4, tag `objc4-951.7` (commit `ebfe77e64331034c867285a95d3ac205203291d5`), verbatim, APSL 2.0. Tarball SHA-256 `8631c473994e2d53b3baf590b46063ae06feb3532c23c004aad545b533a9cc23`. |
| `Metal/vendor/CoreFoundation/` | `CoreFoundation.h` + all 74 other `*.h` (complete public + private header set; `.c` files NOT vendored — headers only) + `APPLE_LICENSE` | Apple CF, tag `CF-1153.18` (commit `dc54c6bb1c1e5e0b9486c1d26dd5bef110b20bf3`), verbatim, APSL 2.0. Tarball SHA-256 `0b5c792b8d480d44a453352e8b32ade59ec085f5370d82f4fe34dc6635815204`. |
| `Metal/vendor/host/` | CPGE-written shims (`Availability.h`, `AvailabilityMacros.h`, `mach/mach.h`, `dispatch/dispatch.h`, `IOSurface/IOSurfaceRef.h`, `Block.h`, `simd/simd.h`, `CoreGraphics/CGGeometry.h`, `CoreGraphics/CGColorSpace.h`) + Apple's CF-Lite `TargetConditionals.h` (verbatim copy of `CoreFoundation/TargetConditionals.h`) | Shims declare the minimum the vendored metal-cpp tree uses; each comment records what the real SDK declares. Never extend a shim with real SDK content. |

**Why `Metal/vendor/` exists:** the vendored metal-cpp headers include
Apple SDK headers that exist on neither Windows nor plain Linux
(`<objc/message.h>`, `<objc/runtime.h>`, `<CoreFoundation/CoreFoundation.h>`,
`<mach/mach.h>`, `<dispatch/dispatch.h>`, `<IOSurface/IOSurfaceRef.h>`,
`<simd/simd.h>`, `<CoreGraphics/CGGeometry.h>`,
`<CoreGraphics/CGColorSpace.h>`, `<TargetConditionals.h>`,
`<Availability.h>`, `<AvailabilityMacros.h>`). Without them no translation
unit that includes metal-cpp can even be syntax-checked on a Windows/Linux
host. With them, the host check is:

```sh
clang++ -std=c++17 -fsyntax-only -fblocks -Wno-elaborated-enum-base \
  -I Metal -I Metal/vendor -I Metal/vendor/host <tu>.cpp
```

`-fblocks` is needed for the Blocks syntax in
`Metal/Foundation/NSNotification.hpp`; `-Wno-elaborated-enum-base` is
needed because Apple's own `OBJC_ENUM` macro uses a fixed-underlying-type
enum forward declaration that upstream Clang 18 rejects by default (Apple
Clang accepts it — the flag, not an edit to the verbatim Apple header, is
the correct host workaround). `g++` cannot parse the Blocks syntax — use
Clang.

**The host-only include-path rule (hard rule):** `Metal/CMakeLists.txt`
must **NOT** add `Metal/vendor` to its include path — it uses the SDK
include directories from Xcode. Verified 2 December 2026: the Apple CMake
file's include dirs are `${SRC_DIR}`, `${SRC_DIR}/include`,
`${SRC_DIR}/nlohmann`, `${SRC_DIR}/Metal` only. If both were on the path,
the host shims would shadow real SDK headers. The macOS/iOS SDK itself is
NOT vendored here and never will be — it ships inside Xcode.

**Limits:** syntax check only, never a build. These headers let a host
compiler *parse* metal-cpp. They do not provide the ObjC runtime
(`objc_msgSend`, class lookup), the Metal framework, or any Apple library
— nothing here links, and no Metal code can run on the host. The shims
are host-only by construction: a type used only as an opaque pointer on
the host may be incomplete on the real platform — if engine code ever
dereferences one of these types, it must do so on Apple only, behind the
platform guards. CF-1153.18 is old/abandoned upstream (the latest CF tag
Apple publishes); it is sufficient because metal-cpp uses almost nothing
from CF.

## Installing to a device after a successful build

### iOS device

After a successful device build, an interactive build offers to install the
`.app` on a device — devices are listed from
`xcrun devicectl list devices`, picked by number, installed with
`xcrun devicectl device install app --device <UDID> <app>` (`ios-deploy` as
fallback). Flags `-install` (install, no prompt) and `-no-install` (skip).
Non-interactive runs skip with a note. Decline / no devices / missing tool /
failed install never fails the build.

The device must be paired and trusted (connect by USB, tap Trust, unlock the
device). TestFlight / App Store Connect are for distribution, not for a local
device install.

### macOS .app — install and run

After a successful macOS build, an interactive build offers to install the
`.app` (copy to `/Applications`) or run it in place. Same `-install` /
`-no-install` flags, same never-fails-the-build rule.

### Running on the simulator

```sh
xcrun simctl install booted <app>
```

Installs the built `.app` on the booted simulator. A simulator run needs a Mac;
a physical device needs a Mac + pairing + trust. To boot a simulator first, use
Xcode → Window → Devices and Simulators, or
`xcrun simctl boot <device-UDID>` (vendor command, per Apple documentation).

## Shaders — how .metal files become .metallib

`Assets/Shaders/` holds the `.metal` translations (`ModelVertex.metal`,
`ModelPixel.metal`, plus a 2D quad pair), translated from the GLSL pair with the
same UBO layout (bindings 0–6), the same light model, and the same sampler slots.
Two phases, in order:

1. **(First) Runtime-compile MSL strings** with `MTLDevice
   newLibraryWithSource:` — mirrors Vulkan's embedded-GLSL + runtime shaderc
   pattern. Simplest and consistent; no build-time Metal toolchain step is
   needed for the first working frame. This is also what makes the Linux
   cross-compile route useful (see "Building from Linux"): a binary plus shipped
   `.metal` sources runs on a Mac with no `.metallib` step at all.
2. **(Later) Pre-compile to `.metallib` at build time** (`xcrun -sdk <sdk> metal
   -c <shader>.metal -o <shader>.air` then `metallib`, or `xcrun metal` →
   `.metallib` in one step) as a build custom command guarded
   `if(RENDERER STREQUAL "METAL")`, with the `.metallib` bundled into the `.app`
   (`Resources/`). Faster startup, no runtime compiler dependency — but unlike
   GLSL/SPIR-V there is no runtime Metal compiler in the engine, so if the Metal
   compiler is absent the build must fail, not warn.

`.metal` files cannot be compiled by the C++17 compiler and must not be added to
any C++ source list. Note the 25 November 2026 binary cleanup: only 2 `.spv`
files survive at the repo root — the 14 deleted `.spv` files were never restored
from Daniel's checkout, so do not assume `.spv` availability.

## Troubleshooting

### The build stops at the dependency check

Read the exact fix line the check prints — it names the missing tool and the
manual step. Common cases:

- **`xcode-select -p` points at Command Line Tools, not Xcode.** Install Xcode
  (App Store or `https://developer.apple.com/download/`), then
  `sudo xcode-select -s /Applications/Xcode.app/Contents/Developer` and
  `sudo xcodebuild -license accept`.
- **CMake too old or missing.** Let the check install it where you tell it to,
  or install the `.dmg`/`.pkg` from `https://cmake.org/download/` (or
  `brew install cmake`) yourself, then re-run.
- **Simulator runtime missing.** Xcode → Settings → Platforms, install the
  runtime for the simulator you want.
- **Signing identity missing (device build only).** Xcode → Settings →
  Accounts, add your Apple ID; the check prints the exact `DEVELOPMENT_TEAM` /
  identity to pass. Simulator builds never need this.

### The build fails at configure

- **Deployment-target mismatch (MTL4 APIs on the low floor).** Using any MTL4
  API implies macOS 26 / iOS 26+. If the build errors name a Metal 4 API, either
  raise the floor (Daniel's decision — see "Deployment-target floor" above;
  change all three places listed there, by hand) or drop the MTL4 API for the
  non-MTL4 equivalent.
- **`RENDERER` is not `METAL`.** The Apple CMake file accepts only `METAL` and
  fails with `Valid values for Apple: METAL`. Do not try to build another
  renderer with `Metal/CMakeLists.txt` — OpenGL/Vulkan on Apple have no
  per-platform render files.

### The app builds but does not run

- **Window never appears / layer never presents.** The Phase C lesson, carried
  over: the intro movie's `UpdateFrame()` pump must run or the engine never
  leaves `SCENE_INTRO_MOVIE`. On Apple this pump lives in
  `macos/ios-metal-render.*` — if the app starts and hangs on a black screen,
  that pump is the first suspect.
- **`.metallib` missing at runtime.** Only applies in the pre-compiled phase:
  the `.metallib` must be bundled into the `.app` (`Resources/`). In the
  runtime-compile phase there is no `.metallib` — an MSL compile error at
  startup means the `.metal` source in the bundle is wrong, not that a build
  step is missing.
- **GameConfig rejected / settings reset.** Do not edit `GameConfig.cfg` by
  hand — it is checksum-protected. Change settings through the in-game config
  UI.
- **Window resizing.** Resizing the window is forbidden (known issue) — use
  the resolution in config. On iPad, split view / Stage Manager are disabled
  by design (`UIRequiresFullScreen=YES`); do not try to enable them.

### The device does not appear for install

- Unlock the device, tap Trust on the pairing prompt, check the cable, then
  `xcrun devicectl list devices` again. A device that has never trusted this
  Mac will not list.
- **Free-provisioning expiry.** A free Apple ID certificate lasts about 7 days
  and covers about 3 apps. If a previously installed app refuses to launch,
  re-sign and re-install it — that is the expected renewal, not a bug.

### The x86_64 build on an Apple Silicon Mac

Rosetta 2 will run it, but do not ship or measure with it — build arm64
(`CMAKE_OSX_ARCHITECTURES arm64`, the default) for anything you intend to
judge, especially 60 fps.

## Building from Windows — verified tools (2 December 2026)

Xcode is macOS-only — there is no official path to run Xcode on Windows. But
Windows is not useless for this work. The tools below were verified against live
sources on 2 December 2026; nothing here is asserted without a source. The
Windows host script is `Metal/cmake-build-metal.bat` — it is a **shader +
syntax workstation, not a build host**: it does real shader builds and syntax
checks, and explicitly refuses to produce a binary.

| Tool | What it actually does | Where to get it / cost | Honest limits |
|---|---|---|---|
| Apple Metal Developer Tools for Windows | Ships the Metal compiler (`metal` — MSL → `.air`), `metallib` / `metal-ar` (`.air` → `.metallib`), and TextureConverter. Compiles CPGE's `.metal` shaders to real `.metallib` files on Windows. Version 4.0 current at research time. | Apple Developer downloads (needs a free Apple developer account login). Free. Sources: AppleInsider, "How to get started using Metal Developer Tools for Windows" (https://appleinsider.com/articles/23/10/08/how-to-get-started-using-metal-developer-tools-for-windows); sekin.in 2026 guide (https://sekin.in/how-to-use-metal-developer-tools-for-windows-2026-guide/). | Shaders only. No Metal runtime/driver, no Xcode, no Apple SDKs, no C++ compile of engine code, no linking, no signing, no running, no device install. |
| Apple Metal Shader Converter for Windows | Converts HLSL/DXIL shaders (SM 6.0–6.6) to Metal-loadable code. Useful if a CPGE shader ever comes from the DX path instead of the MSL translation. | Apple Developer downloads, part of the Game Porting Toolkit downloads. Free (Apple developer account). Requires Windows 10 + VS 2019+. Source: Apple Game Porting Toolkit page (https://developer.apple.com/games/game-porting-toolkit/). | Shader conversion only — it does not compile MSL, link, sign, or run anything. |
| Mac Remote Developer Tools for Windows (Game Porting Toolkit 4) | Lets Visual Studio 2022 (17.14+) on the PC build and debug a CMake project on a remote Mac — the Mac is the build host, the PC is the editor. | Apple Developer downloads (Game Porting Toolkit 4). Free (Apple developer account). Mac needs macOS Sequoia 15.4+ and Xcode 26+. Source: Apple docs, "Building your macOS game remotely from your PC" (https://apple-docs.everest.mt/docs/technologyoverviews/building-your-macos-game-remotely-from-your-pc/); Apple Game Porting Toolkit page. | Still needs a real Mac (owned or rented). The PC never compiles Apple code itself. |
| Clang + cctools-port / osxcross (via WSL 2 or MSYS2/Cygwin) | Clang is a cross-compiler by default; osxcross provides the cctools port (`ld64`, `lipo`, etc.) plus the macOS SDK. Can compile and link Mach-O binaries for macOS (x86_64 and arm64) given an SDK. | Free, open source: osxcross (https://github.com/tpoechtrager/osxcross), cctools-port (https://github.com/tpoechtrager/cctools-port). Windows path is via WSL 2 or MSYS2/Cygwin. Sources: osxcross README; codegenes.net guide (https://www.codegenes.net/blog/how-to-compile-for-os-x-in-linux-or-windows/). | **The macOS SDK must be packaged from Xcode on a Mac** — Xcode licence terms restrict running Apple software on non-Apple hardware, and the SDK cannot be distributed with osxcross. No code signing Apple accepts, no App Store submission, no iOS device install. |
| NXNativeWindows (community project) | Demonstrates a full Windows-built iOS IPA: Metal Developer Tools for Windows + LLVM (clang, `ld64.lld`) + the iPhoneOS SDK extracted from `Xcode.xip`. Proof the pieces can combine on Windows with no Mac. | Free, open source: https://github.com/zenvyzenshiro/NXNativeWindows. | Community project, **not** an Apple-supported route. Still needs the iPhoneOS SDK from Xcode and Apple credentials for signing/provisioning. Recorded as a research finding, not a recommended route. |
| Swift toolchain for Windows | Official Swift toolchain for Windows (`winget install --id Swift.Toolchain`; needs VS 2022 Community components + Windows SDK first). | Free, Swift.org. | **Checked and irrelevant:** it targets Windows software only. It does NOT give Apple iOS SDKs, simulator, or Xcode, and does not help a C++/Metal Apple build. Do not present it as a Metal build path. |
| GitHub Actions macOS runners | A Mac in CI: the full build/sign/test runs on GitHub's macOS runner. Standard macOS 3-core/4-core (M1 or Intel) $0.062/min; 12-core $0.077/min; M2 Pro 5-core $0.102/min. **Public repos are free on standard runners** — CPGE is a public repo, so standard macOS runners cost nothing. Private repos get a dollar allowance. | GitHub Actions, already available to this repo. Source: GitHub Docs billing (https://docs.github.com/en/billing/reference/actions-runner-pricing), verified 2026-09-20 / 2026-11-12. | Larger runners are paid even for public repos. CI proves the build, not the game running on your desk — device testing still needs a device. |
| Rented Mac (MacStadium / MacinCloud / AWS EC2 Mac / Scaleway) | A whole Mac mini in a datacentre, reached by remote desktop/SSH, with Xcode installed. The honest "Mac without buying a Mac". | MacStadium dedicated Mac mini from $109/mo (M2) / $149/mo (M4); MacinCloud managed from $29/mo, pay-as-you-go from $1/hr, $0.99 24-hour trial for first-time customers; AWS EC2 Mac from $0.65/hr (M1) / $1.23/hr (M4) with a 24-hour minimum per host; Scaleway Mac mini M4 €0.22/hr (24-hour minimum) / €149/mo. Sources: https://myremotemac.com/best-mac-cloud-hosting, https://revyl.com/compare/cloud-mac-services-compared/, https://www.macrent.cloud/blog/cloud-mac-rental-compared, https://borel.one/blog/ios-simulator-in-the-cloud (prices checked Oct–Nov 2026, change often). | Monthly minimums on most; AWS/Scaleway bill the first 24 hours regardless. A rented Mac is still a Mac — it is the real build host, not a workaround. |
| macOS virtualisation on Windows hardware | Technically possible (VirtualBox/VMware with patches, QEMU) — **not a build route**. Apple's macOS licence (§2B(iii) and §2J of the macOS Tahoe 26 licence) allows macOS VMs only on Apple-branded computers; running macOS on a Windows PC violates the EULA. VirtualBox macOS support is effectively broken for Catalina and newer. | Sources: https://hypestkey.com/mac-emulator-for-windows-run-macos-on-your-pc/ (quotes the Tahoe 26 licence clauses), https://techetips.com/can-i-run-os-x-in-virtualbox/, Broadcom KB https://knowledge.broadcom.com/external/article/315307/virtualizing-apple-mac-os-x.html. | Unlicensed, no GPU acceleration, no Metal testing, and the VM route is a dead end for a game engine. Do not use it. |
| iOS install from Windows (sideload path) | libimobiledevice Windows binaries + `ideviceinstaller` install an already-signed IPA over USB (needs Apple Devices/iTunes drivers + Trust). Free-Apple-ID signing via AltStore / Sideloadly / Splice (cross-platform CLI) / SideLoadr (Windows app + `zsign`): ~3 apps, 7-day certificates, re-sign to renew. | Splice: https://github.com/franklintra/splice/blob/HEAD/README.md; SideLoadr: https://github.com/okaygamer795-coder/Spryzen; background: https://www.pentestpartners.com/security-blog/how-to-load-unsigned-or-fake-signed-apps-on-ios/. | The IPA still has to be built somewhere (Mac / CI / osxcross) and signed with an Apple ID. This is an install route, not a build route. |

**What the Windows `.bat` can honestly do:** edit code; compile `.metal` →
`.metallib` with Apple's Windows tools; convert DXIL/HLSL with the Metal Shader
Converter; syntax-check C++ files that do **not** include the metal-cpp headers;
drive a remote Mac from Visual Studio. **Correction (2 December 2026):** an
earlier draft claimed the `.bat` could syntax-check C++ against the vendored
metal-cpp headers. That is wrong: the vendored headers include
`<objc/message.h>`, `<objc/runtime.h>` (`NSObject.hpp`, `NSPrivate.hpp`) and
`<CoreFoundation/CoreFoundation.h>` (`NSTypes.hpp`) — Apple SDK headers that do
not exist on Windows. Any translation unit including `<Metal/Metal.hpp>` cannot
be syntax-checked on Windows with a plain Clang.

**What still cannot be done on Windows:** link a runnable Metal binary with
Apple SDK frameworks (except via the osxcross + SDK route above, which still
needs the SDK from Xcode), code signing Apple accepts, notarisation, running or
simulating, and installing to an iOS device except through the sideload path
above.

## Building from Linux — verified options (2 December 2026)

Daniel has access to Linux as well, so the Linux routes are recorded alongside
the Windows ones. Verified against live sources on 2 December 2026.

| Tool | What it actually does | Where to get it / cost / needs | Honest limits |
|---|---|---|---|
| osxcross | macOS cross toolchain for Linux (and *BSD, Android/Termux). Clang/LLVM + cctools-port (`lipo`, `otool`, `nm`, `ar`) + `ld64` + the macOS SDK. Targets arm64, arm64e, x86_64, x86_64h, i386. "Basically everything you can build on macOS with clang/gcc should build with this cross toolchain as well." Can compile **and link a real Mach-O macOS binary** on Linux — including against Metal.framework headers/`.tbd` stubs from the SDK. | Free, open source: https://github.com/tpoechtrager/osxcross. Needs: Clang 3.9+, cmake, git, patch, Python, openssl/lzma/libxml2 dev packages, bash. **The macOS SDK must be packaged from Xcode** (`tools/gen_sdk_package_pbzx.sh` on the `Xcode.xip`) — it cannot be distributed with osxcross for legal reasons; Xcode licence terms apply. | No `.metal` shader compilation (no Apple metal compiler on Linux — see below). No Apple-accepted signing. No running, no device install. The SDK is the single gate: without an Xcode download (free Apple ID) there is no osxcross build at all. |
| cctools-port iOS toolchain | iOS targets from Linux: extract the iPhoneOS SDK from the Xcode `.xip` (needs an Apple ID download; `xar` + `pbzx` to extract), pack it, build the toolchain with `cctools-port/usage_examples/ios_toolchain/build.sh <sdk> arm64`. Produces arm64 iOS binaries on Linux. | Free, open source: https://github.com/tpoechtrager/cctools-port. Procedure documented in the Godot 4.2 docs (up to date): https://docs.godotengine.org/en/4.2/contributing/development/compiling/cross-compiling_for_ios_on_linux.html. osxcross can also be patched for iOS (`-miphoneos-version-min`, `CMAKE_SYSTEM_NAME iOS` — community gist https://gist.github.com/FireMario211/36b86f4ac7f64579d05ad10d4a48d805). | "Not official" (Godot's disclaimer — Apple is restrictive about tools, especially hardware). Same SDK gate as osxcross; same signing/running/install limits. |
| SPIRV-Cross (`spirv-cross --msl`) | Converts SPIR-V → MSL source text. The only shader step available on Linux: CPGE's GLSL shaders compile to SPIR-V (`glslangValidator`), then SPIRV-Cross emits MSL. A real check that the shaders translate — but it produces MSL *source*, not a `.metallib`. | Free, open source (Khronos). In Ubuntu universe: `apt install spirv-cross` (version 2021.01.15+1.3.239.0 in Ubuntu 24.04 noble). Sources: https://sparkles.petar-kirov.dev/research/shading-languages/msl; https://rawframe-project.github.io/maul-rhi/shaders.html. | No `.metallib` without Apple's toolchain. SPIRV-Cross output is a starting point for the `.metal` translation, not a substitute for compiling it. |
| slangc (Slang compiler) | Compiles Slang shaders to SPIR-V and to MSL source. Same position as SPIRV-Cross: MSL text out, `.metallib` still needs `xcrun metal` on a Mac. | Free, open source (shader-slang/slang). Source: https://hex.pm/packages/cauldron_gpu/0.3.1/files/STATE.md. | Only useful if CPGE adopted Slang shaders, which it has not. Recorded so the option is known; not recommended for this port. |
| zsign + libimobiledevice (Linux) | Signs IPAs with a free Apple ID developer certificate (`zsign`) and installs them over USB (`ideviceinstaller` from libimobiledevice, native on Linux). Splice is a cross-platform CLI (Linux/Windows/macOS) that does the whole sideload flow from Linux. | Free, open source. Source: Splice README (https://github.com/franklintra/splice/blob/HEAD/README.md) — "Install apps on your iPhone from Linux, Windows, or macOS". | Free Apple ID limits: ~3 apps, 7-day certificates, re-sign to renew. The IPA must already be built (osxcross, CI, or a Mac). |
| Remote Mac / CI from a Linux host | Same as from Windows: GitHub Actions macOS runners (free for this public repo on standard runners), rented Macs — driven over SSH from Linux exactly as from Windows. | Same sources as the Windows section. | Nothing Linux-specific changes; the Mac still does the building. |
| macOS VM on Linux (OSX-KVM / quickemu) | QEMU/KVM + OpenCore boots a real Apple recovery image; verified Nov 2026 installing macOS Tahoe 26.7.2 on Ubuntu 24.04 / QEMU 8.2. | Free, open source: https://github.com/kholia/OSX-KVM. Sources: https://computingforgeeks.com/how-to-run-macos-on-kvm-qemu/, https://www.ma-no.org/en/software/operating-systems/how-to-install-macos-on-qemu-kvm-in-2026-sequoia-and-tahoe. | **Not a build route.** (1) Licence: macOS SLA §2B(iii) allows VMs only on Apple-branded computers — a Linux PC is outside the grant, a straightforward EULA violation (https://www.bigiron.cc/guides/macos-vms-on-proxmox-the-legality-and-practice-2026). (2) No graphics acceleration — unusable for testing a Metal game. (3) Tahoe 26 is the last Intel macOS, so the method dies after Tahoe. Lab exercise only. |

**What the Linux route changes about the "Mac required" verdict:** it moves it, it
does not remove it. Linux + osxcross + SDK can produce a real, linked Mach-O macOS
binary (and an iOS binary via the cctools iOS toolchain) — further than Windows
gets without the same SDK. What Linux cannot do: compile `.metal` to `.metallib`
(no Apple Metal compiler exists for Linux — the MSL specification page states the
compiler "ships with Xcode and the Metal Developer Tools for Windows", and "no
third-party compiler emits [AIR] directly"); Apple-accepted signing; running;
device install (except the zsign/libimobiledevice sideload path). The design's
runtime-MSL-compile-first choice (see "Shaders" above) is what makes the Linux
route genuinely useful: a Linux-built binary plus shipped `.metal` sources runs
on a Mac with no `.metallib` step at all. The SDK itself still comes from Xcode,
so a Mac (or at least an Xcode download with an Apple ID) is in the loop for
every cross-compile route, and the final proof — first frame, 60 fps, device
install — still needs Daniel's Mac.

**What the Linux VM used for this work can run (checked 2 December 2026):**
`g++ 13.3.0` + `cmake` + `glslangValidator` 15.1.0 are present;
`clang++ 18.1.3` is now installed (it was NOT installed at design time —
it was installed for the host syntax check, `apt-get install -y clang`);
`spirv-cross` 2021.01.15+1.3.239.0 was installed from apt for the V13
check (2 December 2026) and is now present; there is no macOS SDK, no
Xcode, no osxcross. So that VM can do: GLSL → SPIR-V
(`glslangValidator`), SPIR-V → MSL (`spirv-cross --msl`), the metal-cpp
umbrella syntax check with Clang, and pure-C++ syntax checks of files that
do not include metal-cpp headers. It cannot do: osxcross builds (missing
SDK), `.metallib`, signing, running, or device install. Daniel's own
Linux machine has the same SDK gate — everything else is apt-installable;
the SDK needs an Xcode `.xip` download (free Apple ID) and packaging.

**Linux host check — `Metal/check_linux_host.sh` (created 2 December
2026):** the design proposal above is now a real script. Run it from the
repo root:

```sh
bash Metal/check_linux_host.sh            # detection only, no build
bash Metal/check_linux_host.sh --install  # also apt-install spirv-cross / glslang if missing (asks first)
```

It detects `osxcross` + packaged SDK, `spirv-cross`, and
`glslangValidator`, offers to install the apt packages, and **asks Daniel
where to put the osxcross toolchain** before choosing a path (default
`$HOME/osxcross/target`; the install-location rule, 2 December 2026). It
must never download Xcode or an SDK itself — the SDK comes from Daniel's
Apple ID download, and the script only points at the packaged result.
On this VM (2 December 2026) it reports: `[1]` SPIRV-Cross MSL generation
— `glslangValidator` found, `spirv-cross` now installed; `[2]` osxcross —
MISSING, **BLOCKED — no SDK** (recorded as blocked, not a pass or a fail);
`[3]` pure-C++ syntax checks — `clang++` found, metal-cpp TUs cannot be
checked without the SDK.

## What still needs a Mac, on every route

- The final proof: first frame, 60 fps measurement, iOS device install. No
  host-side check substitutes for it.
- Apple-accepted code signing and notarisation (`codesign`, `security`,
  `notarytool`).
- The macOS / iOS SDK itself — it ships inside Xcode.
- Running or simulating (iOS Simulator is a Mac app; a macOS VM on non-Apple
  hardware is unlicensed and has no GPU acceleration).

## What compiles where and on which host

| Host | What compiles / runs | What it proves | What it cannot do |
|---|---|---|---|
| **Mac + Xcode** (the real build host) | Everything: `Metal/cmake-build-macos.sh`, `Metal/cmake-build-ios.sh` — full C++ + `.mm` + `.metal` → `.metallib`, bundle, sign, run, install | The only proof that counts: first frame, 60 fps, device install | Nothing missing — this is the reference |
| **Windows** (`Metal/cmake-build-metal.bat`) | `.metal` → `.air` → `.metallib` (Metal Developer Tools for Windows); DXIL/HLSL → Metal (Shader Converter); C++ syntax checks for files that do **not** include metal-cpp headers (Windows Clang) | Shaders compile; pure-C++ files parse | Link, bundle, sign, notarise, run, install. No Metal runtime/driver, no Xcode, no Apple SDKs. A TU including `<Metal/Metal.hpp>` cannot be syntax-checked (needs `<objc/runtime.h>` + `<CoreFoundation/...>`) |
| **Linux VM / Linux machine** (`Metal/check_linux_host.sh`) | GLSL → SPIR-V → MSL (`glslangValidator` + `spirv-cross --msl`); metal-cpp umbrella syntax check (Clang `-fblocks` + `Metal/vendor/`); pure-C++ syntax checks; osxcross Mach-O compile + link **if** a packaged SDK exists | Shaders translate; headers parse; (with SDK) C++ compiles + links to a Mach-O binary | `.metallib` (no Apple Metal compiler on Linux); signing; running; device install. Without the SDK, osxcross is blocked — recorded as blocked, never as pass/fail |
| **GitHub Actions macOS runners** | Full Mac build in CI (free for this public repo on standard runners) | The build, on a real Mac | The game running on Daniel's desk; device testing still needs a device |
| **Rented Mac** (MacStadium / MacinCloud / AWS EC2 Mac / Scaleway) | Full Mac build, remotely | The build, on a real Mac | Nothing missing except physical-device handling |

**Reporting rule (applies to every row):** a Linux cross-compile pass is
reported as "Linux cross-compile: macOS/iOS Mach-O links, 0 errors
(osxcross, SDK <version>)" — never as a Mac build, never as a first frame,
never as 60 fps. A Windows shader pass proves the shaders compile, not
that the engine builds. A VM pass is never presented as a Windows pass
(the `getpid` lesson: a fix that passed on NDK r27c failed on Daniel's
NDK r30).

## Updating dependencies (2 December 2026)

Daniel's rule (2 December 2026 ~20:00 AEDT): when a dependency needs
updating, the scripts must say so plainly, with clear instructions on
what needs to be changed. Every script the Metal pile touched carries a
`DEPENDENCY SECTION` at the top (pinned version / URL / where used /
exactly what to change when it moves), and every download failure names
the variable/line to change via `_dep_update_note()` (Apple scripts) or
the `_download` hint (Android scripts). Never a bare `curl` failure with
no guidance.

**How to tell a dependency needs updating:** a download fails with a 404
or a checksum/version mismatch (the URL moved — Google and Apple rename
packages without notice); a new SDK/toolchain version appears and the
pinned one is no longer served; or the dep-check prints its
"pinned-version/URL failure" note naming the variable. Do not guess — the
failing URL or the check's own note tells you which entry below applies.

**Step-by-step (the same for every dependency):**

1. Find the entry below, open the named file, change the named variable
   (and only it — do not restructure the check).
2. Re-run the dep-check: Mac — `Metal/cmake-build-macos.sh` (it runs
   `check_metal_deps` before CMake; a failure there stops the build
   before CMake runs); Linux host — `bash Metal/check_linux_host.sh`;
   Android — `Linux/cmake-build-android.sh` (same: check before CMake).
3. Success looks like: `Dependency check: all required Apple dependencies
   present.` (Mac) / the Linux host check printing `OK` for the item /
   the Android check proceeding to CMake configure with no `ERROR:` line.
   A failure prints the exact manual fix line — follow it, do not work
   around it in the engine code.

### Apple dependencies (`Metal/check_metal_deps.sh` — dependency section at the top)

| Dependency | Pinned now | File + variable/line to change | Verify |
|---|---|---|---|
| Xcode (full `Xcode.app`, not CLT) | major `26` | `Metal/check_metal_deps.sh`: `XCODE_MIN_MAJOR=26` (near the top, under the DEPENDENCY SECTION). Also `_xcode_missing_steps()` prints the version in its install steps — it reads the same variable, nothing else to change. | Re-run the dep-check; `xcodebuild -version` must report ≥ the new major. Xcode itself is never downloaded by a script (App Store / Apple Developer download, Apple ID + licence acceptance). |
| Metal Toolchain (Xcode 26+ component) | Xcode `26.x` (`METAL_TOOLCHAIN_PINNED_XCODE`), component `MetalToolchain` (`METAL_TOOLCHAIN_COMPONENT`) | `Metal/check_metal_deps.sh`: `METAL_TOOLCHAIN_PINNED_XCODE` / `METAL_TOOLCHAIN_COMPONENT` (pinned versions at the top) **and** the `xcodebuild -downloadComponent ${METAL_TOOLCHAIN_COMPONENT}` line in `_metal_toolchain_install()` (dependency section entry 9). If Apple renames the component, change both places. | Re-run the dep-check; success is `xcrun -sdk macosx metal --version` working (the check prints `Metal Toolchain present`). |
| CMake ≥ 3.20 | `3.20` (`CMAKE_MIN_VERSION`); download page `https://cmake.org/download/` (`CMAKE_DMG_URL` / `CMAKE_PKG_URL`) | `Metal/check_metal_deps.sh`: `CMAKE_MIN_VERSION`, `CMAKE_DMG_URL`, `CMAKE_PKG_URL` (top of file). Also bump `cmake_minimum_required(VERSION 3.20)` in `Metal/CMakeLists.txt` (its dependency section, item 1, says so). | Re-run the dep-check; it re-verifies `cmake --version` after install and fails with the exact manual fix line if still missing. |
| iOS SDK / simulator runtimes | Ships inside Xcode (no pin) | Nothing pinned — covered by the Xcode check. If a runtime is missing, install it in Xcode → Settings → Platforms; the check prints that path. | `xcrun --sdk iphoneos --show-sdk-path` must print a path. |
| Signing identity / provisioning (device builds only) | None (user-supplied) | Nothing pinned — the check never creates or selects an identity. Pass `DEVELOPMENT_TEAM=<your 10-character Team ID>` (env or `-D`) and create the identity in Xcode → Settings → Accounts or the Apple Developer portal. | `security find-identity -v -p codesigning` must list the identity. |
| `rsync` (asset sync) | Ships with macOS (no pin) | Nothing pinned. If missing, `brew install rsync` only with the user's agreement on location (Homebrew prefix). | `command -v rsync`. |

### Apple CMake / toolchain (`Metal/CMakeLists.txt`, `Metal/toolchain-apple.cmake`)

| Dependency | Pinned now | File + variable/line to change | Verify |
|---|---|---|---|
| Deployment floor | macOS `12.0` / iOS `15.0` | **All three, by hand:** `CPGE_MACOS_DEPLOYMENT_TARGET` / `CPGE_IOS_DEPLOYMENT_TARGET` in `Metal/CMakeLists.txt` (dependency section, item 2) **and** in `Metal/toolchain-apple.cmake:101-105` (`CMAKE_OSX_DEPLOYMENT_TARGET` defaults `"12.0"` / `"15.0"`) **and** in the two drivers (`Metal/cmake-build-macos.sh`, `Metal/cmake-build-ios.sh`). See "Deployment-target floor" above. | Re-run a macOS + an iOS configure; the toolchain prints `Deploy target  : <version>` — both must show the new floor. |
| metal-cpp headers (vendored) | 136 `.hpp` (Foundation, Metal, MetalFX, QuartzCore) | Replace the vendored headers in `Metal/` (Daniel manages them); verify the version matches the Xcode SDK targeted (`Metal/CMakeLists.txt` dependency section, item 3). Nothing to change in the scripts. | Re-run the host umbrella syntax check (below) and a Mac configure. |
| GLM (vendored) | 0.9.9.8 in `include/glm/` | Daniel replaces `include/glm/`; nothing to change in any script (`Metal/CMakeLists.txt` dependency section, item 4). | The vendored-GLM check in `Metal/CMakeLists.txt` fails fast if `include/glm/glm.hpp` is missing. |
| Metal compiler `metal` / `metallib` | Ships in Xcode (no pin) | If Apple renames the tools, change the `xcrun -sdk <sdk> metal` lines in the shader step in `Metal/CMakeLists.txt` (dependency section, item 5). | Re-run a macOS build; the shader step must produce the `.metallib`. |

### Windows host (`Metal/cmake-build-metal.bat` — DEPENDENCY SECTION at the top)

| Dependency | Pinned now | File + variable/line to change | Verify |
|---|---|---|---|
| Metal Developer Tools for Windows | 4.0 (current at research time, 2 Dec 2026) | `Metal/cmake-build-metal.bat`: the tool names in `:find_mdt` and the printed steps in `:mdt_missing_steps` (dependency 1). The tools are behind an Apple ID login — the script detects them, never downloads them. Set `METAL_TOOLS_DIR` to the install folder once installed. | Run `Metal\cmake-build-metal.bat shaders` on Daniel's Windows machine; it must print `Metal Developer Tools found:` and produce `.metallib` files. |
| Metal Shader Converter for Windows | Ships with the Game Porting Toolkit (SM 6.0–6.6) | `Metal/cmake-build-metal.bat`: the tool name in `:do_convert` (dependency 2). | `Metal\cmake-build-metal.bat convert` must find `metal-shader-converter.exe` or print the skip note. |
| Clang for Windows | Any recent LLVM Clang (no pin) | `Metal/cmake-build-metal.bat`: the syntax-check flags in `:do_syntax` (dependency 3). | `Metal\cmake-build-metal.bat syntax` must find `clang++` on PATH or print the install note. |
| metal-cpp headers (vendored) | 136 `.hpp` | Daniel replaces the vendored headers; nothing to change in the `.bat` (dependency 4). | Host umbrella check (below). |

### Linux host (`Metal/check_linux_host.sh` — DEPENDENCY SECTION at the top)

| Dependency | Pinned now | File + variable/line to change | Verify |
|---|---|---|---|
| osxcross | Latest from git (no release pin — built from source) | `Metal/check_linux_host.sh`: if osxcross changes its build procedure, change the printed steps in `_osxcross_missing_steps()` (dependency 1). Install location default `OX_DEFAULT_TARGET="${HOME}/osxcross/target"` — the script asks before choosing a path. | `bash Metal/check_linux_host.sh` — `[2]` must report osxcross found. |
| macOS SDK, packaged from Xcode | Any `MacOSX*.sdk.tar.xz` packaged from an `Xcode.xip` | **NEVER downloaded by any script.** Package it by hand (`tools/gen_sdk_package_pbzx.sh` on the `Xcode.xip`) and put it in osxcross `tarballs/`. If osxcross changes the SDK packaging layout, change `_sdk_present()` in `Metal/check_linux_host.sh` (dependency 2). | `bash Metal/check_linux_host.sh` — `[2]` must report the SDK path, not `BLOCKED — no SDK`. |
| SPIRV-Cross / glslangValidator | apt packages (`spirv-cross` 2021.01.15+1.3.239.0 in Ubuntu 24.04 noble; `glslangValidator` 15.1.0) | Distro packages — update nothing in the script. Install with `apt install spirv-cross` (or re-run the host check with `--install`). | `spirv-cross --version` / `glslangValidator --version`; re-run the V13 check (`glslangValidator -V` → SPIR-V → `spirv-cross --msl`). |

### Android (JDK / NDK / SDK — `Linux/cmake-build-android.sh`, `Android/build-dex.sh`, `Android/package-apk.sh`)

| Dependency | Pinned now | File + variable/line to change | Verify |
|---|---|---|---|
| Temurin JDK | Major `17`, install dir `jdk-17.0.21.1+2` | `JDK_MAJOR="17"` / `JDK_INSTALL_DIR="jdk-17.0.21.1+2"` in `Linux/cmake-build-android.sh` **and** in `Android/build-dex.sh` **and** in `Android/package-apk.sh` (all three must agree). Bump `JDK_MAJOR`, rename `JDK_INSTALL_DIR` to the new dir name, re-run the check. Download URL: `https://api.adoptium.net/v3/binary/latest/<JDK_MAJOR>/ga/<os>/x64/jdk/hotspot/normal/eclipse`. | Re-run `Linux/cmake-build-android.sh` (check before CMake); a missing JDK downloads Temurin and the check exits 0 with `JAVA_HOME` on the new dir. |
| Android NDK | r27c (`27.2.12479018`) | `NDK_PKG="android-ndk-r27c"` / `NDK_VERSION="27.2.12479018"` in `Linux/cmake-build-android.sh`. | Re-run the Android check; it downloads the new NDK if missing. **Daniel's machine runs NDK r30** — a VM pass on r27c is not a pass on his NDK r30 (the `getpid` lesson). |
| cmdline tools | `11076708` (SOFT — nothing uses `sdkmanager`) | `CMDLINE_TOOLS_VERSION="11076708"` in `Linux/cmake-build-android.sh`. Windows URL uses `win`, Linux uses `linux` (`commandlinetools-<win|linux>-<ver>_latest.zip`) — the 26 November 2026 404 was this exact distinction. | Re-run the Android check; a failed download now warns and the build continues. |
| build-tools | r34 / `34.0.0` | `BUILD_TOOLS_VERSION="34.0.0"` / `BUILD_TOOLS_PKG="build-tools_r34"` in `Linux/cmake-build-android.sh`, **and** `ANDROID_BUILD_TOOLS_VERSION` in `Android/build-dex.sh` and `Android/package-apk.sh`. Bump all three (and `BUILD_TOOLS_PKG` when the r-number moves). | Re-run the Android check + a debug build; the APK must still package (aapt2/apksigner from the new build-tools). |
| Android platform | android-34 (`platform-34-ext12_r01.zip`) | `PLATFORM_API="34"` / `PLATFORM_PKG="platform-34-ext12_r01"` in `Linux/cmake-build-android.sh`, **and** the `android-34` default in `Android/build-dex.sh` and `Android/package-apk.sh`. | Re-run the Android check + a debug build. |
| platform-tools (adb) | Latest (SOFT — adb / device install only) | No version pinned: the URL is `latest` by design. Nothing to change. | `adb devices` lists the device. |
| CMake / make / curl | Any (no pin) | Update nothing: no version is pinned. | — |
| glslangValidator (Android check) | apt package (SOFT) | Update nothing: distro package. | — |

## Verification status (2 December 2026)

**Not yet verified with a real Mac build.** The implementation landed
2 December 2026 (unpushed pile, awaiting Daniel's review), but no macOS
or iOS build has compiled on any machine, no first frame has presented,
no 60 fps measurement exists. What has been verified, on the Linux VM
(2 December 2026, verification worker F):

- **Scripts parse:** `bash -n` clean on all eight scripts the pile
  touched or created (`Metal/check_metal_deps.sh`,
  `Metal/check_linux_host.sh`, `Metal/cmake-build-macos.sh`,
  `Metal/cmake-build-ios.sh`, `Linux/cmake-build-android.sh`,
  `Linux/cmake-build.sh`, `Android/build-dex.sh`,
  `Android/package-apk.sh`, plus `Linux/reset.sh`). The Windows `.bat`
  is read-through-verified only (all labels present, `call :label` /
  `exit /b` balanced) — no `cmd.exe` exists on the VM, so it cannot be
  executed here; Daniel's Windows machine runs it.
- **`_ask_install_path()` stdout leak fixed:** its informational lines
  went to stdout, so the `$(...)` capture at the CMake-install call site
  (`Metal/check_metal_deps.sh:474`) swallowed them into the prefix
  variable. They now go to stderr (same pattern as
  `_pick_xcode_for_toolchain`); verified by a harness run of the
  CMake-install path (captured prefix exactly `/usr/local`,
  non-interactive run). The identical copy in
  `Metal/check_linux_host.sh` had the same leak and was fixed the same
  way.
- **Host syntax check (metal-cpp umbrella):** one TU including all four
  umbrellas (`Foundation`, `QuartzCore`, `Metal`, `MetalFX`) with the
  private-implementation defines — `clang++ 18.1.3 -std=c++17
  -fsyntax-only -fblocks -Wno-elaborated-enum-base -I Metal -I
  Metal/vendor -I Metal/vendor/host` — **passes, exit 0, no
  diagnostics**. (`g++` fails on the Objective-C Blocks syntax in
  `NSNotification.hpp` — a compiler limit, not a missing header; use
  Clang `-fblocks`.)
- **Pure-C++ headers that avoid metal-cpp headers syntax-check clean:**
  `METALRenderer.h` (with `-D__USE_METAL__` — it fails standalone only
  because `Camera` needs the renderer define, as expected),
  `METALCamera.h`, `macos-metal-render.h`, `ios-metal-render.h`,
  `AppleApp.h`, `RecordingGate.h`.
- **SPIRV-Cross MSL generation (V13):** `spirv-cross` 2021.01.15+1.3.239.0
  installed from apt (one attempt, succeeded); `glslangValidator` →
  SPIR-V → `spirv-cross --msl` produces MSL text for
  `ModelVertex.vert` (69 lines) and `ModelPixel.frag` (163 lines) — the
  shaders translate. Note: the SPIRV-Cross MSL reflects the Vulkan GLSL
  subset (5 textures, 2 UBOs); the `.metal` translations carry the fuller
  binding set (6 textures + planar map, shadow buffer, `ProcessLight`) —
  translation completeness against the engine's Metal argument-buffer
  layout is a Mac-side check. This proves translation, not compilation;
  `.metallib` still needs Apple.
- **osxcross (V14): blocked — no SDK.** No osxcross, no packaged macOS
  SDK anywhere on the VM (checked `/home`, `/opt`, `/usr/local`, PATH).
  Recorded as blocked, not as a pass or a fail.
- **Vendor include-path rule:** `Metal/CMakeLists.txt` does NOT add
  `Metal/vendor` to its include path (include dirs are `${SRC_DIR}`,
  `${SRC_DIR}/include`, `${SRC_DIR}/nlohmann`, `${SRC_DIR}/Metal` only)
  — host-only headers, no fix needed.
- **Guard audit G1–G13: passes** (2 December 2026). Every new Apple
  branch guarded; iOS tested first in every pile-added chain (all
  pile-added `PLATFORM_MACOS` occurrences are either in `||` with
  `PLATFORM_IOS` listed first or genuinely macOS-only arms that cannot
  shadow iOS); every `PLATFORM_APPLE`-only test audited (all intentional
  — both Apple platforms); no Apple API in unguarded added lines; no new
  pure virtual in `Renderer.h`; no Apple files in shared source lists
  (root CMake diff is the one-line `FATAL_ERROR` message only;
  `Linux/CMakeLists.txt` and `cmake-build.bat` diffs contain zero Metal
  content — they are earlier pushed work, and the local clone's HEAD is
  stale vs remote Phase2 head `5a5a9486`); `main.cpp` chain order
  preserved with the final `#else` stub intact; `TTSManager.cpp` chain
  WINDOWS / ANDROID / APPLE / `#else` Linux eSpeak intact;
  `KeyboardHandler.h` detection replaced with `#include "Platform.h"`,
  no `__iOS__` arm, no Carbon includes; no `apple-screenrecorder.*`, no
  `AVFoundation`/`VideoToolbox` in recorder files; `Vectors.h`
  untouched. Two pre-existing notes, not pile failures:
  `GamingAI.h:46-57` re-derives `PLATFORM_*` like `Vectors.h` (same
  leave-alone treatment, flagged for a later cleanup), and
  `MoviePlayer::Reset()`'s macOS-only arm leaves iOS on the `#else`
  "Unsupported platform" arm (pre-existing scaffolding). Design-form
  deviations, not guard violations: `main.cpp` uses single
  `PLATFORM_APPLE` entry/pump arms instead of separate IOS/MACOS arms
  (the split lives in `AppleApp.mm`); `RendererFactory.cpp` uses
  `(PLATFORM_APPLE || PLATFORM_IOS)` (redundant now that `PLATFORM_APPLE`
  covers iOS, harmless).
- **Linux + Android re-verification after the shared-file touches
  (2 December 2026, this VM — g++ 13.3.0, NDK r27c):**
  `Linux/cmake-build.sh opengl debug` — **exit 0, 0 errors, 0 warnings**;
  `Linux/cmake-build.sh vulkan debug` — **exit 0, 0 errors, 0 warnings**;
  `Linux/cmake-build-android.sh vulkan debug` — **exit 0, 0 errors, 0
  warnings**, APK `Android/cpge-vulkan-debug.apk` 166,471,017 B, 145
  files, apksigner-verified **v2+v3** (`classes.dex` built, 5,316 B;
  device install skipped with a note — no devices in this VM, never
  fails the build). Version run-dirt reverted to v0.1.1963 afterwards
  (`Version.id`, `BuildInfo.h` `CURRENT_BUILD`, `ReleaseInfo.md` line 6
  all back at 1963). **A VM pass is not a pass on Daniel's Windows
  machine or his NDK r30** — Windows VS2022 compile + Windows build run
  are Daniel's, and his NDK r30 (vs this VM's r27c) is the toolchain
  that caught the `getpid` failure last time.
- **Recording feature, static halves (V10 / P5–P7):** config field +
  load + save present, not checksummed; menu toggle + dynamic labels
  present; HOME-toggle start gate and the runtime gate at every
  `CaptureFrame` call site present (DX11, DX12, OpenGL, Vulkan — both
  recorders; Metal has `Update` + `ConsumeStopRequest` but no
  `CaptureFrame` overload yet). P1–P4 need real fps on Daniel's
  Mac/device — not verifiable on the VM.

**Host-check findings — FOUND and FIXED 2 December 2026:** found by host syntax-checking the full Metal `.cpp` files with the vendored headers (verification worker F), fixed the same day (fix worker F2). Each item below now carries its fix:

1. **`BOOL` redefinition — every Metal TU.** `Platform.h:67` defines
   `using BOOL = int;` under `#if !defined(PLATFORM_WINDOWS)` (so on
   Apple too), while Apple's verbatim `objc.h` (`Metal/vendor/objc/objc.h:88`,
   objc4-951.7) defines `typedef signed char BOOL;`. Any TU including
   both `Platform.h` (via `Includes.h`) and a metal-cpp header fails —
   confirmed in all 7 Metal/WinSystem TUs (`METALRenderer.cpp`,
   `METAL_RenderFrame.cpp`, `METALModels.cpp`,
   `macos-metal-render.cpp`, `ios-metal-render.cpp`,
   `WinSystemMacOS.cpp`, `WinSystemIOS.cpp`). The real Xcode SDK's
   `objc.h` defines `BOOL` the same way, so this is a real Apple-build
   failure, not a host artifact.
2. **`NS::Size` does not exist in metal-cpp** — `WinSystemMacOS.cpp:79`
   and `WinSystemIOS.cpp:76` write `const NS::Size size =
   layer->drawableSize();`, but `CAMetalLayer::drawableSize()` returns
   `CGSize` (`Metal/QuartzCore/CAMetalLayer.hpp:55`) and there is no
   `NS::Size` in the vendored tree. Fix: `const CGSize size = ...`.
3. **`GLuint` has no provider in a Metal-only build** — `Models.h:493-505`
   uses `GLuint` in the `#elif defined(__USE_OPENGL__) ||
   defined(__USE_METAL__)` arm, but `GLuint` is only provided under
   `__USE_OPENGL__` (GLEW on Linux, GLES3 on Android, Windows SDK on
   Windows). The Apple build defines only `__USE_METAL__`
   (`Metal/CMakeLists.txt:108`), and `Models.cpp` is in the Apple build
   list — every TU including `Models.h` fails on a Mac.
4. **Wrong MetalFX include path** — `METAL_RenderFrame.cpp:68` and
   `METALModels.cpp:39` do `#include "Metal/MetalFX.hpp"`; no such file
   exists (the real file is `MetalFX/MetalFX.hpp`). Fix:
   `#include <MetalFX/MetalFX.hpp>`.
5. **`METALRenderer.cpp` externs** — line 94 `extern WinSystem sysUtils;`
   (no `WinSystem` type exists; the global is `SystemUtils sysUtils;`,
   `main.cpp:191`, and the Vulkan/OpenGL renderers declare `extern
   SystemUtils sysUtils;`); lines 95–96 use `ScreenRecorder` /
   `GameplayRecorder` without `#include "ScreenRecorder.h"` (the Vulkan
   renderer includes it); line 96 `GameplayRecorder` is not a type at all
   — `gameplayRecorder` is a `ScreenRecorder`
   (`ScreenRecorder.h:346`).

**Fix state (2 December 2026, fix worker F2 — all five fixed, re-verified on the host):** (1) `BOOL` is now guarded with `#if !defined(PLATFORM_APPLE)` in `Platform.h` (Apple keeps the SDK's `BOOL`; the only Apple-reachable uses are ObjC method/block types in `AppleApp.mm`, which require it; Linux/Android/Windows keep the `int` alias). (2) Both `WinSystem` files now use `CGSize`. (3) `Models.h` has a `__USE_METAL__` arm defining `using GLuint = unsigned int;` (the exact GL typedef, struct layout identical). (4) Both includes are now `#include <MetalFX/MetalFX.hpp>`. (5) `METALRenderer.cpp` now includes `ScreenRecorder.h` and declares `extern SystemUtils sysUtils;` / `extern ScreenRecorder gameplayRecorder;`.

**Metal-cpp naming sweep (fix worker F3, 2 December 2026):** the full-TU host checks found 62 more errors in the three Metal TUs — ObjC-selector-style calls the vendored metal-cpp does not have (`newLibraryWithURL/Source` → `newLibrary`, `newFunctionWithName` → `newFunction`, `newBufferWithBytes/Length` → `newBuffer`, `newTextureWithDescriptor` → `newTexture`, `renderCommandEncoderWithDescriptor` → `renderCommandEncoder`, `setAddressModeU/V/W` → `setS/T/RAddressMode`), plus a `wstring` → `LPCWSTR` lifetime fix, `textureCubeDescriptor` 3-arg form with explicit `setMipmapLevelCount`, `setStorageMode(MTL::StorageModeShared)`, `replaceRegion` 4-arg overload, missing externs now shared in `METALRenderer.h` (including the `LightManager` → `LightsManager` typo), `Blit2DObjectToSize` → Metal `Blit2DObjectToSizeWithAlpha(..., 1.0f)`, and `MetalAlignUp` moved to `METALRenderer.h`. Re-verification: **0 errors in each TU** (`clang++ -std=c++17 -fsyntax-only -fblocks -Wno-elaborated-enum-base -D__APPLE__ -U__linux__ -D__USE_METAL__`, exit 0 each; logs `/tmp/f3verify/`; re-checked by the coordinator). The full-TU host checks prove parsing/type-correctness only — the real macOS/iOS compile + link + first frame still need Daniel's Mac.

**Host artifacts (NOT defects):** `AppleApp` undeclared on the host
(`AppleApp.h` contents are guarded by `PLATFORM_APPLE`, undefined on
Linux — defined on a Mac); `CoreGraphics/CGDisplay.h` and
`CoreText/CoreText.h` not found (real SDK headers, deliberately not
vendored); `METALRenderer.h` failing standalone without
`-D__USE_METAL__` (expected — `Camera` needs the renderer define).

**Run-dirt restored (2 December 2026, fix worker F2):** the working-tree `GameConfig.cfg` had been rewritten by an earlier engine run (md5 `f09097e0c150f02b1d8631eed3ee3838`, build 1967 settings, no `enableRecording` key) and the installed binary reported a checksum mismatch against it. Restored from HEAD (`git checkout HEAD -- GameConfig.cfg`, contents never hand-edited) — md5 is now `9bca8cfe6d0cc4d0bfd60923c670a347`, the reference, and the file is clean in `git status`.

What still needs Daniel's Mac (unchanged): the final proof (first frame,
60 fps, iOS device install), Apple-accepted code signing and notarisation,
and the macOS/iOS SDK itself. What still needs Daniel's Windows machine:
the VS2022 compile + Windows build run after these shared-file touches,
and the first real run of `Metal\cmake-build-metal.bat`.
