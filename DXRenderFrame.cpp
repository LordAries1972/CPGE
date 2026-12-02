/* -------------------------------------------------------------- */
// Main Tasking Thread for our renderer
//
// This function is the main (optional thread) function that will
// be used to render the scene. It will be responsible for rendering
// the scene, updating the scene, and handling any other rendering
// tasks.
//
// Pipeline order:
// 1) Initialize render, safety guards, acquire exclusive lock
// 2) Clear render targets, calculate delta time
// 3) RenderBackgroundImage() - D2D background before any 3D (scene-guarded)
// 4) OMSetRenderTargets + 3D Models, Animations, Lighting (RenderGamePlay)
// 5) FX rendering (D3D post-process and D2D effects via fxManager)
// 6) Text and Window rendering (D2D: GUI, FPS, cursor, REC indicator)
// 7) Present frame

/* ----------------------------------------------------------------
   DO NOT INCLUDE THIS FILE!!! THE PROJECT ITSELF SCOPES THIS FILE!
/* ---------------------------------------------------------------- */
#include "Includes.h"
#include "KeyboardHandler.h"
#include "FramePacer.h"
#include "VectorAA.h"

#if defined(__USE_DIRECTX_11__)
#include "DX11Renderer.h"
#include "BuildInfo.h"
#include "Debug.h"
#include "ExceptionHandler.h"
#include "WinSystem.h"
#include "Configuration.h"
#include "FXManager.h"
#include "GUIManager.h"
#include "ConsoleWindow.h"
#include "Models.h"
#include "Lights.h"
#include "SceneManager.h"
#include "ShaderManager.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"
#include "RecordingGate.h"

extern HWND hwnd;
extern HINSTANCE hInst;
extern GUIManager guiManager;
extern ConsoleWindow consoleWindow;
extern Debug debug;
extern ExceptionHandler exceptionHandler;
extern SystemUtils sysUtils;
extern SceneManager scene;
extern ThreadManager threadManager;
extern ShaderManager shadeManager;
extern FXManager fxManager;
extern Vector2 myMouseCoords;
extern Model models[MAX_MODELS];
extern LightsManager lightsManager;
extern MoviePlayer moviePlayer;
extern WindowMetrics winMetrics;
extern ScreenRecorder screenRecorder;
extern bool bResizing;
extern std::atomic<bool> bResizeInProgress;                    // Prevents multiple resize operations
extern std::atomic<bool> bFullScreenTransition;                // Prevents handling during fullscreen transitions

#ifdef __USE_SCRIPT_MANAGER__
#include "ScriptManager.h"
extern ScriptManager scriptManager;
#endif

#pragma warning(push)
#pragma warning(disable: 4101)

void DX11Renderer::RenderFrame()
{
    moviePlayer.ProcessMovieRequest();
    // ENHANCED SAFE-GUARDS - Check all critical conditions before proceeding
    if (bHasCleanedUp || !m_d3dDevice || !m_d3dContext || !m_cameraConstantBuffer) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Early exit - missing critical resources");
        #endif
        return;
    }
    
    // Check for shutdown, minimized, resizing, or already rendering states
    if (threadManager.threadVars.bIsShuttingDown.load() || bIsMinimized.load() || 
        threadManager.threadVars.bIsResizing.load() || !bIsInitialized.load()) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Early exit - system state prevents rendering");
        #endif
        return;
    }


    // CRITICAL: Prevent multiple render operations and ensure exclusive DirectX access
    ThreadLockHelper exclusiveRenderLock(threadManager, "exclusive_render_operation", 50);
    if (!exclusiveRenderLock.IsLocked()) {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Could not acquire exclusive render lock - skipping frame");
        #endif
        return;
    }

    // Double-check rendering state after acquiring lock
    if (threadManager.threadVars.bIsRendering.load()) {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERFRAME] Another render operation already active - aborting");
        return;
    }

    try
    {
        exceptionHandler.RecordFunctionCall("RenderFrame");             // Record function call for crash analysis
        
        // Set rendering state atomically to indicate we are now rendering
        threadManager.threadVars.bIsRendering.store(true);

        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Beginning render operation");
        #endif

        // Initialize local variables for rendering
        HRESULT hr = S_OK;                                              // DirectX operation result
        HWND hWnd = hwnd;                                               // Window handle for client area calculations

        // MODEL SAFETY CHECK!
        #if defined(_DEBUG)
            FLOAT clearColor[4] = { 0.01f, 0.01f, 0.01f, 1.0f };        // Use Very Dark Grey clear color with full alpha to ensure all models are rendering properly.
        #else 
            FLOAT clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };           // Black clear color with full alpha
        #endif

        D3D11_VIEWPORT viewport = {};                                   // Current viewport configuration
        RECT rc;                                                        // Client rectangle for viewport calculation

        #ifdef RENDERER_IS_THREAD
            // Thread-based rendering loop - check thread status continuously
            ThreadStatus status = threadManager.GetThreadStatus(THREAD_RENDERER);
            while (((status == ThreadStatus::Running) || (status == ThreadStatus::Paused)) && 
                   (!threadManager.threadVars.bIsShuttingDown.load()))
            {
                // Update thread status for current iteration
                status = threadManager.GetThreadStatus(THREAD_RENDERER);
            
                // Handle paused state - yield CPU and continue loop
                if (status == ThreadStatus::Paused)
                {
                    threadManager.threadVars.bIsRendering.store(false);     // Clear rendering flag during pause
                    std::this_thread::sleep_for(std::chrono::milliseconds(1)); // Brief yield to prevent CPU spinning
                    continue;                                               // Skip to next iteration
                }

                // Verify we can still render after status check
                if (threadManager.threadVars.bIsResizing.load() || bIsMinimized.load()) {
                    threadManager.threadVars.bIsRendering.store(false);     // Clear rendering flag
                    std::this_thread::sleep_for(std::chrono::milliseconds(10)); // Longer yield during resize/minimize
                    continue;                                               // Skip to next iteration
                }

                // Confirm rendering state is active
                threadManager.threadVars.bIsRendering.store(true);
        #endif

            // One shared pacing policy on every backend, independent of quality and VSync.
            // This waits only for unused time since the preceding frame, never another
            // full interval after rendering. Native present/fence waits remain authoritative.
            static FramePacer framePacer;
            framePacer.Wait(config.myConfig.vectorTargetFps);

            // CRITICAL: Check device state and handle device removal
            if (m_d3dDevice)
            {
                HRESULT deviceStatus = m_d3dDevice->GetDeviceRemovedReason(); // Check for device removal

                // Only attempt device reset if conditions are met
                if (FAILED(deviceStatus) && (!threadManager.threadVars.bIsResizing.load()))
                {
                    // Verify window is not minimized before attempting device reset
                    if (!sysUtils.IsWindowMinimized()) 
                    {
                        debug.logDiagMessage(LogLevel::LOG_WARNING, L"[RENDERFRAME] Device removed detected (0x%08X). Attempting reset.", deviceStatus);
                        
                        threadManager.threadVars.bIsResizing.store(true); // Set resize flag for reset operation
                        
                        try {
                            // Attempt device reset through resize
                            Resize(iOrigWidth, iOrigHeight);             
                            // Reload resources after reset
                            ResumeLoader();                              
                        }
                        catch (const std::exception& e) {
                            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Device reset failed: %hs", e.what());
                        }
                        
                        // Clear resize flag
                        threadManager.threadVars.bIsResizing.store(false);  
                        // Clear rendering flag
                        threadManager.threadVars.bIsRendering.store(false); 
                        // Exit after device reset attempt
                        return;                                             
                    }
                    else
                    {
                        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Device removed but window minimized. Skipping reset.");
                        #endif
                        threadManager.threadVars.bIsRendering.store(false); // Clear rendering flag
                        return;                                         // Exit without reset
                    }
                }
            }

            // STEP 1: Calculate viewport dimensions from the renderer's actual back-buffer size.
            // iOrigWidth/iOrigHeight are set by Resize() and always match the swap-chain back buffer,
            // whether we are in windowed or fullscreen exclusive mode.
            // Previously, fullscreen used winMetrics.monitorFullArea (from GetMonitorInfo.rcMonitor).
            // That value reflects the OS monitor coordinate space and can be stale after a mode switch
            // (e.g. reporting the native monitor resolution while the swap chain is at a non-native
            // configured resolution), causing the 3D viewport to disagree with the D2D / 2D draw space
            // (which always uses iOrigWidth x iOrigHeight).  Using iOrigWidth/iOrigHeight here keeps
            // the 3D and 2D coordinate spaces in sync for all display modes.
            float width  = static_cast<float>(iOrigWidth);             // Back-buffer width (always authoritative)
            float height = static_cast<float>(iOrigHeight);            // Back-buffer height (always authoritative)
            viewport.Width = width;                                     // Set viewport width
            viewport.Height = height;                                   // Set viewport height
            viewport.MinDepth = 0.0f;                                   // Set minimum depth value
            viewport.MaxDepth = 1.0f;                                   // Set maximum depth value
            viewport.TopLeftX = 0;                                      // Set viewport X origin
            viewport.TopLeftY = 0;                                      // Set viewport Y origin
            m_d3dContext->RSSetViewports(1, &viewport);                 // Apply viewport to rendering context

            // STEP 3: Configure rasterizer state based on wireframe mode
            static Microsoft::WRL::ComPtr<ID3D11RasterizerState> wireframeRS; // Static wireframe state

            #if defined(_DEBUG_RENDER_WIREFRAME_)
                // Debug wireframe rendering mode
                if (bWireframeMode && m_wireframeState)
                {
                    m_d3dContext->RSSetState(m_wireframeState.Get());       // Apply wireframe rasterizer state
                }
                else if (m_rasterizerState)
                {
                    m_d3dContext->RSSetState(m_rasterizerState.Get());      // Apply standard rasterizer state
                }
            #else
                // Production rendering mode - always use standard rasterizer
                if (m_rasterizerState) {
                    m_d3dContext->RSSetState(m_rasterizerState.Get());      // Apply standard rasterizer state
                }
            #endif

            // STEP 4: Clear render targets with thread-safe access
            try
            {
                // Acquire D2D lock to prevent conflicts with 2D rendering operations
                ThreadLockHelper d2dClearLock(threadManager, D2DLockName, 100);
                if (d2dClearLock.IsLocked())
                {
                    // Clear render target with black color
                    m_d3dContext->ClearRenderTargetView(m_renderTargetView.Get(), clearColor);
                    // Clear depth stencil with maximum depth and zero stencil
                    m_d3dContext->ClearDepthStencilView(m_depthStencilView.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
                    
                    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Render targets cleared successfully");
                    #endif
                }
                else
                {
                    debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERFRAME] Could not acquire D2D lock for clearing - skipping clear");
                }
            }
            catch (const std::exception& e)
            {
                debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Clear operation failed: %hs", e.what());
                threadManager.threadVars.bIsRendering.store(false);     // Clear rendering flag on error
                #ifdef RENDERER_IS_THREAD
                    continue;                                           // Continue thread loop on error
                #else
                    return;                                             // Exit on error in non-threaded mode
                #endif
            }

            // Update camera animation and timing
            myCamera.UpdateJumpAnimation();

            // Get current high-resolution time
            auto now = std::chrono::steady_clock::now();                                   
            // Calculate raw delta time in seconds
            float rawDeltaTime = std::chrono::duration<float>(now - lastFrameTime).count(); 
            
            // Use the selected pacing target for animation smoothing too.
            float smoothedDeltaTime = deltaTimeSmoothing.ProcessDelta(rawDeltaTime, static_cast<float>((std::clamp)(config.myConfig.vectorTargetFps, 20, 240))); 
            // Use smoothed delta time for animations
            float deltaTime = smoothedDeltaTime;

            // SAFETY: Clamp delta time to prevent massive jumps during debugging or frame drops
            deltaTime = std::clamp(deltaTime, 0.001f, 0.1f);                              // Min 0.001s (1000 FPS), Max 0.1s (10 FPS)

            // 60 fps recording gate (METAL_DESIGN.md §8): publish this frame's
            // smoothed delta to the lock-free gate state once per frame.  The
            // gate maintains the start/stop sustain timers from it; the
            // CaptureFrame site below consumes a latched stop request.
            RecordingGate::Update(deltaTime, config.myConfig.vectorTargetFps,
                                  screenRecorder.IsRecording() || gameplayRecorder.IsRecording());

            #ifdef __USE_SCRIPT_MANAGER__
                scriptManager.Update(deltaTime);
            #endif

            // Update frame time for next frame
            lastFrameTime = now;

            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                // Debug output for delta time analysis every 60 frames
                static int frameCounter = 0;
                frameCounter++;
                if (frameCounter >= 60)
                {
                    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Delta time - Raw: %.6f, Smoothed: %.6f", rawDeltaTime, deltaTime);
                    frameCounter = 0;
                }
            #endif

            #if defined(_DEBUG)
                const bool bCollectTiming = (scene.stSceneType == SceneType::SCENE_GAMETITLE) && IsTimingCaptureActive();
                const auto timingFrameStart = std::chrono::steady_clock::now();
                auto timingPhaseStart = timingFrameStart;
                Renderer::RenderTimingSample timingSample = {};
                timingSample.d2dAvailable = (m_d2dRenderTarget != nullptr);
                timingSample.screenRecorderActive = screenRecorder.IsRecording();
                auto timingMs = [](const std::chrono::steady_clock::time_point& start,
                                   const std::chrono::steady_clock::time_point& end) -> double {
                    return std::chrono::duration<double, std::milli>(end - start).count();
                };
            #endif

            // STEP 2: Render D2D background images before any 3D content.
            // D2D EndDraw (inside) releases the back-buffer binding; OMSetRenderTargets
            // below re-establishes it for D3D so no explicit rebind is needed here.
            RenderBackgroundImage();

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterBackground = std::chrono::steady_clock::now();
                    timingSample.backgroundPrePassMs = timingMs(timingPhaseStart, timingAfterBackground);
                    timingSample.backgroundPrePass = true;
                    timingPhaseStart = timingAfterBackground;
                }
            #endif

            // STEP 3: Re-bind render targets for 3D rendering (also restores after D2D EndDraw)
            // With MSAA on, scenes that draw 3D render into the multisampled target (the D2D background drawn
            // above is blitted into it first) and are resolved into the back buffer before the D2D overlay.
            // Scenes without 3D content keep drawing straight to the single-sample back buffer.
            const bool msaaPass = UsingMsaa() &&
                (scene.stSceneType == SceneType::SCENE_GAMETITLE || scene.stSceneType == SceneType::SCENE_GAMEPLAY);
            if (msaaPass)
            {
                BeginMsaaScenePass();
            }
            else if (UsingMsaa())
            {
                // The depth buffer is multisampled, so it cannot be bound with the single-sample back buffer
                m_d3dContext->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), nullptr);
            }
            else
            {
                m_d3dContext->OMSetRenderTargets(1, m_renderTargetView.GetAddressOf(), m_depthStencilView.Get());
            }

            // Scene-specific 3D rendering
            switch (scene.stSceneType)
            {
                // Only in during development/testing - not part of main game flow
                // We can use this for testing new features, effects, or experimental content 
                // without affecting the main scenes
                #if defined(_DEBUG)
                    case SceneType::SCENE_EXPERIMENT:
                    {
                        // Experiment screen - minimal 3D rendering, primarily 2D
                        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering experiment scene");
                        #endif

                        break;
                    }
                #endif


                case SceneType::SCENE_INTRO:
                {
                    // Splash screen - minimal 3D rendering, primarily 2D
                    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering splash scene");
                    #endif

                    break;
                }

                case SceneType::SCENE_GAMETITLE:
                {
                    // Update all model animations
                    if (threadManager.threadVars.bLoaderTaskFinished.load())
                    {
                        int iModelID = scene.FindParentModelID(SplashShipName);
                        if (scene.modelAnimator.IsAnimationPlaying(iModelID))
                            scene.modelAnimator.UpdateAnimations(deltaTime);
                    }

                    RenderGamePlay(deltaTime);

                    break;
                }

                case SceneType::SCENE_GAMEPLAY:
                {
                    // Update all model animations
                    int iModelID = scene.FindParentModelID(ShipName1);
                    if (scene.modelAnimator.IsAnimationPlaying(iModelID))
                        scene.modelAnimator.UpdateAnimations(deltaTime);

                    RenderGamePlay(deltaTime);
                    break;
                }
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfter3D = std::chrono::steady_clock::now();
                    timingSample.commandRecordMs = timingMs(timingPhaseStart, timingAfter3D);
                    timingPhaseStart = timingAfter3D;
                }
            #endif

            // End of the 3D pass: resolve the MSAA target into the back buffer (D2D overlay + fade draw on it)
            if (msaaPass)
                ResolveMsaaScenePass();

            // Pre-update the video frame BEFORE D2D BeginDraw.
            // context->Map() and CopyResource() between BeginDraw/EndDraw trigger
            // SEH exception 0x87D from the D3D11 debug layer (D3D11_3SDKLayers.dll).
            if (moviePlayer.IsPlaying() &&
                (gameplayPlaybackActive || scene.stSceneType == SceneType::SCENE_INTRO ||
                 scene.stSceneType == SceneType::SCENE_INTRO_MOVIE))
            {
                moviePlayer.UpdateFrame();
            }

            // 2D Rendering with enhanced thread safety
            if (m_d2dRenderTarget)
            {
                // Acquire D2D rendering lock to prevent conflicts
                ThreadLockHelper d2dRenderLock(threadManager, D2DLockName, 100);
                if (d2dRenderLock.IsLocked())
                {
                    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Beginning 2D rendering operations");
                    #endif

                    // Begin Direct2D drawing operations
                    try {
                        // Start Direct2D rendering session
                        m_d2dRenderTarget->BeginDraw();                  
                        VectorApplyD2DAA(m_d2dRenderTarget.Get());                          // Video settings: Anti-Aliasing for every 2D shape and the text (VectorAA.h)
                    }
                    catch (const std::exception& e) {
                        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Failed to begin 2D draw: %hs", e.what());
                        
                        // Clear rendering flag
                        threadManager.threadVars.bIsRendering.store(false); 
                        // Exit on 2D begin failure
                        return;                                         
                    }

                    // Verify system state before 2D rendering
                    if ((!threadManager.threadVars.bIsShuttingDown.load()) &&
                        (!bIsMinimized.load()) &&
                        (!threadManager.threadVars.bIsResizing.load()) &&
                        (bIsInitialized.load()))
                    {
                        // Scene-specific 2D rendering
                        switch (scene.stSceneType)
                        {
                            case SceneType::SCENE_INTRO:
                                if (moviePlayer.IsPlaying())
                                    RenderIntroMovie(); // also draws the video frame to the D2D overlay    
            
                                /* if (m_d2dTextures[int(BlitObj2DIndexType::IMG_SPLASH1)]) {
                                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_SPLASH1)))
                                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_SPLASH1), 0, 0, iOrigWidth, iOrigHeight);
                                    else
                                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_SPLASH1, 0, 0, iOrigWidth, iOrigHeight);
                                } */
                                break;

                           case SceneType::SCENE_INTRO_MOVIE:
                           {
                               RenderIntroMovie(); // Render intro movie scene
                               break;
                           }

                           case SceneType::SCENE_GAMETITLE:
                           {
                               #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                                   debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering game intro 2D elements");
                               #endif

                               // Always call — no-op when no effects active; lets graceful fade-outs
                               // complete even after loading finishes
                               fxManager.RenderLoadingText();

                               // TSOO image blit runs in this 2D overlay pass (after RenderGamePlay)
                               // so it composites ON TOP of all 3D model rendering
                               if (threadManager.threadVars.bLoaderTaskFinished.load() &&
                                   m_d2dTextures[int(BlitObj2DIndexType::IMG_TSOO)])
                               {
                                   int startX = (iOrigWidth - 536) / 2; // Centered horizontally
                                   int startY = (iOrigHeight - 466) / 2; // Centered vertically
                                   if (fxManager.IsImageFadeStrobeActive(BlitObj2DIndexType::IMG_TSOO))
                                       fxManager.RenderImageFadeStrobe(BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
                                   else
                                       Blit2DObjectToSize(BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
                               }
                               break;
                           }

                           case SceneType::SCENE_GAMEPLAY:
                           {
                               #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                                   debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering gameplay 2D elements");
                               #endif
                               if (!threadManager.threadVars.bLoaderTaskFinished.load() ||
                                   fxManager.HasActiveLoadingTextEffects())
                               {
                                   fxManager.RenderLoadingText();
                               }
                               break;
                           }
                       }
                   }

                   // Optional app-supplied 2D overlay (e.g. a game drawing its vector graphics with MyVectorRender, see VectorRender.h); no-op when unset.
                   if (gameplayPlaybackActive) RenderIntroMovie();
                   if (g_Overlay2DCallback) g_Overlay2DCallback(*this, iOrigWidth, iOrigHeight);

                   // Render FPS display and debug information (if enabled)
                   if (USE_FPS_DISPLAY && config.myConfig.showDebugInfo)
                   {
                       // Calculate FPS using frame timing
                       static auto lastFrameTime = std::chrono::steady_clock::now();                            // Last frame timestamp
                       static auto lastFPSTime = lastFrameTime;                                                 // Last FPS calculation time
                       static int frameCounter = 0;                                                             // Frame counter for FPS calculation

                       auto currentTime = std::chrono::steady_clock::now();   // Current frame timestamp
                       float deltaTime = std::chrono::duration<float>(currentTime - lastFrameTime).count();     // Frame delta time
                       float elapsedForFPS = std::chrono::duration<float>(currentTime - lastFPSTime).count();   // Elapsed time for FPS

                       lastFrameTime = currentTime;                                                             // Update last frame time
                       frameCounter++;                                                                          // Increment frame counter

                       // Update FPS every second
                       if (elapsedForFPS >= 1.0f)
                       {
                           fps = static_cast<float>(frameCounter) / elapsedForFPS;                              // Calculate FPS
                           frameCounter = 0;                                                                    // Reset frame counter
                           lastFPSTime = currentTime;                                                           // Reset FPS timer
                       }

                       // Build comprehensive debug information string
                       XMFLOAT3 Coords = myCamera.GetPosition();                                                

                       // Display Relative Information.
                       std::wstring fpsText = L"FPS: " + std::to_wstring(fps) +                                 
                           L"\nMOUSE: x" + std::to_wstring(myMouseCoords.x) + L", y" + std::to_wstring(myMouseCoords.y) +
                           L"\nClient Width: " + std::to_wstring(iOrigWidth) + L", Client Height:" + std::to_wstring(iOrigHeight) +
                           L"\nCamera X: " + std::to_wstring(Coords.x) + L", Y: " + std::to_wstring(Coords.y) + L", Z: " + std::to_wstring(Coords.z) +
                           L", Yaw: " + std::to_wstring(myCamera.m_yaw) + L", Pitch: " + std::to_wstring(myCamera.m_pitch) + L"\n" +
                           L"Global Light Count: " + std::to_wstring(lightsManager.GetLightCount()) + L"\n";    

                       // Font size scaled to resolution — matches console window sizing formula.
                       const float dbgFontSize = std::clamp(height / 108.0f, 8.0f, 12.0f);

                       // Render debug text in top-left corner
                       DrawMyText(fpsText, Vector2(5.0f, 5.0f), MyColor(255, 255, 255, 255), dbgFontSize);
                   }

                   // ── Renderer info overlay ─────────────────────────────────────────────
                   // Bottom-right corner: "DirectX 11 v<Major>.<Minor>.<Build>"
                   // Shown in selected scenes only; toggle USE_RENDERER_INFO in Renderer.h.
                   if (USE_RENDERER_INFO && !scene.bSceneSwitching && m_d2dRenderTarget && m_dwriteFactory)
                   {
                       bool riShow = (scene.stSceneType == SceneType::SCENE_GAMETITLE ||
                                      scene.stSceneType == SceneType::SCENE_GAMEPLAY  ||
                                      scene.stSceneType == SceneType::SCENE_INTRO     ||
                                      scene.stSceneType == SceneType::SCENE_INTRO_MOVIE ||
                                      scene.stSceneType == SceneType::SCENE_GAMEOVER);
                       #if defined(_DEBUG)
                           riShow = riShow || (scene.stSceneType == SceneType::SCENE_EXPERIMENT);
                       #endif

                       if (riShow)
                       {
                           // Font size scaled to resolution — same formula as console window.
                           const float riFontSize = std::clamp(
                               static_cast<float>(iOrigHeight) / 72.0f, 10.0f, 16.0f);

                           // e.g. "Debug CPGE v0.0.1723 15-06-2026"
                           static const std::wstring buildDate = []() -> std::wstring {
                               const char* d = __DATE__; // "Mmm DD YYYY", e.g. "Jun 15 2026"
                               const char* m = "JanFebMarAprMayJunJulAugSepOctNovDec";
                               int mon = 1;
                               for (int i = 0; i < 12; i++) {
                                   if (d[0]==m[i*3] && d[1]==m[i*3+1] && d[2]==m[i*3+2]) { mon=i+1; break; }
                               }
                               int day  = (d[4]==' ') ? (d[5]-'0') : ((d[4]-'0')*10+(d[5]-'0'));
                               int year = (d[7]-'0')*1000+(d[8]-'0')*100+(d[9]-'0')*10+(d[10]-'0');
                               wchar_t buf[12];
                               swprintf_s(buf, 12, L"%02d-%02d-%04d", day, mon, year);
                               return std::wstring(buf);
                           }();
                           const std::wstring riText =
                               std::wstring(BUILD_TYPE_W L" " RENDERER_NAME_W L" " GAME_NAME_W L" v") +
                               std::to_wstring(CURRENT_BUILD_VERSION)    + L"." +
                               std::to_wstring(CURRENT_BUILD_SUBVERSION) + L"." +
                               std::to_wstring(CURRENT_BUILD)            + L" " +
                               buildDate;

                           // Measure actual text dimensions via DirectWrite layout so X and Y
                           // are exactly: X = right edge - textWidth, Y = bottom edge - textHeight.
                           IDWriteTextFormat* riFmt = GetOrCreateTextFormat(FontName, riFontSize);
                           if (riFmt)
                           {
                               ComPtr<IDWriteTextLayout> riLayout;
                               HRESULT riHr = m_dwriteFactory->CreateTextLayout(
                                   riText.c_str(), static_cast<UINT32>(riText.size()),
                                   riFmt,
                                   static_cast<float>(iOrigWidth),   // max layout width
                                   riFontSize * 2.0f,                // max layout height
                                   &riLayout);

                               if (SUCCEEDED(riHr) && riLayout)
                               {
                                   DWRITE_TEXT_METRICS riMetrics = {};
                                   riLayout->GetMetrics(&riMetrics);

                                   // Start X = right edge minus the actual text width.
                                   // Start Y = bottom edge minus the actual text height.
                                   const float riX = static_cast<float>(iOrigWidth)  - riMetrics.width;
                                   const float riY = static_cast<float>(iOrigHeight) - riMetrics.height;

                                   if (!m_pixelBrush)
                                       m_d2dRenderTarget->CreateSolidColorBrush(
                                           D2D1::ColorF(220.0f/255.0f, 220.0f/255.0f, 220.0f/255.0f, 1.0f),
                                           &m_pixelBrush);
                                   else
                                       m_pixelBrush->SetColor(
                                           D2D1::ColorF(220.0f/255.0f, 220.0f/255.0f, 220.0f/255.0f, 1.0f));

                                   m_d2dRenderTarget->DrawTextLayout(
                                       D2D1::Point2F(riX, riY),
                                       riLayout.Get(),
                                       m_pixelBrush.Get());
                               }
                           }
                       }
                   }

                   // 5-second OSD notification after F2 debug toggle
                   if (bDebugOSDActive)
                   {
                       float osdElapsed = std::chrono::duration<float>(
                           std::chrono::steady_clock::now() - debugOSDStartTime).count();
                       if (osdElapsed < 5.0f)
                       {
                           std::wstring osdMsg = config.myConfig.showDebugInfo
                               ? L"=> Debug Info: ENABLED"
                               : L"=> Debug Info: DISABLED";
                           DrawMyText(osdMsg, Vector2(10.0f, 80.0f), MyColor(255, 220, 0, 255), 14.0f);
                       }
                       else
                           bDebugOSDActive = false;
                   }

                   #if defined(_DEBUG)
                       if (bTimingOSDActive)
                       {
                           float timingOsdElapsed = std::chrono::duration<float>(
                               std::chrono::steady_clock::now() - timingOSDStartTime).count();
                           if (timingOsdElapsed < 5.0f)
                               DrawMyText(timingOSDMessage, Vector2(10.0f, 104.0f), MyColor(255, 220, 0, 255), 14.0f);
                           else
                               bTimingOSDActive = false;
                       }
                   #endif

                   // Render loading indicator if assets are still loading
                   if (!threadManager.threadVars.bLoaderTaskFinished.load())
                   {
                       // Animate loading indicator
                       delay++;                                               // Increment animation delay counter
                       if (delay > 3)                                         // Update animation every 3 frames
                       {
                           loadIndex++;                                       // Move to next animation frame
                           if (loadIndex > 9) { loadIndex = 0; }              // Reset animation cycle
                           delay = 0;                                         // Reset delay counter
                       }

                       // Render animated loading circle
                       if ((m_d2dTextures[int(BlitObj2DIndexType::BG_LOADER_CIRCLE)]))
                       {
                           iPosX = loadIndex << 5;                            // Calculate X offset for animation frame
                           // Draw loading circle in bottom-right corner
                           Blit2DObjectAtOffset(BlitObj2DIndexType::BG_LOADER_CIRCLE, iOrigWidth - 34, iOrigHeight - 45, iPosX, 0, 32, 32);
                       }
                   }

                   // Apply 2D post-processing effects
                   try {
                       fxManager.Render2D();                                  // Render 2D effects overlay
                   }
                   catch (const std::exception& e) {
                       debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] 2D effects rendering failed: %hs", e.what());
                   }

                   // Render GUI windows and interface elements
                   try {
                       guiManager.Render();                                   // Render all GUI windows and controls
                   }
                   catch (const std::exception& e) {
                       debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] GUI rendering failed: %hs", e.what());
                   }

                   // Console window rendering is now handled by GUIManager::Render()
                   // via the GUIWindow::onCustomRender callback set in ConsoleWindow::CreateInGUIManager().

                   // Render mouse cursor (always on top)
                   if ((m_d2dTextures[int(BlitObj2DIndexType::BLIT_ALWAYS_CURSOR)]))
                       Blit2DObject(BlitObj2DIndexType::BLIT_ALWAYS_CURSOR, myMouseCoords.x, myMouseCoords.y);

                   // Blinking REC indicator when screen recorder is active
                   if (screenRecorder.IsRecording())
                   {
                       static int recBlinkCounter = 0;
                       recBlinkCounter = (recBlinkCounter + 1) % 60;
                       if (recBlinkCounter < 30) // visible for first half of the 60-frame cycle
                       {
                           DrawMyText(L"\u25CF REC",
                               Vector2(width - 75.0f, 12.0f),
                               MyColor::Red(),
                               18.0f);
                       }
                   }

                   // End Direct2D drawing operations
                   try
                   {
                       HRESULT hr = m_d2dRenderTarget->EndDraw();             // End Direct2D rendering session
                       if (FAILED(hr))
                       {
                           debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Direct2D EndDraw failed (0x%08X)", hr);
                       }

                       // STEP 8G: Render post-processing effects (after 2D but before present)
                       fxManager.Render();                                    // Render fade effects and post-processing
                   }
                   catch (const std::exception& e)
                   {
                       debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Post-processing effects failed: %hs", e.what());
                   }

                   #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                       debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] 2D rendering operations completed");
                   #endif
               }
               else
               {
                   debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RENDERFRAME] Could not acquire D2D render lock - skipping 2D operations");
               }
           }

           #if defined(_DEBUG)
               if (bCollectTiming)
               {
                   const auto timingAfterOverlay = std::chrono::steady_clock::now();
                   timingSample.d2dOverlayMs = timingMs(timingPhaseStart, timingAfterOverlay);
                   timingPhaseStart = timingAfterOverlay;
               }
           #endif

           // STEP 9: Present the final frame to the display
           #if defined(_DEBUG)
               const auto timingPresentStart = std::chrono::steady_clock::now();
           #endif

           try {
               #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                   debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Presenting frame to display");
               #endif
               
               // 60 fps recording gate (METAL_DESIGN.md §8): if the render
               // thread's sustained frame time tripped the stop rule, finalise
               // the file now instead of capturing another frame — recording
               // yields, the game never drops a frame for the encoder.  One
               // StopRecording() per recorder, one-shot log; the menu label
               // flips back via the main loop's ConsumeStateChanged() poll.
               if (RecordingGate::ConsumeStopRequest())
               {
                   if (screenRecorder.IsRecording()) screenRecorder.StopRecording();
                   if (gameplayRecorder.IsRecording()) gameplayRecorder.StopRecording();
                   debug.logLevelMessage(LogLevel::LOG_WARNING, L"[REC] Frame budget exceeded while recording — recording stopped, file finalised.");
               }
               else
               {
                   // Capture back-buffer BEFORE Present so the fully-composed frame is recorded
                   screenRecorder.CaptureFrame(m_d3dDevice.Get(), m_d3dContext.Get(), m_swapChain.Get());
                    if (gameplayRecorder.IsRecording()) gameplayRecorder.CaptureFrame(m_d3dDevice.Get(), m_d3dContext.Get(), m_swapChain.Get());
               }

               // Present frame with VSync setting from configuration
               if (m_swapChain) {
                   // Present with VSync when enabled (sync interval 1).
                   // Present with sync interval 0 when disabled (unlocked).
                   UINT syncInterval = config.myConfig.enableVSync ? 1 : 0;
                   HRESULT presentResult = m_swapChain->Present(syncInterval, 0);

                   // Check for present failure.
                   if (FAILED(presentResult)) {
                       debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Present failed (0x%08X)", presentResult);
                   }

               }
           }
           catch (const std::exception& e) {
               debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Present operation failed: %hs", e.what());
           }

           #if defined(_DEBUG)
               if (bCollectTiming)
               {
                   const auto timingFrameEnd = std::chrono::steady_clock::now();
                   timingSample.presentMs = timingMs(timingPresentStart, timingFrameEnd);
                   timingSample.totalMs = timingMs(timingFrameStart, timingFrameEnd);
                   RecordTimingSample(timingSample);
               }
           #endif

           // STEP 10: Clear rendering state for next frame
           threadManager.threadVars.bIsRendering.store(false);            // Clear rendering flag atomically

#ifdef RENDERER_IS_THREAD
       } // End of while loop for threaded rendering
#endif

       #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
           debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Render operation completed successfully");
       #endif
   }
   catch (const std::exception& e)
   {
       // CRITICAL: Exception handling with proper cleanup
       debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[RENDERFRAME] Critical exception occurred: %hs", e.what());
       
       // Ensure rendering flag is cleared on exception
       threadManager.threadVars.bIsRendering.store(false);
   }

   #ifdef RENDERER_IS_THREAD
      // Thread exit logging
      #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
          debug.logLevelMessage(LogLevel::LOG_INFO, L"[RENDERFRAME] Render thread exiting normally");
      #endif
   #endif

   // FINAL: Ensure rendering state is cleared
   threadManager.threadVars.bIsRendering.store(false);

   // Note: exclusiveRenderLock will be automatically released when it goes out of scope
}

/* ---------------------------------------------------------------------
   Shadow depth passes + per-frame shadow binding (b6 / t8 / t9 / s2).
   `lights` MUST be the exact vector uploaded to the GlobalLightBuffer so
   lightShadowInfo[i] lines up with globalLights[i] in the pixel shader.
   Always leaves b6 bound (useShadowMap = 0 when shadows are off) so the
   pixel shader never reads an unbound constant buffer.
   --------------------------------------------------------------------- */
void DX11Renderer::RenderShadowPass(const std::vector<LightStruct>& lights)
{
    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    if (!ctx) return;

    // Unbind t8/t9 first - the depth textures cannot be SRV and DSV at the same time.
    ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
    ctx->PSSetShaderResources(SLOT_shadowMap, 2, nullSRVs);

    m_shadowFrame.enabled = false;
    m_shadowFrame.views.clear();

    if (m_shadowResourcesReady && threadManager.threadVars.bLoaderTaskFinished.load())
    {
        // Gather world-space bounding spheres of every shadow-casting mesh.
        m_shadowCasters.clear();
        m_shadowCasterModels.clear();
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            if (!m.m_isLoaded || m.bIsDestroyed) continue;
            ModelInfo& mi = m.m_modelInfo;
            if (mi.bIsTransformProxy || mi.bIsTransformOnly || !mi.castShadows) continue;
            if (!mi.vertexBuffer || !mi.indexBuffer || mi.indices.empty()) continue;
            if (!ModelComputeShadowBounds(mi)) continue;

            XMFLOAT4X4 w;
            XMStoreFloat4x4(&w, mi.worldMatrix);
            const float scale[3] = { mi.scale.x, mi.scale.y, mi.scale.z };
            ShadowCaster c{};
            ShadowMakeWorldSphere(mi.shadowBoundsCenter, mi.shadowBoundsRadius, scale, &w._11, c);
            m_shadowCasters.push_back(c);
            m_shadowCasterModels.push_back(i);
        }

        const XMFLOAT3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        BuildShadowFrame(lights, m_shadowCasters, camPos, m_shadowFrame);
    }

    if (m_shadowFrame.enabled)
    {
        // Save the main-pass state the depth passes overwrite.
        ComPtr<ID3D11RenderTargetView> savedRTV;
        ComPtr<ID3D11DepthStencilView> savedDSV;
        ctx->OMGetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.GetAddressOf());
        UINT numVP = 1;
        D3D11_VIEWPORT savedVP = {};
        ctx->RSGetViewports(&numVP, &savedVP);
        ComPtr<ID3D11RasterizerState> savedRS;
        ctx->RSGetState(savedRS.GetAddressOf());

        ctx->RSSetState(m_shadowRasterState.Get());
        ctx->IASetInputLayout(m_shadowInputLayout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_shadowVS.Get(), nullptr, 0);
        ctx->PSSetShader(nullptr, nullptr, 0);                                  // depth only
        ctx->VSSetConstantBuffers(0, 1, m_shadowPassCB.GetAddressOf());

        const UINT stride = sizeof(Vertex);
        const UINT offset = 0;

        for (const ShadowView& view : m_shadowFrame.views)
        {
            const bool isDir = (view.target == SHADOW_TARGET_DIRECTIONAL);
            ID3D11DepthStencilView* dsv = isDir ? m_shadowDirDSV.Get() : m_shadowLocalDSV[view.target].Get();
            if (!dsv) continue;
            const float size = static_cast<float>(isDir ? m_shadowDirSize : m_shadowLocalSize);

            ctx->OMSetRenderTargets(0, nullptr, dsv);
            ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
            D3D11_VIEWPORT vp = { 0.0f, 0.0f, size, size, 0.0f, 1.0f };
            ctx->RSSetViewports(1, &vp);

            for (size_t c = 0; c < m_shadowCasters.size(); ++c)
            {
                if (!ShadowViewAffectsCaster(view, m_shadowCasters[c])) continue;
                ModelInfo& mi = scene.scene_models[m_shadowCasterModels[c]].m_modelInfo;

                XMFLOAT4X4 w;
                XMStoreFloat4x4(&w, mi.worldMatrix);
                float wlvp[16];
                ShadowMat4Mul(&w._11, view.viewProj, wlvp);

                D3D11_MAPPED_SUBRESOURCE mapped = {};
                if (FAILED(ctx->Map(m_shadowPassCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
                float* dst = static_cast<float*>(mapped.pData);
                for (int r = 0; r < 4; ++r)                                     // transpose for HLSL column_major
                    for (int col = 0; col < 4; ++col)
                        dst[col * 4 + r] = wlvp[r * 4 + col];
                dst[16] = mi.scale.x; dst[17] = mi.scale.y; dst[18] = mi.scale.z; dst[19] = 1.0f;
                ctx->Unmap(m_shadowPassCB.Get(), 0);

                ctx->IASetVertexBuffers(0, 1, mi.vertexBuffer.GetAddressOf(), &stride, &offset);
                ctx->IASetIndexBuffer(mi.indexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
                ctx->DrawIndexed(static_cast<UINT>(mi.indices.size()), 0, 0);
            }
        }

        // Restore the main pass.
        ctx->OMSetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.Get());
        ctx->RSSetViewports(1, &savedVP);
        ctx->RSSetState(savedRS.Get());
    }

    // b6 for this frame (always uploaded; zeroed flags when shadows are off).
    if (m_shadowFrameCB)
    {
        ShadowBufferData sb;
        ShadowPackGPU(m_shadowFrame, true, sb);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(ctx->Map(m_shadowFrameCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            memcpy(mapped.pData, &sb, sizeof(ShadowBufferData));
            ctx->Unmap(m_shadowFrameCB.Get(), 0);
        }
        ctx->PSSetConstantBuffers(SLOT_SHADOW_BUFFER, 1, m_shadowFrameCB.GetAddressOf());
    }

    // t8 / t9 / s2 stay bound for every model drawn this frame (Model::Render no longer touches them).
    if (m_shadowFrame.enabled)
    {
        ID3D11ShaderResourceView* srvs[2] = { m_shadowDirSRV.Get(), m_shadowLocalSRV.Get() };
        ctx->PSSetShaderResources(SLOT_shadowMap, 2, srvs);                     // t8, t9
    }
    if (m_shadowCmpSampler)
        ctx->PSSetSamplers(SLOT_SHADOW_SAMPLER_STATE, 1, m_shadowCmpSampler.GetAddressOf());
}

/* ---------------------------------------------------------------------
   Planar reflections (see "Planar Reflections" in Lights.h).
   PlanarPlan(): registers every reflector's plane for this frame and decides whether the planar array
   is active.  Runs BEFORE RenderShadowPass so the b6 upload already carries the planes.
   --------------------------------------------------------------------- */
void DX11Renderer::PlanarPlan()
{
    PlanarBeginPlan();

    if (config.myConfig.planarEnabled && threadManager.threadVars.bLoaderTaskFinished.load())
    {
        const XMFLOAT3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            m.m_modelInfo.planarPlaneIndex = -1;
            if (!m.m_isLoaded || m.bIsDestroyed || m.m_modelInfo.bIsTransformProxy || m.m_modelInfo.bIsTransformOnly) continue;
            if (!ModelIsPlanarReflector(m.m_modelInfo)) continue;
            XMFLOAT4X4 w;
            XMStoreFloat4x4(&w, m.m_modelInfo.worldMatrix);
            const float scale[3] = { m.m_modelInfo.scale.x, m.m_modelInfo.scale.y, m.m_modelInfo.scale.z };
            ModelPlanarRegister(m.m_modelInfo, &w._11, scale, camPos);
        }
    }

    if (g_planarFrame.planeCount > 0 && !m_planarColorTex && !m_planarFailed)
        CreatePlanarResources();

    PlanarFrameBegin(m_planarColorTex != nullptr, static_cast<float>(m_renderTargetWidth), static_cast<float>(m_renderTargetHeight));
}

/* ---------------------------------------------------------------------
   Planar reflection pass: re-renders every non-reflector model through each plane's mirrored camera
   into that plane's array slice, then binds the array at t11.  Runs AFTER RenderShadowPass (shadow maps
   + b6 already bound) and BEFORE the main model loop.  The model loop re-sets every model's view /
   projection / camera each frame, so overwriting them here is safe.  t11 is unbound while a slice is a
   render target.
   --------------------------------------------------------------------- */
void DX11Renderer::RenderPlanarPass()
{
    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    if (!ctx) return;

    ID3D11ShaderResourceView* nullSRV = nullptr;
    ctx->PSSetShaderResources(SLOT_planarMap, 1, &nullSRV);

    if (g_planarFrame.active && g_planarFrame.renderThisFrame && m_planarColorTex)
    {
        // Save the main-pass state.
        ComPtr<ID3D11RenderTargetView> savedRTV;
        ComPtr<ID3D11DepthStencilView> savedDSV;
        ctx->OMGetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.GetAddressOf());
        UINT numVP = 1;
        D3D11_VIEWPORT savedVP = {};
        ctx->RSGetViewports(&numVP, &savedVP);

        D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(m_planarW), static_cast<float>(m_planarH), 0.0f, 1.0f };

        // Real camera (row-vector float[16] == XMMATRIX bytes).
        XMFLOAT4X4 v4, p4;
        XMStoreFloat4x4(&v4, myCamera.GetViewMatrix());
        XMStoreFloat4x4(&p4, myCamera.GetProjectionMatrix());
        const XMFLOAT3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };

        for (int plane = 0; plane < g_planarFrame.planeCount; ++plane)
        {
            ID3D11RenderTargetView* rtv = m_planarRTV[plane].Get();
            ctx->OMSetRenderTargets(1, &rtv, m_planarDSV.Get());
            const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            ctx->ClearRenderTargetView(rtv, clearColor);
            ctx->ClearDepthStencilView(m_planarDSV.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
            ctx->RSSetViewports(1, &vp);

            XMFLOAT4X4 mv4, mp4;
            float rcam[3];
            PlanarBuildCamera(&v4._11, &p4._11, camPos, g_planarFrame.planes[plane].n, g_planarFrame.planes[plane].d,
                              true, &mv4._11, &mp4._11, rcam);
            const XMMATRIX mirrorView = XMLoadFloat4x4(&mv4);
            const XMMATRIX mirrorProj = XMLoadFloat4x4(&mp4);

            for (int i = 0; i < MAX_SCENE_MODELS; ++i)
            {
                Model& m = scene.scene_models[i];
                if (!m.m_isLoaded || m.m_modelInfo.bIsTransformProxy) continue;
                if (ModelIsPlanarReflector(m.m_modelInfo)) continue;           // a reflector never reflects itself

                m.m_modelInfo.fxActive         = false;
                m.m_modelInfo.viewMatrix       = mirrorView;
                m.m_modelInfo.projectionMatrix = mirrorProj;
                m.m_modelInfo.cameraPosition   = XMFLOAT3(rcam[0], rcam[1], rcam[2]);
                m.Render(ctx, 0.0f);
            }
        }

        ctx->OMSetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.Get());
        ctx->RSSetViewports(1, &savedVP);
        g_planarFrame.hasImage = true;
    }

    if (g_planarFrame.active && g_planarFrame.hasImage && m_planarSRV)
    {
        ID3D11ShaderResourceView* srv = m_planarSRV.Get();
        ctx->PSSetShaderResources(SLOT_planarMap, 1, &srv);
    }
}

/* ---------------------------------------------------------------------
   Live scene capture (see "Live scene capture" in Lights.h).  Captures ONE face of the capture cube per
   frame: the face starts as a copy of the sky probe face, every model is drawn over it with a 90 degree
   camera at the capture point, and after the sixth face the mip chain is regenerated and the cube becomes
   the t10 source.  Runs AFTER RenderShadowPass (shadow maps + b6 bound) and before the main model loop.
   --------------------------------------------------------------------- */
void DX11Renderer::RenderReflectionCapture(float deltaTime)
{
    ID3D11DeviceContext* ctx = m_d3dContext.Get();
    if (!ctx || !m_reflTex || !m_reflSRV || !g_reflectionFrame.active) return;

    if (!config.myConfig.reflectionLive || !threadManager.threadVars.bLoaderTaskFinished.load())
    {
        g_reflectionCapture.ready = false;
        return;
    }
    if (!m_capTex && !m_capFailed)
        CreateCaptureResources();
    if (!m_capTex) return;

    const XMFLOAT3 cp = myCamera.GetPosition();
    const float camPos[3] = { cp.x, cp.y, cp.z };
    int face = 0;
    bool lastFace = false;
    if (ReflectionCaptureNext(deltaTime, camPos, face, lastFace))
    {
        // t10 -> sky while a face of the capture cube is a render target.
        ID3D11ShaderResourceView* skySRV = m_reflSRV.Get();
        ctx->PSSetShaderResources(SLOT_sceneProbe, 1, &skySRV);

        ComPtr<ID3D11RenderTargetView> savedRTV;
        ComPtr<ID3D11DepthStencilView> savedDSV;
        ctx->OMGetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.GetAddressOf());
        UINT numVP = 1;
        D3D11_VIEWPORT savedVP = {};
        ctx->RSGetViewports(&numVP, &savedVP);

        // Base: the sky probe's face (mip 0), so the background behind the models is the procedural sky.
        const UINT sub = D3D11CalcSubresource(0, static_cast<UINT>(face), static_cast<UINT>(m_reflProbe.mipCount));
        ctx->CopySubresourceRegion(m_capTex.Get(), sub, 0, 0, 0, m_reflTex.Get(), sub, nullptr);

        ID3D11RenderTargetView* rtv = m_capRTV[face].Get();
        ctx->OMSetRenderTargets(1, &rtv, m_capDSV.Get());
        ctx->ClearDepthStencilView(m_capDSV.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(m_reflProbe.size), static_cast<float>(m_reflProbe.size), 0.0f, 1.0f };
        ctx->RSSetViewports(1, &vp);

        float v[16], p[16];
        const float nearZ = std::max(static_cast<float>(config.myConfig.nearPlane), 0.05f);
        const float farZ  = std::max(static_cast<float>(config.myConfig.farPlane), nearZ + 1.0f);
        ReflectionCaptureFaceCamera(face, g_reflectionCapture.origin, nearZ, farZ, true, false, v, p);
        XMFLOAT4X4 v4, p4;
        std::memcpy(&v4, v, sizeof(v));
        std::memcpy(&p4, p, sizeof(p));
        const XMMATRIX capView = XMLoadFloat4x4(&v4);
        const XMMATRIX capProj = XMLoadFloat4x4(&p4);
        const XMFLOAT3 origin(g_reflectionCapture.origin[0], g_reflectionCapture.origin[1], g_reflectionCapture.origin[2]);

        const bool planarWasActive = g_planarFrame.active;                      // reflectors' screen-space planar mix is meaningless here
        g_planarFrame.active = false;
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            if (!m.m_isLoaded || m.m_modelInfo.bIsTransformProxy) continue;
            m.m_modelInfo.fxActive         = false;
            m.m_modelInfo.viewMatrix       = capView;
            m.m_modelInfo.projectionMatrix = capProj;
            m.m_modelInfo.cameraPosition   = origin;
            m.Render(ctx, 0.0f);
        }
        g_planarFrame.active = planarWasActive;

        ctx->OMSetRenderTargets(1, savedRTV.GetAddressOf(), savedDSV.Get());
        ctx->RSSetViewports(1, &savedVP);

        if (lastFace)
        {
            ctx->GenerateMips(m_capSRV.Get());
            g_reflectionCapture.ready = true;
        }
    }

    // t10: the capture cube once a full cycle exists, otherwise the sky cube.
    ID3D11ShaderResourceView* probeSRV = g_reflectionCapture.ready ? m_capSRV.Get() : m_reflSRV.Get();
    ctx->PSSetShaderResources(SLOT_sceneProbe, 1, &probeSRV);
}

/* ---------------------------------------------------------------------
   This function is for the SceneType::SCENE_GAMEPLAY rendering logic
   --------------------------------------------------------------------- */
inline void DX11Renderer::RenderGamePlay(float deltaTime)
{
    // Primary gameplay scene - full 3D rendering pipeline
    if (m_d3dContext && m_cameraConstantBuffer)
    {
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
            debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering gameplay scene - 3D pipeline");
        #endif

        // Update camera constant buffer for 3D rendering
        ConstantBuffer cb;                               // Camera constant buffer data
        // Current view matrix from camera
        cb.viewMatrix = myCamera.GetViewMatrix();
        // Current projection matrix
        cb.projectionMatrix = myCamera.GetProjectionMatrix();
        // Current camera world position
        cb.cameraPosition = myCamera.GetPosition();

        // Map and update the constant buffer
        D3D11_MAPPED_SUBRESOURCE mappedResource;
        HRESULT hr = m_d3dContext->Map(m_cameraConstantBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource);
        if (SUCCEEDED(hr)) {
            // Copy camera data to GPU — asm MemoryCopy: REP MOVSQ throughput
            MemoryCopy(&cb, mappedResource.pData, sizeof(ConstantBuffer));
            // Unmap the buffer
            m_d3dContext->Unmap(m_cameraConstantBuffer.Get(), 0);
            // Bind the constant buffer to vertex shader slot 0
            m_d3dContext->VSSetConstantBuffers(SLOT_CONST_BUFFER, 1, m_cameraConstantBuffer.GetAddressOf());
        }
        else {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Failed to map camera constant buffer (0x%08X)", hr);
        }

        // Debug pixel shader controls (debug builds only)
        #if defined(_DEBUG_RENDERER_) && defined(_DEBUG) && defined(_DEBUG_PIXSHADER_)
        // Real-time pixel shader debug mode switching
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('1')) SetDebugMode(0); // Production view mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('2')) SetDebugMode(1); // Normals only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('3')) SetDebugMode(2); // Texture only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('4')) SetDebugMode(3); // Lighting only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('5')) SetDebugMode(4); // Specular only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('6')) SetDebugMode(5); // Attenuation/normals mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('7')) SetDebugMode(6); // Shadows only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('8')) SetDebugMode(7); // Reflection only mode
            if (KeyboardHandler::GetInstance().IsPlatformKeyPressed('9')) SetDebugMode(8); // Metallic only mode
        #endif

        // Animate lights (pulse / flicker / strobe) each frame before uploading
        // the light buffer — mirrors the Vulkan and OpenGL render paths.
        lightsManager.AnimateLights(deltaTime);

        // Upload global light buffer BEFORE model draw calls so that every
        // DrawIndexed in the loop below sees the correct scene lights in b3.
        // Previously this block sat after the loop — causing all models to be
        // drawn with stale/zero light data on every frame.
        // globalLights is hoisted so the shadow pass uses the SAME vector (same order).
        std::vector<LightStruct> globalLights = lightsManager.GetAllLights();
        {

            GlobalLightBuffer glb = {};
            glb.numLights = static_cast<int>(globalLights.size());
            if (glb.numLights > MAX_GLOBAL_LIGHTS)
                glb.numLights = MAX_GLOBAL_LIGHTS;

            // Bulk copy all lights at once — single REP MOVSQ pass instead of per-element memcpy loop
            MemoryCopy(globalLights.data(), glb.lights, static_cast<size_t>(glb.numLights) * sizeof(LightStruct));

            for (int i = 0; i < glb.numLights; ++i)
            {
                #if defined(_DEBUG_RENDERER_) && defined(_DEBUG_LIGHTING_)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG,
                        L"[RENDERFRAME] Light[%d] active=%d intensity=%.2f color=(%.2f %.2f %.2f) range=%.2f type=%d pos=(%.2f, %.2f, %.2f)",
                        i, glb.lights[i].active, glb.lights[i].intensity,
                        glb.lights[i].color.x, glb.lights[i].color.y, glb.lights[i].color.z,
                        glb.lights[i].range, glb.lights[i].type,
                        glb.lights[i].position.x, glb.lights[i].position.y, glb.lights[i].position.z);
                #endif
            }

            D3D11_MAPPED_SUBRESOURCE mapped;
            HRESULT hrLight = m_d3dContext->Map(m_globalLightBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (SUCCEEDED(hrLight))
            {
                // Zero the full allocated GPU region (1728 bytes) before copying the
                // CPU struct (1296 bytes) so the shader never reads stale data.
                // asm MemoryZero: REP STOSQ — clears at hardware bandwidth
                static const UINT kGlobalLightCBMinBytes = 1728;
                MemoryZero(mapped.pData, kGlobalLightCBMinBytes);
                // asm MemoryCopy: REP MOVSQ — uploads struct at hardware bandwidth
                MemoryCopy(&glb, mapped.pData, sizeof(GlobalLightBuffer));
                m_d3dContext->Unmap(m_globalLightBuffer.Get(), 0);
                m_d3dContext->PSSetConstantBuffers(SLOT_GLOBAL_LIGHT_BUFFER, 1, m_globalLightBuffer.GetAddressOf());
            }
        }

        // Planar reflection planning: registers reflector planes + decides active BEFORE b6 is uploaded.
        PlanarPlan();

        // Scene reflection probe (t5 for models without their own environment map).  Must run
        // BEFORE RenderShadowPass: that uploads b6, which carries the reflection scale / mip range.
        UpdateReflectionProbe(globalLights, deltaTime);

        // Shadow depth passes, then bind b6 / t8 / t9 / s2 for the model loop below.
        RenderShadowPass(globalLights);

        // Planar reflection mirror render (needs the shadow maps / b6 bound above), then t11.
        RenderPlanarPass();

        // Live scene capture into the reflection cube (one face per frame), then t10.
        RenderReflectionCapture(deltaTime);

        // Render 3D models if loading is complete
        if (threadManager.threadVars.bLoaderTaskFinished.load())
        {
            #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
                debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering 3D models");
            #endif

            // Optional wireframe rendering for debug purposes
            #if defined(_RENDERER_WIREFRAME_)
                if (wireframeRS) {
                    m_d3dContext->RSSetState(wireframeRS.Get()); // Apply wireframe rasterizer
                }
            #endif

            // Render all loaded scene models
            for (int i = 0; i < MAX_SCENE_MODELS; ++i)
            {
                if (scene.scene_models[i].m_isLoaded && !scene.scene_models[i].m_modelInfo.bIsTransformProxy)   // Only render loaded mesh models
                {
                    // Configure model rendering parameters
                    scene.scene_models[i].m_modelInfo.fxActive = false; // Disable FX for now
                    scene.scene_models[i].m_modelInfo.viewMatrix = myCamera.GetViewMatrix();
                    scene.scene_models[i].m_modelInfo.projectionMatrix = myCamera.GetProjectionMatrix();
                    scene.scene_models[i].m_modelInfo.cameraPosition = myCamera.GetPosition();

                    // Render the model to the current context
                    scene.scene_models[i].Render(m_d3dContext.Get(), deltaTime);
                }
            }
        }
    }
}

/* ---------------------------------------------------------------------
   This function is for the SceneType::SCENE_INTRO_MOVIE rendering logic
   --------------------------------------------------------------------- */
inline void DX11Renderer::RenderIntroMovie()
{
    #if defined(_DEBUG_RENDERER_) && defined(_DEBUG)
        debug.logLevelMessage(LogLevel::LOG_DEBUG, L"[RENDERFRAME] Rendering movie intro 2D elements");
    #endif

    // Movie playback 2D rendering
    if (moviePlayer.IsPlaying() || (gameplayPlaybackActive && moviePlayer.IsPaused())) {
        // Render the movie to fill the entire screen.
        // UpdateFrame() is called before D2D BeginDraw (in RenderFrame) to keep all
        // D3D11 context->Map() calls outside BeginDraw (SEH exception 0x87D guard).
        moviePlayer.Render(Vector2(0, 0), Vector2(iOrigWidth, iOrigHeight));

        // Draw company logo overlay at half size, bottom-left corner
        if (!gameplayPlaybackActive && m_d2dTextures[int(BlitObj2DIndexType::IMG_COMPANYLOGO)]) {
            D2D1_SIZE_F logoSz = m_d2dTextures[int(BlitObj2DIndexType::IMG_COMPANYLOGO)]->GetSize();
            int halfW = static_cast<int>(logoSz.width  * 0.5f);
            int halfH = static_cast<int>(logoSz.height * 0.5f);
            if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_COMPANYLOGO)))
                fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_COMPANYLOGO), 0, iOrigHeight - halfH, halfW, halfH);
            else
                Blit2DObjectToSize(BlitObj2DIndexType::IMG_COMPANYLOGO, 0, iOrigHeight - halfH, halfW, halfH);
        }

        // Spacebar skip — identical across all four renderers: the movie keeps playing
        // through the fade (no jarring freeze-frame cut) and is only stopped once
        // FadeOutThenCallback's own completion callback fires, so the fade duration
        // (1.0s) is the single source of truth instead of an immediate hard cut.
        // Only in SCENE_INTRO_MOVIE, not splash SCENE_INTRO.
        if (scene.stSceneType == SceneType::SCENE_INTRO_MOVIE && KeyboardHandler::GetInstance().IsPlatformKeyPressed(' ') && !scene.bSceneSwitching)
        {
            scene.bSceneSwitching = true;
            fxManager.FadeOutThenCallback(XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f), 1.0f, 0.06f, []() {
                moviePlayer.Stop();
            });
        }
    }
}

void DX11Renderer::RenderBackgroundImage()
{
    if (!m_d2dRenderTarget)
        return;

    // Guard: skip if system is in a state that makes rendering unsafe
    if (threadManager.threadVars.bIsShuttingDown.load() ||
        bIsMinimized.load()                             ||
        threadManager.threadVars.bIsResizing.load()     ||
        !bIsInitialized.load())
        return;

    // Acquire D2D lock — same lock used by the main 2D rendering block
    ThreadLockHelper d2dBgLock(threadManager, D2DLockName, 100);
    if (!d2dBgLock.IsLocked())
    {
        debug.logDiagLevelMessage(LogLevel::LOG_WARNING, L"[RenderBackgroundImage] Could not acquire D2D lock - skipping background");
        return;
    }

    m_d2dRenderTarget->BeginDraw();
    VectorApplyD2DAA(m_d2dRenderTarget.Get());                          // Video settings: Anti-Aliasing for every 2D shape and the text (VectorAA.h)

    switch (scene.stSceneType)
    {
        case SceneType::SCENE_GAMETITLE:
        {
            // Background image for game title screen
            if (threadManager.threadVars.bLoaderTaskFinished.load())
            {
                // Background image — render zoomed version at the same position if FX is active
                if (m_d2dTextures[int(BlitObj2DIndexType::IMG_GAMEINTRO1)]) {
                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_GAMEINTRO1)))
                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_GAMEINTRO1), 0, 0, iOrigWidth, iOrigHeight);
                    else
                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_GAMEINTRO1, 0, 0, iOrigWidth, iOrigHeight);
                }

                // Company logo overlay at half size, bottom-left corner
                if (!gameplayPlaybackActive && m_d2dTextures[int(BlitObj2DIndexType::IMG_COMPANYLOGO)]) {
                    D2D1_SIZE_F logoSz = m_d2dTextures[int(BlitObj2DIndexType::IMG_COMPANYLOGO)]->GetSize();
                    int halfW = static_cast<int>(logoSz.width  * 0.5f);
                    int halfH = static_cast<int>(logoSz.height * 0.5f);
                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_COMPANYLOGO)))
                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_COMPANYLOGO), 0, iOrigHeight - halfH, halfW, halfH);
                    else
                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_COMPANYLOGO, 0, iOrigHeight - halfH, halfW, halfH);
                }

                // Render 3D starfield effect if available
                if (fxManager.starfieldID > 0) {
                    fxManager.RenderFX(fxManager.starfieldID, m_d3dContext.Get(), myCamera.GetViewMatrix());
                }

                fxManager.RenderFireworks();

                // Render 3D warp dot tunnel if active
                if (fxManager.tunnelID > 0) {
                    fxManager.RenderFX(fxManager.tunnelID, m_d3dContext.Get(), myCamera.GetViewMatrix());
                }
            }
            else
            {
                if (m_d2dTextures[int(BlitObj2DIndexType::IMG_LOADING)]) {
                    // Consume (but no longer act on) the legacy black-fade-in trigger --
                    // the end-of-load pixel fader (FXManager::StartPixelFader, started from
                    // IOLoaderThread.cpp) now owns the loading-screen reveal/dissolve. Still
                    // calling FadeToImage() here raced a competing black overlay on top of
                    // (and hiding) the very start of the pixel dissolve.
                    if (threadManager.threadVars.bInitiateFader.load())
                        threadManager.threadVars.bInitiateFader.store(false);
                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_LOADING)))
                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_LOADING), 0, 0, iOrigWidth, iOrigHeight);
                    else
                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_LOADING, 0, 0, iOrigWidth, iOrigHeight);
                }
            }

            break;
        }

        case SceneType::SCENE_GAMEPLAY:
            if (!threadManager.threadVars.bLoaderTaskFinished.load())
            {
                if (m_d2dTextures[int(BlitObj2DIndexType::IMG_LOADING)]) {
                    // See the matching comment in the SCENE_GAMETITLE case above.
                    if (threadManager.threadVars.bInitiateFader.load())
                        threadManager.threadVars.bInitiateFader.store(false);
                    if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_LOADING)))
                        fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_LOADING), 0, 0, iOrigWidth, iOrigHeight);
                    else
                        Blit2DObjectToSize(BlitObj2DIndexType::IMG_LOADING, 0, 0, iOrigWidth, iOrigHeight);
                }
            }

            break;

        #if defined(_DEBUG)
        case SceneType::SCENE_EXPERIMENT:
        {
            if (threadManager.threadVars.bLoaderTaskFinished.load())
            {
                // Black background — render tunnel dots on top
                if (fxManager.tunnelID > 0)
                    fxManager.RenderFX(fxManager.tunnelID, m_d3dContext.Get(), myCamera.GetViewMatrix());
            }
            break;
        }
        #endif

        default:
            break;
    }

    try
    {
        HRESULT hr = m_d2dRenderTarget->EndDraw();
        if (FAILED(hr))
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RenderBackgroundImage] EndDraw failed (0x%08X)", hr);
        }
    }
    catch (const std::exception& e)
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[RenderBackgroundImage] EndDraw exception: %hs", e.what());
    }
} // End of RenderBackgroundImage()

#pragma warning(pop)

#endif
