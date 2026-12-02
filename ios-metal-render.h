// -------------------------------------------------------------------------------------------------------------
// ios-metal-render.h — iOS Metal implementation
// -------------------------------------------------------------------------------------------------------------
// Platform-specific implementation of the shared renderer class, split out of the
// shared renderer files so that working on one platform means working in one file.
//
// What lives here:
//   * Whole platform-dispatched member functions of the renderer class (layer
//     handling, fullscreen modes, text rasterisation, 2D primitives, blits,
//     overlay hooks and other per-platform behaviour).
//   * Small platform helper member functions factored out of shared functions.
//
// How the build selects this file:
//   * This file is the platform — it contains NO platform guards. It is compiled
//     only on its platform: Metal/CMakeLists.txt lists the ios-*.cpp files in the
//     iOS renderer block (macos-*.cpp in the macOS block).
//   * Member declarations live in the shared class header (already platform-guarded
//     there where the member state is per-platform); this header documents the
//     members defined in the matching .cpp below.
//
// Rule (Daniel, 24 Nov 2026): platform code is separated from Windows code by
// condition directives, and Windows code is wrapped in PLATFORM_WINDOWS wherever it
// shares a function. These per-platform files ARE that separation — no platform
// guard is needed inside them.
//
// Text rasterisation uses the CoreText C API (CTFont / CTLine) plus a CoreGraphics
// bitmap context — no UIKit call appears here, so this file stays a .cpp (the
// only UIKit in the Metal port lives in AppleApp.mm).
//
// iOS differences from macOS (same file shape, noted where they occur):
//   * No OS cursor: HidePlatformMouseCursor() is a no-op.
//   * The window is always fullscreen: SetFullScreen() / SetWindowedScreen()
//     return true; SetFullExclusive() resizes (no exclusive acquisition).
//   * Safe area: the engine renders fullscreen and does NOT shift the GUI frame
//     in v1 (see AppleApp.h) — nothing in this file offsets for it.
// -------------------------------------------------------------------------------------------------------------
#pragma once

#if defined(__USE_METAL__)
#include "METALRenderer.h"
#include "Debug.h"
#include "ExceptionHandler.h"
#include "WinSystem.h"
#include "ThreadManager.h"
#include "Configuration.h"
#include "Models.h"
#include "Lights.h"
#include "SceneManager.h"
#include "ShaderManager.h"
#include "GUIManager.h"
#include "FXManager.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"
#include "KeyboardHandler.h"
// stb_image declarations for LoadTextureFromFilePlatform (iOS branch).
// The implementation lives in METALModels.cpp (which defines
// STB_IMAGE_IMPLEMENTATION) — defining it here too would duplicate every stb_*
// symbol at link time. Must be at file scope.
#if __has_include("stb_image.h")
    #include "stb_image.h"
#endif

// -------------------------------------------------------------------------------------------------------------
// Members defined in the matching .cpp (declared in the shared class header):
// -------------------------------------------------------------------------------------------------------------
//   CreateMetalLayerForUIView(void*) — the layer already exists (AppleApp.mm
//       creates it via +layerClass); returns AppleApp::GetMetalLayer()
//   UpdateMetalLayerDrawableSize(void*, uint32_t, uint32_t, float) — drawableSize + contentsScale
//   InitPlatformWindow(...) — hwnd carries the CAMetalLayer*; stores m_metalLayer / m_nativeView / m_contentScale
//   HidePlatformMouseCursor() — no-op (touch devices have no OS cursor)
//   SetFullScreen() / SetFullExclusive(uint32_t, uint32_t) / SetWindowedScreen() — return true / Resize
//   SetDisplayMode(...) x2 — Windowed / BorderlessFullscreen / ExclusiveFullscreen (resize; no
//       exclusive acquisition on Metal — the CAMetalLayer is always presented through the window)
//   PushClipRect(...) / PopClipRect() — m_clipStack (the core rasteriser honours it)
//   DrawRectangle(...) — core CPU overlay rasteriser (OverlayFillRect)
//   DrawCircle(...) — core CPU overlay rasteriser (OverlayDrawCircle)
//   DrawCurve(...) — quadratic Bézier sampling, filled discs at each sample (no line primitive in the rasteriser)
//   DrawFilledPolygon(...) — base-class scanline fallback (mirrors Linux)
//   DrawFilledPolygonBatch(...) — loops DrawFilledPolygon
//   DrawMyText(...) x2 / DrawMyTextCentered(...) / DrawMyTextWithFont(...) / DrawMyTextStyled(...)
//       — AcquireTextTexture (core cache) + EnqueueMetalBlitTexture (GPU quad)
//   DrawTexture(...) — EnqueueMetalBlitTexture with the tint colour
//   GetCharacterWidth(...) x3 / CalculateTextWidth(...) — MeasureTextWidthPlatform (CoreText)
//   CalculateTextHeight(...) — fontSize * 1.2 (line-height factor; CoreText line height is ~1.2x the point size)
//   Blit2DObjectToSizeWithAlpha(...) / Blit2DCenteredZoom(...) / Blit2DScrollingObjectToSize(...)
//   Blit2DAtlasTile(...) — native Metal 2D blits (Phase C pattern): enqueue to a per-frame queue, replayed inside the pass
//   Blit2DColoredPixel(int, int, float, const Vector4&) — 1x1 white fallback texture x vertex colour
//   LoadTextureFromFilePlatform(...) — stb_image decode + upload (implementation in METALModels.cpp)
//   BeginPlatformOverlayDraw() — clears the CPU overlay buffers to transparent (re-uploads once when the previous frame had content)
//   RenderBackgroundImage() — no-op (the background blit runs in the main pass)
//   RenderPlatformOverlay() — intro movie + stale-frame clear + GameTitle zoom/strobe + fxManager.Render2D() + guiManager.Render()
//   UploadPlatformOverlays() — replaceRegion upload of the dirty CPU buffers
//   CompositePlatformBackgroundOverlay(void*) — fullscreen quad of the bg overlay texture inside the main pass
//   CopyPlatformOverlayToStaging() / CopyPlatformBgOverlayToStaging() — no-op (the CPU buffers ARE the staging)
//   CreatePlatformOverlayTargets(...) — returns true (overlay resources are core-owned)
//   ResetPlatformOverlayTargets() / RestorePlatformDisplayMode() / ReleasePlatformOverlayResources() — no-op
//   RasterizeTextPlatform(...) / MeasureTextWidthPlatform(...) — CoreText C API (shared with macOS)

#endif // __USE_METAL__
