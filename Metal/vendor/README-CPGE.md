# Metal/vendor/ — Apple headers vendored for host-side compilation (CPGE)

**Date:** 2 December 2026
**Status:** vendored for host syntax-checking only. Nothing here is used by a
real macOS/iOS build: on a Mac, or under osxcross with a packaged SDK, the
real Xcode SDK headers are used instead and this directory must NOT be on
the include path. The macOS/iOS SDK itself is NOT vendored here and never
will be — it ships inside Xcode (see "What still needs a Mac" below).

## Why this directory exists

The vendored metal-cpp headers in `Metal/` (`Foundation/`, `Metal/`,
`MetalFX/`, `QuartzCore/`) include Apple SDK headers that exist on
neither Windows nor plain Linux:

- `<objc/message.h>`, `<objc/runtime.h>` (`NSObject.hpp`, `NSPrivate.hpp`,
  `MTLPrivate.hpp`, `MTLFXPrivate.hpp`, `CAPrivate.hpp`)
- `<CoreFoundation/CoreFoundation.h>` (`NSTypes.hpp`, `MTLDrawable.hpp`,
  `MTLCommandBuffer.hpp`, `MTL4CommitFeedback.hpp`)
- `<mach/mach.h>`, `<mach/task.h>` (host shim — `ExceptionHandler.h` Apple arm
  includes both; `task.h` added 2 Dec 2026 after the host check proved
  `METALRenderer.cpp` / `METAL_RenderFrame.cpp` fail without it; the engine
  uses no `task_*` symbol), `<dispatch/dispatch.h>`, `<IOSurface/IOSurfaceRef.h>`,
  `<simd/simd.h>`, `<CoreGraphics/CGGeometry.h>`,
  `<CoreGraphics/CGColorSpace.h>`, `<TargetConditionals.h>`,
  `<Availability.h>`, `<AvailabilityMacros.h>`

Without them no translation unit that includes metal-cpp can even be
syntax-checked on a Windows/Linux host (METAL_DESIGN.md §14, correction
2 Dec 2026). This directory supplies the smallest set that makes the
vendored metal-cpp tree parse on a host, from legitimate open-source
Apple releases where they exist, plus clearly-marked CPGE-written shims
where no standalone open-source form exists.

## Layout — how to include it

```
Metal/vendor/
  objc/             Apple objc4 headers (real, verbatim — see §1)
  CoreFoundation/   Apple CF headers (real, verbatim — see §2)
  host/             CPGE-written host shims (see §3) + Apple's CF-Lite
                    TargetConditionals.h (verbatim — see §3)
```

Host syntax check (Linux; Windows/Git Bash is the same shape):

```
g++ -std=c++17 -fsyntax-only -I Metal -I Metal/vendor -I Metal/vendor/host <tu>.cpp
```

or with Clang (required for the Blocks syntax in
`Metal/Foundation/NSNotification.hpp` — see "Limits"):

```
clang++ -std=c++17 -fsyntax-only -fblocks -Wno-elaborated-enum-base -I Metal -I Metal/vendor -I Metal/vendor/host <tu>.cpp
```

- `-I Metal/vendor` resolves `<objc/...>` and `<CoreFoundation/...>`.
- `-I Metal/vendor/host` resolves the top-level SDK headers
  (`Availability.h`, `AvailabilityMacros.h`, `TargetConditionals.h`)
  and the `mach/`, `dispatch/`, `IOSurface/`, `simd/`, `CoreGraphics/`
  subdirectories.
- The Apple build (`Metal/CMakeLists.txt`) must NOT add either directory:
  it uses the SDK include directories from Xcode. If both were on the
  path, the host shims would shadow real SDK headers.

## §1. objc/ — real Apple headers (verbatim)

| File | Source | Version | Licence |
|---|---|---|---|
| `objc.h`, `objc-api.h`, `runtime.h`, `message.h` | `github.com/apple-oss-distributions/objc4`, tag `objc4-951.7` (commit `ebfe77e64331034c867285a95d3ac205203291d5`); `opensource.apple.com/tarballs/objc4/` now redirects there | objc4-951.7 (latest tag at vendoring, 2 Dec 2026) | Apple Public Source License 2.0 — see `objc/APPLE_LICENSE` (verbatim copy from the release) |
| `APPLE_LICENSE` | same release | — | APSL 2.0 |

- Downloaded 2 Dec 2026 from
  `https://codeload.github.com/apple-oss-distributions/objc4/tar.gz/refs/tags/objc4-951.7`
  (HTTP 200, 640,787 bytes).
- Tarball SHA-256:
  `8631c473994e2d53b3baf590b46063ae06feb3532c23c004aad545b533a9cc23`
  (no checksum is published by Apple/GitHub for codeload tarballs; the
  tag commit above is the pin — re-download the tag and compare).
- Only the four headers metal-cpp includes were vendored (the full
  objc4 tree is the runtime implementation, not headers for embedding).
- These headers are used verbatim. They need `<Availability.h>`,
  `<AvailabilityMacros.h>` and `<TargetConditionals.h>`, which are NOT
  in objc4 — those come from `host/` (§3).

**TO UPDATE:** when a newer `objc4-*` tag appears, download that tag's
tarball, replace the four headers, update the version/commit/SHA-256
rows above, and re-run the host syntax check. If Apple ever ships
`Availability.h`/`TargetConditionals.h` in objc4, delete the matching
`host/` shims.

## §2. CoreFoundation/ — real Apple headers (verbatim)

| File | Source | Version | Licence |
|---|---|---|---|
| `CoreFoundation.h` + all 74 other `*.h` (the complete public + private header set of the release; `.c` files NOT vendored — headers only) | `github.com/apple-oss-distributions/CF`, tag `CF-1153.18` (commit `dc54c6bb1c1e5e0b9486c1d26dd5bef110b20bf3`); Apple stopped shipping CF tarballs on opensource.apple.com and publishes CF here instead | CF-1153.18 (latest tag at vendoring, 2 Dec 2026; version confirmed in `CFVersion.c`: `kCFCoreFoundationVersionNumber = 1153.18`) | Apple Public Source License 2.0 — see `CoreFoundation/APPLE_LICENSE` (verbatim copy from the release) |
| `APPLE_LICENSE` | same release | — | APSL 2.0 |

- Downloaded 2 Dec 2026 from
  `https://codeload.github.com/apple-oss-distributions/CF/tar.gz/refs/tags/CF-1153.18`
  (HTTP 200, 1,024,202 bytes).
- Tarball SHA-256:
  `0b5c792b8d480d44a453352e8b32ade59ec085f5370d82f4fe34dc6635815204`
  (no published checksum; the tag commit above is the pin).
- What metal-cpp actually uses from here is tiny — `CFTimeInterval`
  (`CFDate.h`, a `double`) and `__CFStringMakeConstantString`
  (`CFString.h`) — but the umbrella `CoreFoundation.h` pulls in the
  whole set, so the whole set is vendored rather than a fragile
  hand-computed closure. The headers are used verbatim; no `.c` file
  is vendored because nothing here is ever linked on the host (the
  real CoreFoundation framework is linked on Apple).
- `CoreFoundation/TargetConditionals.h` is Apple's own CF-Lite copy
  ("For CF on Linux ONLY"); it is also copied verbatim to
  `host/TargetConditionals.h` so the top-level `#include
  <TargetConditionals.h>` resolves — the two copies are identical, and
  if CF is updated the `host/` copy must be re-copied from it.

**TO UPDATE:** when a newer `CF-*` tag appears, download that tag's
tarball, replace the `*.h` files, update the version/commit/SHA-256
rows above, re-copy `TargetConditionals.h` to `host/`, and re-run the
host syntax check. Note the CF project is effectively abandoned
upstream (post-2015 commits are metadata-only re-imports); do not
expect frequent updates.

## §3. host/ — CPGE-written shims (NOT Apple headers)

Each file says so in its header comment. They exist only because the
real headers ship inside Xcode and have no standalone open-source
form usable here. Every shim declares the minimum the vendored
metal-cpp tree uses, and each comment records what the real SDK
declares so a divergence can be spotted. Never extend a shim with
real SDK content: if a new Apple header needs a symbol that is not
here, that header belongs to the SDK, not here.

| File | What it stands in for | What metal-cpp uses from it |
|---|---|---|
| `host/TargetConditionals.h` | **Verbatim Apple file** — copy of `CoreFoundation/TargetConditionals.h` (CF-Lite, "For CF on Linux ONLY"): `TARGET_OS_MAC 0`, `TARGET_OS_LINUX 1`, etc. NOT CPGE-written. | `TARGET_OS_OSX` / `TARGET_OS_IPHONE` tests in `objc.h`, `MTLDevice.hpp`, `CFAvailability.h` |
| `host/Availability.h` | Xcode SDK `Availability.h` | `__OSX_AVAILABLE_STARTING`, `__OSX_DEPRECATED`, `__IOS_UNAVAILABLE`, `API_AVAILABLE`, `NS_AVAILABLE`, etc. — all defined empty (availability attributes are meaningless for a host syntax check). Also defines `__unused` (`__attribute__((unused))`), which the vendored objc headers use from Darwin's `sys/cdefs.h`. |
| `host/AvailabilityMacros.h` | Xcode SDK `AvailabilityMacros.h` | `__MAC_10_0`…`__MAC_26_0`, `__IPHONE_*` version constants (real Apple numbering) and the `__MAC_OS_X_VERSION_MIN_REQUIRED` / `MAX_ALLOWED` deployment-target macros (set to the newest value so the pre-10.5 fallback arms stay off). |
| `host/mach/mach.h` | Xcode SDK `mach/mach.h` (open-source form is xnu, whose `mach/` umbrella pulls in dozens of interdependent kernel headers — not vendored) | `kern_return_t` (`int`), `task_id_token_t` (`mach_port_t`, `unsigned int`) — used only by `MTLResource.hpp: setOwner`. Definitions match xnu's public types. |
| `host/dispatch/dispatch.h` | Xcode SDK `dispatch/dispatch.h` (open-source form is swift-corelibs-libdispatch, whose umbrella pulls in the full libdispatch set plus `os/object.h` and Blocks support — not vendored) | `dispatch_queue_t`, `dispatch_data_t` — opaque pointers, matching the real SDK's public shape. Used by `MTLEvent.hpp`, `MTL4CommandQueue.hpp`, `MTLDevice.hpp`. |
| `host/IOSurface/IOSurfaceRef.h` | Xcode SDK `IOSurface/IOSurfaceRef.h` (IOSurface is not published as a standalone open-source project) | `IOSurfaceRef` (`CFTypeRef`) — used by `MTLTexture.hpp`, `MTLDevice.hpp`. |
| `host/Block.h` | The Blocks runtime header (`Block.h`, shipped with the Blocks runtime: Xcode on Apple, compiler-rt / libblocksruntime on Linux) | Nothing directly — `CFBase.h` includes it when `__BLOCKS__` is defined (Clang `-fblocks`). Declares the real runtime API: `_Block_copy` / `_Block_release` + `Block_copy` / `Block_release` macros. |
| `host/simd/simd.h` | Xcode SDK `simd/simd.h` | `simd::float4x4` (used by `MTL4FXTemporalDenoisedScaler.hpp` — world/view/clip matrices, passed by value only). Defined as four `simd_float4` columns (64 bytes), matching the real framework's public shape; `simd_float4` is a Clang `ext_vector_type(4)`, a plain struct on other compilers. |
| `host/CoreGraphics/CGGeometry.h` | Xcode SDK `CoreGraphics/CGGeometry.h` (CoreGraphics is not open source) | `CGSize` (used by `CAMetalLayer.hpp: drawableSize`); `CGFloat` (`double` on 64-bit), plus sibling structs `CGPoint`/`CGRect`. |
| `host/CoreGraphics/CGColorSpace.h` | Xcode SDK `CoreGraphics/CGColorSpace.h` (CoreGraphics is not open source) | `CGColorSpaceRef` (`CFTypeRef`) — used by `CAMetalLayer.hpp: colorspace`. |

## Verification (2 Dec 2026, this VM)

Host syntax check of one TU including all four umbrellas with the
private-implementation defines:

```cpp
#define NS_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define MTLFX_PRIVATE_IMPLEMENTATION
#include <Foundation/Foundation.hpp>
#include <QuartzCore/QuartzCore.hpp>
#include <Metal/Metal.hpp>
#include <MetalFX/MetalFX.hpp>
```

- `g++ 13.3.0 -std=c++17 -fsyntax-only -I Metal -I Metal/vendor
  -I Metal/vendor/host`: everything parses **except**
  `Metal/Foundation/NSNotification.hpp:46,99,101`, which use
  Objective-C Blocks syntax (`void(^)(...)`, `__block`, `^(...) {...}`)
  that GCC cannot parse by design. That is a compiler limit, not a
  missing header — the file needs Clang with `-fblocks`.
- `clang++ 18.1.3 -std=c++17 -fsyntax-only -fblocks
  -Wno-elaborated-enum-base -I Metal -I Metal/vendor -I Metal/vendor/host`:
  **PASSES, exit 0, no diagnostics.** Two notes on the flags:
  `-fblocks` is needed for the Blocks syntax in `NSNotification.hpp`
  (and makes `CFBase.h` include `<Block.h>`, supplied by `host/Block.h`);
  `-Wno-elaborated-enum-base` is needed because Apple's own
  `OBJC_ENUM` macro (`objc-api.h`) uses a fixed-underlying-type enum
  forward declaration that upstream Clang 18 rejects by default —
  Apple Clang accepts it, so the flag (not an edit to the verbatim
  Apple header) is the correct host workaround. Clang was installed
  for this check with `apt-get install -y clang` (18.1.3) after the
  system apt replay released the dpkg lock.

## Limits — read before relying on this directory

1. **Syntax check only, never a build.** These headers let a host
   compiler *parse* metal-cpp. They do not provide the ObjC runtime
   (`objc_msgSend`, `sel_registerName`, class lookup), the Metal
   framework, or any Apple library — nothing here links, and no
   Metal code can run on the host.
2. **Blocks need Clang.** `NSNotification.hpp` uses ObjC Blocks
   syntax. GCC fails on it (see Verification); use Clang `-fblocks`.
   The Apple build uses Apple Clang, which has Blocks on by default.
3. **The shims are host-only by construction.** Their types match the
   real SDK's public declarations for the symbols used, but they are
   not the SDK. A type used only as an opaque pointer or a parameter
   on the host may be incomplete on the real platform — if engine
   code ever dereferences one of these types, it must do so on Apple
   only, behind the platform guards.
4. **No SDK, no signing, no running.** The macOS/iOS SDK still comes
   from Xcode (free Apple ID download); code signing, notarisation,
   running, and device install still need a Mac. A macOS VM on
   non-Apple hardware is not a route (licence + no GPU).
5. **CF-1153.18 is old/abandoned upstream.** It is the latest CF tag
   Apple publishes; it is sufficient because metal-cpp uses almost
   nothing from CF. If a future metal-cpp needs a newer CF symbol,
   that symbol comes from the Xcode SDK, not from a newer CF tag.

## What still needs a Mac (unchanged by this directory)

The final proof (first frame, 60 fps, device install), Apple-accepted
code signing and notarisation, and the macOS/iOS SDK itself.
