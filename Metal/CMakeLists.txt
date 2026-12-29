# Metal/CMakeLists.txt — Apple CMake file (macOS + iOS, Metal renderer only)
#
# The Apple build lives HERE. The root CMakeLists.txt is NOT guarded in
# place (design §6 / file plan §B: guarding its unconditional Windows
# source list in place is a large, error-prone diff touching the Windows
# build's most sensitive file). The Linux/CMakeLists.txt is likewise
# untouched — it FATAL_ERRORs on anything but OpenGL/Vulkan, correctly.
#
# Layout mirrors Linux/CMakeLists.txt: project(), C++17, RENDERER cache
# variable, shared SOURCES list (engine .cpps, no renderer, no Windows-only
# files), renderer-specific appends, target, compile definitions, include
# dirs, vendored-GLM check, shader step, version auto-increment.
#
# Deployment floor (decision taken on Daniel's behalf, 2 Dec 2026 — Daniel
# can overturn it at review): macOS 12 / iOS 15 first, non-MTL4 APIs only.
# MTL4 (Metal 4) implies macOS 26 / iOS 26+ and drops Intel Macs in
# practice (design §10 item 7). The floor lives here AND in
# Metal/toolchain-apple.cmake AND in the two drivers — the three must be
# kept in sync by hand (the Android minSdk-26 vs android-24 drift trap).
#
# ═══════════════════════════════════════════════════════════════════════════
# DEPENDENCY SECTION — read this first when a dependency moves.
# Every dependency this CMake file knows about, with its pinned version,
# where to get it, where in this file it is used, and exactly what to
# change when it moves.
# ───────────────────────────────────────────────────────────────────────────
# 1. CMake >= 3.20 (HARD) — cmake_minimum_required(VERSION 3.20) below.
#    Download URL   : https://cmake.org/download/
#    TO UPDATE      : bump the version in cmake_minimum_required() below
#                     and CMAKE_MIN_VERSION in Metal/check_metal_deps.sh.
# 2. Xcode 26.x / macOS + iOS SDKs (HARD — ships inside Xcode)
#    Download URL   : App Store / https://developer.apple.com/download/
#    Used in        : CMAKE_OSX_SYSROOT / CMAKE_OSX_DEPLOYMENT_TARGET
#                     (set by the drivers / toolchain; defaults below).
#    TO UPDATE      : to move the floor, change
#                     CPGE_MACOS_DEPLOYMENT_TARGET / CPGE_IOS_DEPLOYMENT_TARGET
#                     below AND in Metal/toolchain-apple.cmake AND in the
#                     two drivers (all three, by hand).
# 3. metal-cpp headers (vendored, in this Metal/ folder — read-only)
#    Pinned version : vendored metal-cpp (136 .hpp: Foundation, Metal,
#                     MetalFX, QuartzCore; see Metal/README.md)
#    Download URL   : https://developer.apple.com/metal/cpp/ (upstream)
#    Used in        : target_include_directories (${SRC_DIR}/Metal).
#    TO UPDATE      : replace the vendored headers (Daniel manages them);
#                     verify the version matches the Xcode SDK targeted.
# 4. GLM 0.9.9.8 (vendored in include/glm — HARD, fatal if missing)
#    Used in        : the vendored-GLM check below.
#    TO UPDATE      : Daniel replaces include/glm/; nothing to change here.
# 5. Metal compiler `metal` / `metallib` (HARD — ships in Xcode)
#    Used in        : the shader step below (PRE_BUILD custom command).
#    TO UPDATE      : if Apple renames the tools, change the
#                     `xcrun -sdk <sdk> metal` lines in the shader step.
# ═══════════════════════════════════════════════════════════════════════════

cmake_minimum_required(VERSION 3.20)
# OBJCXX is enabled as well as C++: the Apple platform layer is
# Objective-C++ (.mm) — AppKit/UIKit APIs are not callable from plain C++.
project(CrossPlatformGameEngine LANGUAGES C CXX OBJCXX)
enable_language(OBJCXX)
# MRC is intentional: no -fobjc-arc is passed anywhere in this file, the toolchain, or the drivers — the .mm files (AppleApp.mm, apple-movieplayer.mm, apple-tts.mm) manage retains/releases by hand; do NOT add -fobjc-arc without converting every .mm file to ARC first.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

# ── Game identity & renderer selection ───────────────────────────────────────
# Apple supports Metal only (no DirectX, no OpenGL backend in this port —
# the OpenGL fallback in main.cpp is header-only scaffolding).
set(GAME_NAME "CPGE" CACHE STRING "Base game name used in the output executable")
set(RENDERER "METAL" CACHE STRING "Active renderer (METAL)")

# ── Platform detection ────────────────────────────────────────────────────────
# CPGE_APPLE_PLATFORM is set by the drivers ("macOS" or "iOS"); fall back
# to CMAKE_SYSTEM_NAME when configuring by hand.
if(NOT DEFINED CPGE_APPLE_PLATFORM)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(CPGE_APPLE_PLATFORM "iOS")
    else()
        set(CPGE_APPLE_PLATFORM "macOS")
    endif()
endif()
if(CPGE_APPLE_PLATFORM STREQUAL "iOS")
    set(PLATFORM_LABEL "iOS")
else()
    set(PLATFORM_LABEL "macOS")
endif()

# ── Deployment floor (see the header comment — keep in sync by hand) ────────
# Defaults only: the drivers pass these explicitly, so a driver invocation
# always wins over this file. Kept here so a hand configure still lands on
# the chosen floor instead of inheriting whatever Xcode defaults to.
set(CPGE_MACOS_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version (non-MTL4 floor)")
set(CPGE_IOS_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum iOS version (non-MTL4 floor)")
if(PLATFORM_LABEL STREQUAL "iOS")
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "${CPGE_IOS_DEPLOYMENT_TARGET}")
    endif()
else()
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "${CPGE_MACOS_DEPLOYMENT_TARGET}")
    endif()
endif()

# ── Renderer mapping ──────────────────────────────────────────────────────────
if(RENDERER STREQUAL "METAL")
    set(RENDERER_PREFIX "Metal")
    set(RENDERER_DEFINE "__USE_METAL__")
else()
    message(FATAL_ERROR
        "Unknown RENDERER '${RENDERER}'.\n"
        "Valid values for Apple: METAL\n"
        "OpenGL/Vulkan on Apple are not built from this file — use Linux/CMakeLists.txt for Linux/Android, or the root CMakeLists.txt for Windows.")
endif()

# Source root is the parent directory (Metal/ is a sub-folder of the project root)
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(EXE_OUTPUT_NAME "${RENDERER_PREFIX}${GAME_NAME}")

message(STATUS "Platform   : ${PLATFORM_LABEL}")
message(STATUS "Game name  : ${GAME_NAME}")
message(STATUS "Renderer   : ${RENDERER}  (define: ${RENDERER_DEFINE})")
message(STATUS "Deploy tgt : ${CMAKE_OSX_DEPLOYMENT_TARGET}")
message(STATUS "Sysroot    : ${CMAKE_OSX_SYSROOT}")
message(STATUS "Output     : ${EXE_OUTPUT_NAME}")

# ── Sources ───────────────────────────────────────────────────────────────────
# Windows-only files are excluded:
#   DX11Renderer, DX12Renderer, DXCamera, DXRenderFrame,
#   WinMediaPlayer, WinSystem
# CrossPlatformGameEngine.rc (Windows resource file) is also excluded.
# Steam: no implementation in tree (see Docs/About-CPGE.md §38).
# Renderer-specific sources are added per RENDERER below so the Metal build
# never compiles another backend.
# NOTE: the Apple engine files (AppleApp.mm, WinSystemMacOS/IOS.cpp,
# METALRenderer.*, macos/ios-metal-render.*, apple-movieplayer.mm,
# apple-tts.mm) do not exist in the tree yet — they are created by the
# engine workers (file plan §A). This file lists them exactly as the plan
# names them; a configure before they land fails with the missing files
# named, which is the honest signal, not a silent skip.
set(SOURCES
    ${SRC_DIR}/BlenderImports.cpp
    ${SRC_DIR}/Configuration.cpp
    ${SRC_DIR}/ConsoleWindow.cpp
    ${SRC_DIR}/Debug.cpp
    ${SRC_DIR}/ExceptionHandler.cpp
    ${SRC_DIR}/FBXImport.cpp
    ${SRC_DIR}/FileIO.cpp
    ${SRC_DIR}/GamePlayer.cpp
    ${SRC_DIR}/GamingAI.cpp
    ${SRC_DIR}/FBXAnimator.cpp
    ${SRC_DIR}/GLTFAnimator.cpp
    ${SRC_DIR}/ModelAnimator.cpp
    ${SRC_DIR}/GUIConfigWindow.cpp
    ${SRC_DIR}/GUIFileDialog.cpp
    ${SRC_DIR}/GUIManager.cpp
    ${SRC_DIR}/GUITemplates.cpp
    ${SRC_DIR}/GUIWindows.cpp
    ${SRC_DIR}/Joystick.cpp
    ${SRC_DIR}/KBHandlersCode.cpp
    ${SRC_DIR}/KeyboardHandler.cpp
    ${SRC_DIR}/Lights.cpp
    ${SRC_DIR}/main.cpp
    ${SRC_DIR}/MathPrecalculation.cpp
    ${SRC_DIR}/Models.cpp
    ${SRC_DIR}/MoviePlayer.cpp
    ${SRC_DIR}/MyRandomizer.cpp
    ${SRC_DIR}/NetworkManager.cpp
    ${SRC_DIR}/FXManager.cpp
    ${SRC_DIR}/LoadingScreen.cpp
    ${SRC_DIR}/IOLoaderThread.cpp
    ${SRC_DIR}/Physics.cpp
    ${SRC_DIR}/PUNPack.cpp
    ${SRC_DIR}/CriticalAlert.cpp
    ${SRC_DIR}/AntiDebug.cpp
    ${SRC_DIR}/RendererFactory.cpp
    ${SRC_DIR}/SceneManager.cpp
    ${SRC_DIR}/ScriptManager.cpp
    ${SRC_DIR}/ScreenRecorder.cpp
    ${SRC_DIR}/SingleInstance.cpp    # one running CPGE game per machine (Apple arm: always succeeds - LaunchServices keeps one copy)
    ${SRC_DIR}/MidiInput.cpp
    ${SRC_DIR}/MicInput.cpp
    ${SRC_DIR}/SongDecoder.cpp
    ${SRC_DIR}/OSMImporter.cpp
    ${SRC_DIR}/GPSTracking.cpp
    ${SRC_DIR}/Collisions.cpp
    ${SRC_DIR}/ShaderLoaders.cpp
    ${SRC_DIR}/ShaderManager.cpp
    ${SRC_DIR}/SoundManager.cpp
    ${SRC_DIR}/MiniaudioStream.cpp   # miniaudio implementation (single TU) + the tracker players' streaming helper
    ${SRC_DIR}/ThreadManager.cpp
    ${SRC_DIR}/TTSManager.cpp
    ${SRC_DIR}/XMMODPlayer.cpp
    # Tracker players (MODPlayer is instantiated by main.cpp / IOLoaderThread.cpp;
    # the others are unreferenced under the current __USE_MODPLAYER__ config but
    # are part of the engine and must stay linkable if the config changes).
    ${SRC_DIR}/MODPlayer.cpp
    ${SRC_DIR}/ITPlayer.cpp
    ${SRC_DIR}/MPTMPlayer.cpp
    ${SRC_DIR}/S3MPlayer.cpp
    # Vector system (Phase2 headline feature; Vectors.cpp holds the non-inline
    # MyVector/MyQuaternion methods, the rest have no callers yet but are engine code).
    ${SRC_DIR}/Vectors.cpp
    ${SRC_DIR}/VectorShapes.cpp
    ${SRC_DIR}/VectorRadar.cpp
    ${SRC_DIR}/VectorRender.cpp
    ${SRC_DIR}/VectorScript.cpp
    ${SRC_DIR}/VectorGallery.cpp
    ${SRC_DIR}/translate.cpp
    ${SRC_DIR}/XMLParser.cpp
)

# Metal renderer — shared core (no platform guards inside; the file is the
# platform, selected by this build file list only).
list(APPEND SOURCES
    ${SRC_DIR}/METALRenderer.cpp
    ${SRC_DIR}/METAL_RenderFrame.cpp
    ${SRC_DIR}/METALModels.cpp
)

# Apple platform layer (Objective-C++ — AppKit/UIKit APIs are not callable
# from plain C++). Per-platform files, selected by CMAKE_SYSTEM_NAME / SDK:
# only the file for the target platform is compiled.
if(PLATFORM_LABEL STREQUAL "iOS")
    list(APPEND SOURCES
        ${SRC_DIR}/AppleApp.mm
        ${SRC_DIR}/CriticalAlertApple.mm
        ${SRC_DIR}/WinSystemIOS.cpp
        ${SRC_DIR}/ios-metal-render.cpp
    )
else()
    list(APPEND SOURCES
        ${SRC_DIR}/AppleApp.mm
        ${SRC_DIR}/CriticalAlertApple.mm
        ${SRC_DIR}/WinSystemMacOS.cpp
        ${SRC_DIR}/macos-metal-render.cpp
    )
endif()

# Apple-only backends (new files, file plan §A.1).
list(APPEND SOURCES
    ${SRC_DIR}/apple-joystick.mm
    ${SRC_DIR}/apple-movieplayer.mm
    ${SRC_DIR}/apple-tts.mm
)

# ── Bundle identity ─────────────────────────────────────────────────────────
# Defaults only: the drivers pass CPGE_BUNDLE_ID explicitly (-DCPGE_BUNDLE_ID).
# Defined here (before the target) so MACOSX_BUNDLE_GUI_IDENTIFIER below
# never reads an undefined variable on either platform.
if(NOT DEFINED CPGE_BUNDLE_ID)
    set(CPGE_BUNDLE_ID "com.ultimanium.cpge")
endif()
if(NOT DEFINED CPGE_BUNDLE_VERSION)
    set(CPGE_BUNDLE_VERSION "0.1")
endif()

# ── Target ────────────────────────────────────────────────────────────────────
# macOS and iOS both produce a bundled .app (MACOSX_BUNDLE). iOS signing
# identity / DEVELOPMENT_TEAM come from the driver (XCODE_ATTRIBUTE_*
# properties below); simulator builds are unsigned.
add_executable(CrossPlatformGameEngine MACOSX_BUNDLE ${SOURCES})

set_target_properties(CrossPlatformGameEngine PROPERTIES
    OUTPUT_NAME "${EXE_OUTPUT_NAME}"
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "${EXE_OUTPUT_NAME}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "${CPGE_BUNDLE_ID}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${CPGE_BUNDLE_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${CPGE_BUNDLE_VERSION}"
    # iOS: landscape-locked, fullscreen (design §3.3 — the engine has no
    # portrait layout, mirroring Android's landscape lock; UIRequiresFullScreen
    # forbids iPad split view / Slide Over, which conflicts with the engine's
    # "window resizing is forbidden" rule). These are recorded here as
    # XCODE_ATTRIBUTE_* so they land in the generated Info.plist; if a
    # hand-written Info.plist is ever added, it must carry the same keys.
    XCODE_ATTRIBUTE_UIRequiresFullScreen YES
    XCODE_ATTRIBUTE_UISupportedInterfaceOrientations "UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight"
    # Required by macOS before any app may record (MicInput).
    XCODE_ATTRIBUTE_INFOPLIST_KEY_NSMicrophoneUsageDescription "CPGE uses the microphone for live audio input."
)
if(PLATFORM_LABEL STREQUAL "iOS")
    if(DEFINED DEVELOPMENT_TEAM)
        set_target_properties(CrossPlatformGameEngine PROPERTIES
            XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${DEVELOPMENT_TEAM}"
            XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
        )
        if(DEFINED CODE_SIGN_IDENTITY)
            set_target_properties(CrossPlatformGameEngine PROPERTIES
                XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "${CODE_SIGN_IDENTITY}"
            )
        endif()
    else()
        # Unsigned local build (simulator, or device with free provisioning
        # if the user sets it up in Xcode). Never fail a simulator build
        # for want of a signing identity.
        set_target_properties(CrossPlatformGameEngine PROPERTIES
            XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        )
    endif()
endif()

# ── Compile definitions ───────────────────────────────────────────────────────
# The renderer define is injected here because Includes.h has the Apple
# renderer defines commented out; passing via -D avoids needing to patch
# Includes.h. Never uncomment the //#define __USE_METAL__ lines in
# Includes.h:340/346.
target_compile_definitions(CrossPlatformGameEngine PRIVATE
    ${RENDERER_DEFINE}
    $<$<CONFIG:Debug>:_DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
)

# ── Apple Clang compile options ───────────────────────────────────────────────
target_compile_options(CrossPlatformGameEngine PRIVATE
    -Wall
    -Wno-unknown-pragmas  # many files carry MSVC #pragma warning / comment(lib, ...) — noise, not errors
    -Wno-narrowing
    -Wno-unused-variable
    -Wno-unused-function
    -fno-strict-aliasing
    $<$<CONFIG:Debug>:-g -O0>
    $<$<CONFIG:Release>:-O2>
)

# ── Include directories ───────────────────────────────────────────────────────
target_include_directories(CrossPlatformGameEngine PRIVATE
    ${SRC_DIR}
    ${SRC_DIR}/include
    ${SRC_DIR}/nlohmann
    # Vendored metal-cpp headers, so #include <Metal/Metal.hpp> resolves.
    ${SRC_DIR}/Metal
)

# ── Library dependencies ──────────────────────────────────────────────────────

# Threading (pthreads on Apple)
find_package(Threads REQUIRED)
target_link_libraries(CrossPlatformGameEngine PRIVATE Threads::Threads)

# GLM (header-only math; required — the cameras and FXManager.h include
# <glm/glm.hpp> unconditionally, so a missing glm is a hard compile error,
# not a warning). GLM is vendored in include/glm (version 0.9.9.8, managed
# by Daniel — see ReleaseInfo.md, 24 Nov 2026); ${SRC_DIR}/include is
# already on the include path for every build, so no find_package or link
# step is needed. The check below fails fast with a clear message if the
# vendored copy is ever removed.
if(NOT EXISTS "${SRC_DIR}/include/glm/glm.hpp")
    message(FATAL_ERROR
        "Vendored GLM headers not found (expected include/glm/glm.hpp).\n"
        "  GLM is vendored in the repo — restore include/glm from version\n"
        "  control, or point the build at a GLM copy with GLM_ROOT.")
endif()

# ── Apple frameworks ──────────────────────────────────────────────────────────
# Framework linking has no analogue in either existing CMake file; it is
# new. Metal + Foundation + QuartzCore (CAMetalLayer) are the core;
# MetalFX, CoreText (text rasterisation), GameController (input),
# AVFoundation (movie playback + TTS) are the per-subsystem frameworks.
target_link_libraries(CrossPlatformGameEngine PRIVATE
    "-framework Metal"
    "-framework Foundation"
    "-framework QuartzCore"
    "-framework MetalFX"
    "-framework CoreText"
    "-framework GameController"
    "-framework AVFoundation"
)
if(PLATFORM_LABEL STREQUAL "iOS")
    target_link_libraries(CrossPlatformGameEngine PRIVATE
        "-framework UIKit"
    )
else()
    target_link_libraries(CrossPlatformGameEngine PRIVATE
        "-framework AppKit"
        "-framework CoreMIDI"          # MidiInput
        "-framework CoreFoundation"
    )
endif()

# ── Metal shaders ─────────────────────────────────────────────────────────────
# .metal files are translated from the GLSL pair (file plan §C):
#   Assets/Shaders/ModelVertex.metal, ModelPixel.metal, Model2DQuad.metal
# Pre-compile to .metallib at build time (design §4.4 option 2):
#   xcrun -sdk <sdk> metal -c <shader>.metal -o <shader>.air, then metallib
# (or xcrun metal -> .metallib in one step), with the .metallib bundled
# into the .app (Resources/). Absence of the Metal compiler is FATAL, not
# a warning (unlike GLSL/SPIR-V, there is no runtime Metal compiler in
# the engine) — but only when .metal files actually exist: the shader
# translations are created by the engine workers, and a configure before
# they land must not fail on shaders that do not exist yet. Until they
# exist the engine falls back to runtime MSL compile (design §4.4
# option 1, newLibraryWithSource:).
find_program(METAL_COMPILER metal
    HINTS
        "${CMAKE_OSX_SYSROOT}/usr/bin"
    DOC "Apple Metal shader compiler (xcrun metal)"
)
# xcrun is the reliable way to find it (the SDK path above is a fallback).
if(NOT METAL_COMPILER)
    find_program(XCRUN_EXE xcrun)
    if(XCRUN_EXE)
        set(METAL_COMPILER "${XCRUN_EXE}")
    endif()
endif()
file(GLOB METAL_SHADERS "${SRC_DIR}/Assets/Shaders/*.metal")
if(METAL_SHADERS)
    if(NOT METAL_COMPILER)
        message(FATAL_ERROR
            "Metal compiler not found, but .metal shaders exist (${METAL_SHADERS}).\n"
            "  The Metal compiler ships inside Xcode (xcrun metal). Open Xcode once\n"
            "  so it finishes installing its components, then re-run the build.\n"
            "  (TO UPDATE: if Apple renames the tool, change the find_program(metal)\n"
            "   lines in Metal/CMakeLists.txt.)")
    endif()
    foreach(_metal_src IN LISTS METAL_SHADERS)
        get_filename_component(_metal_name "${_metal_src}" NAME_WE)
        if(XCRUN_EXE)
            add_custom_command(TARGET CrossPlatformGameEngine PRE_BUILD
                COMMAND "${XCRUN_EXE}" -sdk "${CMAKE_OSX_SYSROOT}" metal
                    -c "${_metal_src}"
                    -o "${CMAKE_CURRENT_BINARY_DIR}/${_metal_name}.air"
                COMMAND "${XCRUN_EXE}" -sdk "${CMAKE_OSX_SYSROOT}" metallib
                    "${CMAKE_CURRENT_BINARY_DIR}/${_metal_name}.air"
                    -o "$<TARGET_FILE_DIR:CrossPlatformGameEngine>/${_metal_name}.metallib"
                COMMENT "metal: ${_metal_name}.metal -> ${_metal_name}.metallib"
                VERBATIM
            )
        else()
            add_custom_command(TARGET CrossPlatformGameEngine PRE_BUILD
                COMMAND "${METAL_COMPILER}"
                    -c "${_metal_src}"
                    -o "${CMAKE_CURRENT_BINARY_DIR}/${_metal_name}.air"
                COMMAND "${METAL_COMPILER}" metallib
                    "${CMAKE_CURRENT_BINARY_DIR}/${_metal_name}.air"
                    -o "$<TARGET_FILE_DIR:CrossPlatformGameEngine>/${_metal_name}.metallib"
                COMMENT "metal: ${_metal_name}.metal -> ${_metal_name}.metallib"
                VERBATIM
            )
        endif()
    endforeach()
    message(STATUS "[Shaders] Metal: ${METAL_SHADERS}")
else()
    message(STATUS "[Shaders] Metal: no .metal files in Assets/Shaders yet — runtime MSL compile (newLibraryWithSource:) is the fallback; the .metallib step runs once the translations land")
endif()

# ── Assets into the .app bundle ───────────────────────────────────────────────
# Mirrors the Android Assets/ sync (rsync -a --delete --exclude AIHistory):
# the whole Assets/ tree is staged into the bundle so the engine finds it
# through the NSBundle path (FileIO ReadAppleBundleAsset). macOS bundles
# carry resources under Contents/Resources; iOS bundles carry them at the
# .app root (TARGET_FILE_DIR).
if(PLATFORM_LABEL STREQUAL "iOS")
    set(_ASSET_DEST "$<TARGET_FILE_DIR:CrossPlatformGameEngine>")
else()
    set(_ASSET_DEST "$<TARGET_FILE_DIR:CrossPlatformGameEngine>/../Resources")
endif()
add_custom_command(TARGET CrossPlatformGameEngine POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${SRC_DIR}/Assets"
        "${_ASSET_DEST}/Assets"
    COMMENT "Staging Assets/ into the .app bundle"
    VERBATIM
)

# ── Version auto-increment (shared cmake script with Windows build) ───────────
set(VERSION_FILE "${SRC_DIR}/Version.id")
add_custom_command(TARGET CrossPlatformGameEngine PRE_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DVERSION_FILE=${VERSION_FILE}
        -P "${SRC_DIR}/cmake/IncrementVersion.cmake"
    COMMENT "Incrementing build version"
)
