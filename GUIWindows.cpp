
#include "Includes.h"
#include "FXManager.h"

// Our required Classes to create the GUI windows
#include "ThreadManager.h"
#include "SoundManager.h"
#include "GUIManager.h"
#include "WinSystem.h"
#include "Debug.h"
#include "SceneManager.h"
#include "GamePlayer.h"
#include "Configuration.h"
#include "ScreenRecorder.h"
#include "RecordingGate.h"

extern Vector2 myMouseCoords;
extern SoundManager soundManager;
extern GamePlayer gamePlayer;
extern PlayerInfo playerInfo[MAX_PLAYERS]; // Player Info Array
extern ScreenRecorder screenRecorder;      // Manual session recorder (main.cpp); gameplayRecorder via ScreenRecorder.h
extern std::atomic<bool> bRecordingToggleRequested; // Set by HOME key / menu; consumed by the main loop (main.cpp)

extern void StopMusicPlayback();
extern WindowMetrics winMetrics;
extern FXManager fxManager;

// Known Window Names — extern so main.cpp and other TUs can share these via extern declarations.
extern const std::string DIFFICULTY_WINDOW_NAME    = "DifficultyWindow";
extern const std::string GameMenu_WindowName       = "GameMenuWindow";
extern const std::string GAMEPLAYTYPES_WINDOW_NAME = "GamePlayTypes";
extern const std::string QUIT_CONFIRM_WINDOW_NAME  = "QuitConfirmDialog";

// Forward declaration of the renderer's scene switch function, 
// which is called by the experimental button in the game menu to 
// launch or demo demo scene when required.
extern ThreadManager threadManager;
extern SceneManager scene;
extern Debug debug;
extern Configuration config;
extern std::shared_ptr<Renderer> renderer;

#if defined(_WIN32) || defined(_WIN64)
    extern HWND hwnd;  // main window handle — PostMessage(hwnd, WM_CLOSE) reaches WndProc on the main thread
#endif

extern void SwitchToGameIntro();
extern void StartGame();

void GUIManager::CreateAlertWindow(const std::wstring& message) {
    const std::string WINDOW_NAME = "AlertWindow";

    // Create the Alert Window using existing CreateMyWindow function
    CreateMyWindow(
        WINDOW_NAME,                                        // Window name
        GUIWindowType::Alert,                               // Window type (Alert)
        Vector2(200, 150),                                  // Position (x, y)
        Vector2(400, 300),                                  // Size (width, height)
        MyColor(120, 0, 0, 0),                              // Background color (very dark red)
        int(BlitObj2DIndexType::IMG_WINFRAME1)              // Background texture ID
    );

    // Get the created window with proper error checking
    std::shared_ptr<GUIWindow> alertWindow = GetWindow(WINDOW_NAME);
    if (!alertWindow) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateAlertWindow - Failed to create alert window");
        return;
    }

    // Hide during setup — same race guard as CreateConfigWindow.
    alertWindow->isVisible = false;

    // Add Title Bar control with corrected lambda handlers
    GUIControl titleBar; // Use stack-allocated control instead of shared_ptr to avoid circular references
    titleBar.type = GUIControlType::TitleBar;
    titleBar.position = Vector2(alertWindow->position.x, alertWindow->position.y);
    titleBar.size = Vector2(alertWindow->size.x - (CLOSEWINBUTTON_SIZE + 6), TITLEBAR_HEIGHT);
    titleBar.bgColor = MyColor(0, 0, 0, 255);
    titleBar.txtColor = MyColor(255, 255, 0, 255);
    titleBar.bgTextureId = int(BlitObj2DIndexType::IMG_TITLEBAR1);
    titleBar.bgTextureHoverId = int(BlitObj2DIndexType::IMG_TITLEBAR1HL);
    titleBar.label = L"Alert Status!";
    titleBar.lblFontSize = 18.0f;
    titleBar.isVisible = true;

    // Fixed lambda handlers using weak_ptr to prevent circular references
    std::weak_ptr<GUIWindow> weakAlertWindow = alertWindow;

    titleBar.onMouseBtnDown = [weakAlertWindow]() 
    {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakAlertWindow.lock()) 
        {
            if (!window->bWindowDestroy) {
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"CreateAlertWindow - TitleBar mouse down detected");
                // Set dragging state safely
                window->isDragging = true;
            }
        }
    }; // End of mouse down handler

    titleBar.onMouseBtnUp = [weakAlertWindow]() 
    {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakAlertWindow.lock()) {
            if (!window->bWindowDestroy) {
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"CreateAlertWindow - TitleBar mouse up detected");
                // Clear dragging state safely
                window->isDragging = false;
            }
        }
    }; // End of mouse up handler

    titleBar.onMouseMove = [weakAlertWindow]() 
    {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakAlertWindow.lock()) {
            if (!window->bWindowDestroy) {
                // Handle dragging logic here if needed
            }
        }
    }; // End of mouse move handler

    // Add the control to the window
    alertWindow->AddControl(titleBar);

    // Set the content text for the window
    alertWindow->contentText = message;

    // Add Text Area control for displaying message content
    GUIControl textArea;
    textArea.type = GUIControlType::TextArea;
    textArea.position = Vector2(alertWindow->position.x + 6, alertWindow->position.y + (titleBar.size.y + 6));
    textArea.size = Vector2(alertWindow->size.x - 6 - (SCROLLBAR_WIDTH - 2), alertWindow->size.y - 74);
    textArea.lblFontSize = 14.0f;
    textArea.bgColor = MyColor(60, 0, 0, 255);
    textArea.txtColor = MyColor(0, 175, 255, 255);
    textArea.bgTextureId = int(BlitObj2DIndexType::IMG_BEVEL1);
    textArea.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BEVEL1);
    textArea.isVisible = true;
    alertWindow->AddControl(textArea);

    // Add Okay Button control with fixed lambda handler
    GUIControl okayButton;
    okayButton.type = GUIControlType::Button;
    okayButton.position = Vector2(alertWindow->position.x + (140 - winMetrics.borderWidth),
        (alertWindow->position.y + alertWindow->size.y) - 35);
    okayButton.size = Vector2(BUTTON_WIDTH, 30);
    okayButton.bgColor = MyColor(0, 0, 0, 255);
    okayButton.txtColor = MyColor(0, 80, 255, 255);
    okayButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    okayButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    okayButton.label = L"Ok";
    okayButton.lblFontSize = 16.0f;
    okayButton.isVisible = true;

    // Fixed lambda handler using weak reference to GUIManager
    okayButton.onMouseBtnDown = [this, windowName = std::string(WINDOW_NAME)]() 
    {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateAlertWindow - Okay button clicked");

            // Play sound effect safely
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

            // Remove window safely
            RemoveWindow(windowName);
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateAlertWindow - Exception in okay button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    }; // End of mouse down handler
    alertWindow->AddControl(okayButton);

    // Add Close Button control with fixed lambda handler
    GUIControl btnClose;
    btnClose.type = GUIControlType::Button;
    btnClose.position = Vector2((alertWindow->position.x + alertWindow->size.x) - (CLOSEWINBUTTON_SIZE + 4),
        alertWindow->position.y + 4);
    btnClose.size = Vector2(CLOSEWINBUTTON_SIZE, CLOSEWINBUTTON_SIZE);
    btnClose.bgColor = MyColor(120, 0, 0, 255);
    btnClose.txtColor = MyColor(80, 0, 0, 255);
    btnClose.bgTextureId = int(BlitObj2DIndexType::IMG_BTNCLOSEUP1);
    btnClose.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BTNCLOSEUP1);
    btnClose.label = L"";
    btnClose.lblFontSize = 8.0f;
    btnClose.isVisible = true;

    // Fixed lambda handler for close button
    btnClose.onMouseBtnDown = [this, windowName = std::string(WINDOW_NAME)]()
    {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateAlertWindow - Close button clicked");

            // Play sound effect safely
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

            // Remove window safely
            RemoveWindow(windowName);
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateAlertWindow - Exception in close button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    }; // End of mouse down handler
    
    alertWindow->AddControl(btnClose);

    // All controls added — safe to make visible now.
    alertWindow->isVisible = true;
}

// Recording menu entry state (METAL_DESIGN.md §8, 2 Dec 2026) — the label is a
// function of live state, never a fixed string.  Used at menu build and by
// GUIManager::RefreshGameMenuRecordingButton() whenever recording state changes.
//   recording                -> STOP RECORDING
//   idle, 60 fps gate clear  -> START RECORDING
//   idle, gate blocking      -> RECORDING OFF — BELOW 60 FPS (greyed/disabled;
//                              the reason is in the label, never a silent no-op)
// Source of truth: config.myConfig.enableRecording is the persisted master
// enable (button is not created at all when OFF); IsRecording() is the runtime
// truth; RecordingGate::CanStartRecording() is the live gate state.  A gate trip
// changes runtime state only and never writes the config.
// NOTE: the em-dash is written as \u2014 so the literal is identical on every
// compiler regardless of the source file's encoding (MSVC without /utf-8).
static void RecordingButtonState(std::wstring& label, bool& disabled)
{
    if (screenRecorder.IsRecording())                   // the manual recorder only: the automatic high-score archive (gameplayRecorder) is not this button's
    {
        label    = L"STOP RECORDING";
        disabled = false;
    }
    else if (RecordingGate::CanStartRecording())
    {
        label    = L"START RECORDING";
        disabled = false;
    }
    else
    {
        label    = L"RECORDING OFF \u2014 BELOW 60 FPS";
        disabled = true;
    }
}

void GUIManager::CreateGameMenuWindow(const std::wstring& message) {
    // Use debug output to log function entry
    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Creating game menu window with message: %s", message.c_str());

    // Validate DX11 renderer before proceeding
    if (!renderer) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - DX11 renderer is null, cannot create window");
        return;
    }

    // Create the Game Menu Window with proper error checking
    CreateMyWindow(
        GameMenu_WindowName,                                                        // Window name
        GUIWindowType::Dialog,                                              // Window type (Dialog)
        Vector2(renderer->iOrigWidth - GAMEMENU_WINDOW_WIDTH, 0),           // Position (x, y) - right side of screen
        Vector2(GAMEMENU_WINDOW_WIDTH, renderer->iOrigHeight),              // Size (width, height) - full height
        MyColor(0, 0, 0, 0),                                                // Background color (transparent — controls provide all visual substance)
        int(BlitObj2DIndexType::NONE)                                       // No background texture ID
    );

    // Log successful window creation with dimensions
    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"CreateGameMenuWindow - Window created at position (%d, %d) with size (%d, %d)",
        renderer->iOrigWidth - static_cast<int>(GAMEMENU_WINDOW_WIDTH), 0, static_cast<int>(GAMEMENU_WINDOW_WIDTH), renderer->iOrigHeight);

    // Get the created window with proper error checking
    std::shared_ptr<GUIWindow> gameMenuWindow = GetWindow(GameMenu_WindowName);
    if (!gameMenuWindow) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Failed to create game menu window");
        return;
    }

    // Hide during setup — same race guard as CreateConfigWindow.
    gameMenuWindow->isVisible = false;

    // Create weak reference to prevent circular references in lambda handlers
    std::weak_ptr<GUIWindow> weakGameMenuWindow = gameMenuWindow;

    // Add Title Bar control with corrected implementation
    GUIControl titleBar; // Use stack-allocated control to avoid circular references
    titleBar.type = GUIControlType::TitleBar;
    titleBar.position = Vector2(gameMenuWindow->position.x, gameMenuWindow->position.y);                    // Position at top of window
    titleBar.size = Vector2(gameMenuWindow->size.x, 40);                                                    // Height of 40 pixels
    titleBar.bgColor = MyColor(0, 0, 0, 255);                                                               // Black background
    titleBar.txtColor = MyColor(255, 255, 0, 255);                                                          // Yellow text
    titleBar.bgTextureId = int(BlitObj2DIndexType::IMG_TITLEBAR2);                                          // Background texture
    titleBar.bgTextureHoverId = int(BlitObj2DIndexType::IMG_TITLEBAR2);                                     // Hover texture (same as background)
    titleBar.label = L"";                                                                                   // Empty title text
    titleBar.lblFontSize = 18.0f;                                                                           // Font size for title
    titleBar.isVisible = true;                                                                              // Make control visible

    // Note: Title bar for dialog windows typically doesn't need drag functionality
    // Add the title bar control to the window
    gameMenuWindow->AddControl(titleBar);

    // Add Configuration Button control with fixed lambda handlers
    GUIControl configButton;
    configButton.type = GUIControlType::Button;
    configButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 55);       // Position inside the window
    configButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                  // Size of the button
    configButton.bgColor = MyColor(0, 0, 0, 255);                                                            // Black background
    configButton.txtColor = MyColor(255, 255, 0, 255);                                                       // Yellow text color
    configButton.useShadowedText = true;                                                                     // Enable text shadowing
    configButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                       // Button up texture
    configButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                // Button hover texture
    configButton.label = L"CONFIGURATION";                                                             // Button label text

    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        configButton.lblFontSize = 13.0f;
        configButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        configButton.lblFontSize = 16.0f;
        configButton.bold = true;
    #else
        configButton.lblFontSize = 16.0f;
    #endif

    configButton.isVisible = true;                                                                           // Make button visible

    // Fixed onMouseOver handler using weak reference
    configButton.onMouseOver = [weakGameMenuWindow]() 
    {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakGameMenuWindow.lock()) {
            if (!window->bWindowDestroy) {

                // Create outline effect for button hover (commented out FX manager call as per original code)
                // Vector2 pos = configButton.position;
                // Vector2 size = configButton.size;
                // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 0.7f);
                // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
            }
        }
    }; // End of mouse over handler

    // Open the config window on mouse button release (standard click-complete convention)
    configButton.onMouseBtnUp = [this]() 
    {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Configuration button released, opening config window");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            CreateConfigWindow();
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in configuration button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    }; // End of mouse button up handler
    
    // Add the configuration button control to the window
    gameMenuWindow->AddControl(configButton);

    // Add Game Play Button control with fixed lambda handlers
    GUIControl gameplayButton;
    gameplayButton.type = GUIControlType::Button;
    gameplayButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 100);       // Position below configuration button
    gameplayButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                   // Same size as other buttons
    gameplayButton.bgColor = MyColor(0, 0, 0, 255);                                                             // Black background
    gameplayButton.txtColor = MyColor(255, 255, 0, 255);                                                        // Yellow text color
    gameplayButton.useShadowedText = true;                                                                      // Enable text shadowing
    gameplayButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                        // Button up texture
    gameplayButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                 // Button hover texture
    gameplayButton.label = L"GAME PLAY";
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        gameplayButton.lblFontSize = 13.0f;
        gameplayButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        gameplayButton.lblFontSize = 16.0f;
        gameplayButton.bold = true;
    #else
        gameplayButton.lblFontSize = 16.0f;
    #endif
    gameplayButton.isVisible = true;                                                                            // Make button visible

    // Fixed onMouseOver handler using weak reference
    gameplayButton.onMouseOver = [weakGameMenuWindow]() 
    {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakGameMenuWindow.lock()) {
            if (!window->bWindowDestroy) {

                // Create outline effect for button hover (commented out FX manager call as per original code)
                // Vector2 pos = gameplayButton.position;
                // Vector2 size = gameplayButton.size;
                // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 1.0f);
                // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
            }
        }
    }; // End of mouse over handler

    // Fixed onMouseBtnDown handler using proper error handling
    gameplayButton.onMouseBtnDown = [this, windowName = std::string(GameMenu_WindowName)]() 
    {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Game Play button clicked");

            // Play sound effect safely
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

            // Fade out GameMenu, then create and fade in DifficultyWindow
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName]() {
                    RemoveWindow(windowName);
                    CreateDifficultyWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, "DifficultyWindow");
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in gameplay button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    }; // End of mouse down handler

    // Add the gameplay button control to the window
    gameMenuWindow->AddControl(gameplayButton);

    // Add Recording Button control (METAL_DESIGN.md §8, 2 Dec 2026) — new shared
    // menu entry in the empty slot at y+145, between GAME PLAY (y+100) and
    // HIGH SCORES (y+190).  Same button pattern as its neighbours
    // (GAMEMENU_BUTTON_WIDTH, 30 px, same textures, same per-renderer
    // font-size branches).  Created only when the recording master enable is
    // ON (config OFF -> the entry is hidden, not shown disabled).
    // The label is computed from live state at build time (see
    // RecordingButtonState above) and refreshed by
    // RefreshGameMenuRecordingButton() whenever recording state changes.
    // The handler does what HOME does: it only sets bRecordingToggleRequested
    // and the main loop performs the start/stop — heavy encoder
    // initialisation stays out of the input handler.
    if (!RecordingGate::kMobileRecordingLimits || config.myConfig.enableRecording)       // computers always show it; the switch is mobile / Apple only
    {
        GUIControl recButton;
        recButton.type = GUIControlType::Button;
        recButton.id = "gameMenuRecToggle";   // looked up by RefreshGameMenuRecordingButton()
        recButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 145);
        recButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                   // Same size as other buttons
        recButton.bgColor = MyColor(0, 0, 0, 255);                                                             // Black background
        recButton.txtColor = MyColor(255, 255, 0, 255);                                                        // Yellow text color
        recButton.useShadowedText = true;                                                                      // Enable text shadowing
        recButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                        // Button up texture
        recButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                 // Button hover texture
        {
            std::wstring recLabel;
            bool recDisabled = false;
            RecordingButtonState(recLabel, recDisabled);
            recButton.label = recLabel;
            recButton.isDisabled = recDisabled;   // Button honours isDisabled (greyed + ignores clicks) — see GUIManager.cpp
        }
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        recButton.lblFontSize = 13.0f;
        recButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        recButton.lblFontSize = 16.0f;
        recButton.bold = true;
    #else
        recButton.lblFontSize = 16.0f;
    #endif
        recButton.isVisible = true;                                                                            // Make button visible

        // Fixed onMouseOver handler using weak reference
        recButton.onMouseOver = [weakGameMenuWindow]()
        {
            // Use weak_ptr to avoid circular references and check validity
            if (auto window = weakGameMenuWindow.lock()) {
                if (!window->bWindowDestroy) {

                    // Create outline effect for button hover (commented out FX manager call as per original code)
                    // Vector2 pos = recButton.position;
                    // Vector2 size = recButton.size;
                    // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 0.7f);
                    // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
                }
            }
        }; // End of mouse over handler

        // Request the recording toggle on mouse button release (standard click-complete convention).
        // The main loop validates config + 60 fps gate before starting; a stop always goes through.
        recButton.onMouseBtnUp = []()
        {
            try {
                debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Recording button released, requesting toggle");
                soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                bRecordingToggleRequested.store(true);
            }
            catch (const std::exception& e) {
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in recording button handler: %s",
                    std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
            }
        }; // End of mouse button up handler

        // Add the recording button control to the window
        gameMenuWindow->AddControl(recButton);
    }

    // Add Hi-Scores Table Button control with fixed lambda handlers
    GUIControl hiscoresButton;
    hiscoresButton.type = GUIControlType::Button;
    hiscoresButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 190);       // Position below profile button
    hiscoresButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                   // Same size as other buttons
    hiscoresButton.bgColor = MyColor(0, 0, 0, 255);                                                             // Black background
    hiscoresButton.txtColor = MyColor(255, 255, 0, 255);                                                        // Yellow text color
    hiscoresButton.useShadowedText = true;                                                                      // Enable text shadowing
    hiscoresButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                        // Button up texture
    hiscoresButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                 // Button hover texture
    hiscoresButton.label = L"HIGH SCORES";                                                               // Button label text
    
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        hiscoresButton.lblFontSize = 13.0f;
        hiscoresButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        hiscoresButton.lblFontSize = 16.0f;
        hiscoresButton.bold = true;
    #else
        hiscoresButton.lblFontSize = 16.0f;
    #endif
    hiscoresButton.isVisible = true;                                                                            // Make button visible

    // Fixed onMouseOver handler using weak reference
    hiscoresButton.onMouseOver = [weakGameMenuWindow]() {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakGameMenuWindow.lock()) {
            if (!window->bWindowDestroy) {

                // Create outline effect for button hover (commented out FX manager call as per original code)
                // Vector2 pos = hiscoresButton.position;
                // Vector2 size = hiscoresButton.size;
                // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 1.0f);
                // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
            }
        }
    };

    // Fixed onMouseBtnDown handler using proper error handling
    hiscoresButton.onMouseBtnDown = [this]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - High Scores button clicked");

            // Play sound effect safely
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

            // TODO: Add high scores window creation or scene transition logic here
            // Note: Original code was commented out, keeping window open as intended

        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in high scores button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };

    // Add the high scores button control to the window
    gameMenuWindow->AddControl(hiscoresButton);

    // Add Credits Button control with fixed lambda handlers
    GUIControl creditsButton;
    creditsButton.type = GUIControlType::Button;
    creditsButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 235);       // Position below high scores button
    creditsButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                   // Same size as other buttons
    creditsButton.bgColor = MyColor(0, 0, 0, 255);                                                             // Black background
    creditsButton.txtColor = MyColor(255, 255, 0, 255);                                                        // Yellow text color
    creditsButton.useShadowedText = true;                                                                      // Enable text shadowing
    creditsButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                        // Button up texture
    creditsButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                 // Button hover texture
    creditsButton.label = L"SHOW CREDITS";                                                                 // Button label text
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        creditsButton.lblFontSize = 13.0f;
        creditsButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        creditsButton.lblFontSize = 16.0f;
        creditsButton.bold = true;
    #else
        creditsButton.lblFontSize = 16.0f;
    #endif
    creditsButton.isVisible = true;                                                                            // Make button visible

    // Fixed onMouseOver handler using weak reference
    creditsButton.onMouseOver = [weakGameMenuWindow]() {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakGameMenuWindow.lock()) {
            if (!window->bWindowDestroy) {

                // Create outline effect for button hover (commented out FX manager call as per original code)
                // Vector2 pos = creditsButton.position;
                // Vector2 size = creditsButton.size;
                // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 1.0f);
                // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
            }
        }
        };

    // Fixed onMouseBtnDown handler using proper error handling
    creditsButton.onMouseBtnDown = [this]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Credits button clicked");

            // Play sound effect safely
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

            // TODO: Add credits window creation or scene transition logic here
            // Note: Original code was commented out, keeping window open as intended

        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in credits button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
        };

    // Add the credits button control to the window
    gameMenuWindow->AddControl(creditsButton);

    // Add Quit Button control with fixed lambda handlers
    GUIControl quitButton;
    quitButton.type = GUIControlType::Button;
    quitButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 280);       // Position below credits button
    quitButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);                                                   // Same size as other buttons
    quitButton.bgColor = MyColor(0, 0, 0, 255);                                                             // Black background
    quitButton.txtColor = MyColor(255, 255, 0, 255);                                                        // Yellow text color
    quitButton.useShadowedText = true;                                                                      // Enable text shadowing
    quitButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                        // Button up texture
    quitButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);                                 // Button hover texture
    quitButton.label = L"QUIT TO DESKTOP";                                                              // Button label text
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        quitButton.lblFontSize = 13.0f;
        quitButton.bold = true;
    #elif defined(__USE_DIRECTX_12__)
        quitButton.lblFontSize = 16.0f;
        quitButton.bold = true;
    #else
        quitButton.lblFontSize = 16.0f;
    #endif
    quitButton.isVisible = true;                                                                            // Make button visible

    // Fixed onMouseOver handler using weak reference
    quitButton.onMouseOver = [weakGameMenuWindow]() {
        // Use weak_ptr to avoid circular references and check validity
        if (auto window = weakGameMenuWindow.lock()) {
            if (!window->bWindowDestroy) {
                // Create outline effect for button hover (commented out FX manager call as per original code)
                // Vector2 pos = quitButton.position;
                // Vector2 size = quitButton.size;
                // XMFLOAT4 yellow(1.0f, 1.0f, 0.0f, 1.0f);
                // fxManager.CreateOutlineFX(yellow, pos, size, 1, true, 7, 5);
            }
        }
    };

    // Quit button: fade in the quit confirmation dialog instead of shutting
    // down immediately. The dialog's OK button performs the actual fade-to-black
    // shutdown sequence; CANCEL returns to the game menu.
    quitButton.onMouseBtnDown = [this]()
    {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Quit button clicked, showing quit confirmation dialog");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            CreateQuitConfirmDialog();
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_CRITICAL, L"CreateGameMenuWindow - Exception in quit button handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };

    // Add the quit button control to the window
    gameMenuWindow->AddControl(quitButton);

    // This is the Experimental button used only on debug builds
    // so that users can prepare and test certain effects or scenes that 
    // aren't ready for release or general use yet, without the need for 
    // a separate debug menu or command console.
    #if defined(_DEBUG)
        // Experimental button — DEBUG builds only; launches WarpDotTunnel demo
        GUIControl experimentalButton;
        experimentalButton.type = GUIControlType::Button;
        experimentalButton.position = Vector2(gameMenuWindow->position.x + 25, gameMenuWindow->position.y + 325);
        experimentalButton.size = Vector2(GAMEMENU_BUTTON_WIDTH, 30);
        experimentalButton.bgColor = MyColor(0, 0, 0, 255);
        experimentalButton.txtColor = MyColor(255, 128, 0, 255);                                                       // Orange text — visually distinct from release buttons
        experimentalButton.useShadowedText = true;
        experimentalButton.bgTextureId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
        experimentalButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
        experimentalButton.label = L"** EXPERIMENTAL **";
        #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
            experimentalButton.lblFontSize = 13.0f;
            experimentalButton.bold = true;
        #elif defined(__USE_DIRECTX_12__)
            experimentalButton.lblFontSize = 16.0f;
            experimentalButton.bold = true;
        #else
            experimentalButton.lblFontSize = 16.0f;
        #endif

        experimentalButton.isVisible = true;

        experimentalButton.onMouseBtnDown = [this, windowName = std::string(GameMenu_WindowName)]() 
        {
            // The experimental button OnMouseBtnDown handler performs a quick fade to black, then hands 
            // off to the loader thread to launch the WarpDotTunnel scene.
            try {
                debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Experimental button clicked, launching WarpDotTunnel");

                soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);

                fxManager.FadeToBlack(2.0f, 0.06f);

                // This callback runs on the main thread (via HandleAllInput), so we CAN
                // sleep here. The separate render thread advances the fade independently.
                int fadeTimeout = 0;
                const int MAX_FADE_TIMEOUT = 300;
                while (fxManager.IsFadeActive() && fadeTimeout < MAX_FADE_TIMEOUT) {
                    Sleep(10);
                    fadeTimeout++;
                }

                // Screen is now black — stop the starfield immediately so it doesn't
                // flicker visible between the FadeOut completing and the loader thread
                // calling SaveAndSuspendFXForScene().
                fxManager.StopStarfield();

                // Close the game menu window to reveal the black screen behind it, and prevent it 
                // from visually interfering with the demo's own UI elements (like the movie playback progress bar).
                RemoveWindow(windowName);

                // Screen is black — hand off to the loader thread which owns all
                // scene initialisation (SaveAndSuspendFXForScene + Init3DWarpDOTTunnel
                // + FadeToImage are all called from SCENE_EXPERIMENT in IOLoaderThread.cpp).
                scene.SetGotoScene(SCENE_EXPERIMENT);
                scene.InitiateScene();
                scene.SetGotoScene(SCENE_NONE);
                // Start the loader thread's scene setup, which will eventually call SaveAndSuspendFXForScene()
                renderer->ResumeLoader();
            }
            catch (const std::exception& e) 
            {
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGameMenuWindow - Exception in experimental button handler: %s",
                    std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
            }
        };
        // Add button to window
        gameMenuWindow->AddControl(experimentalButton);
    #endif

    // All controls added — safe to make visible now.
    gameMenuWindow->isVisible = true;

    // Log successful completion of game menu window creation
    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGameMenuWindow - Game menu window created successfully with %d controls",
        static_cast<int>(gameMenuWindow->controls.size()));
}

void GUIManager::RefreshGameMenuRecordingButton()
{
    // Recompute the Game Menu recording entry's label / disabled state from
    // live state (METAL_DESIGN.md §8).  Called from the main loop after a
    // HOME / menu toggle is consumed and after a 60 fps gate stop on the
    // render thread — always on the main thread, the same thread that owns
    // all other GUI mutation (button handlers, HandleAllInput), never on
    // the render thread.  No-op when the menu is not open, or when recording
    // is disabled in config (the button was never created).
    std::shared_ptr<GUIWindow> gameMenuWindow = GetWindow(GameMenu_WindowName);
    if (!gameMenuWindow) return;
    for (auto& c : gameMenuWindow->controls)
    {
        if (c.id == "gameMenuRecToggle")
        {
            std::wstring label;
            bool disabled = false;
            RecordingButtonState(label, disabled);
            c.label      = label;
            c.isDisabled = disabled;
            break;
        }
    }
}

//-------------------------------------------------------------------------------------------------
// CreateDifficultyWindow — full-height side panel matching the GameMenu style.
// Buttons are centred horizontally and vertically within the content area.
// Call: guiManager.CreateDifficultyWindow();
//-------------------------------------------------------------------------------------------------
void GUIManager::CreateDifficultyWindow() {
    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Creating difficulty selection window");

    if (!renderer) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - renderer is null, cannot create window");
        return;
    }

    // Create window — same position and dimensions as GameMenuWindow
    CreateMyWindow(
        DIFFICULTY_WINDOW_NAME,                                                        // Window name
        GUIWindowType::Dialog,                                              // Dialog type (no close chrome)
        Vector2(renderer->iOrigWidth - GAMEMENU_WINDOW_WIDTH, 0),          // Right-side panel, full height
        Vector2(GAMEMENU_WINDOW_WIDTH, renderer->iOrigHeight),             // Full screen height
        MyColor(0, 0, 0, 0),                                               // Transparent background — textures supply visuals
        int(BlitObj2DIndexType::NONE)                                       // No background texture
    );

    std::shared_ptr<GUIWindow> diffWindow = GetWindow(DIFFICULTY_WINDOW_NAME);
    if (!diffWindow) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Failed to retrieve window after creation");
        return;
    }

    // Hide during setup: the render thread snapshots windows every frame and
    // could pick up this window before AddControl finishes, causing a data race
    // on the controls vector (reallocation while iterating → dangling iterator).
    // Mirror the pattern used in CreateConfigWindow.
    diffWindow->isVisible = false;

    std::weak_ptr<GUIWindow> weakDiffWindow = diffWindow;

    // Title bar — identical graphics and height to GameMenuWindow
    GUIControl titleBar;
    titleBar.type             = GUIControlType::TitleBar;
    titleBar.position         = Vector2(diffWindow->position.x, diffWindow->position.y);
    titleBar.size             = Vector2(diffWindow->size.x, 40);
    titleBar.bgColor          = MyColor(0, 0, 0, 255);
    titleBar.txtColor         = MyColor(255, 255, 0, 255);
    titleBar.bgTextureId      = int(BlitObj2DIndexType::IMG_TITLEBAR2);
    titleBar.bgTextureHoverId = int(BlitObj2DIndexType::IMG_TITLEBAR2);
    titleBar.label            = L"";
    titleBar.lblFontSize      = 18.0f;
    titleBar.isVisible        = true;
    diffWindow->AddControl(titleBar);

    // --- Vertical and horizontal centering for the 5-button cluster ---
    // Cluster total height: 5 buttons × 30px + 4 gaps × 15px = 210px
    const float btnH        = 30.0f;
    const float btnGap      = 15.0f;
    const float startY      = diffWindow->position.y + 55.0f;                                                              // 55px from window top, matching the GameMenu button start position
    const float startX      = diffWindow->position.x + (GAMEMENU_WINDOW_WIDTH - GAMEMENU_BUTTON_WIDTH) * 0.5f;             // Horizontal centre in window (25px)

    // ---------- Button 1 — Easy ----------
    GUIControl easyButton;
    easyButton.type             = GUIControlType::Button;
    easyButton.position         = Vector2(startX, startY);
    easyButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    easyButton.bgColor          = MyColor(0, 0, 0, 255);
    easyButton.txtColor         = MyColor(255, 255, 0, 255);
    easyButton.useShadowedText  = true;
    easyButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    easyButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    easyButton.label            = L"EASY";
    easyButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        easyButton.lblFontSize  = 13.0f;
    #else
        easyButton.lblFontSize  = 16.0f;
    #endif
    easyButton.isVisible = true;

    easyButton.onMouseOver = [weakDiffWindow]() {
        if (auto window = weakDiffWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    easyButton.onMouseBtnDown = [this, windowName = std::string(DIFFICULTY_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Easy selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            PlayerInfo player;
            player.Difficulty  = DifficultyLevel::DIFFICULTY_EASY;
            player.lives       = 5;
            player.isActive    = true;
            player.isDead      = false;
            player.score       = 0;
            player.health      = 100;
            player.maxHealth   = 100;
            player.armour      = 100;
            player.maxArmour   = 100;
            player.shield      = 100;
            player.maxShield   = 100;
            gamePlayer.InitPlayer(PLAYER_1, player);
            // Fade out GameMenu, then create and fade in GamePlayTypes
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName, gptName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
                    RemoveWindow(windowName);
                    CreateGamePlayTypesWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, gptName);
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Exception in Easy handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    diffWindow->AddControl(easyButton);

    // ---------- Button 2 — Normal ----------
    GUIControl normalButton;
    normalButton.type             = GUIControlType::Button;
    normalButton.position         = Vector2(startX, startY + (btnH + btnGap));
    normalButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    normalButton.bgColor          = MyColor(0, 0, 0, 255);
    normalButton.txtColor         = MyColor(255, 255, 0, 255);
    normalButton.useShadowedText  = true;
    normalButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    normalButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    normalButton.label            = L"NORMAL";
    normalButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        normalButton.lblFontSize  = 13.0f;
    #else
        normalButton.lblFontSize  = 16.0f;
    #endif
    normalButton.isVisible = true;

    normalButton.onMouseOver = [weakDiffWindow]() {
        if (auto window = weakDiffWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    normalButton.onMouseBtnDown = [this, windowName = std::string(DIFFICULTY_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Normal selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            PlayerInfo player;
            player.Difficulty  = DifficultyLevel::DIFFICULTY_NORMAL;
            player.lives       = 5;
            player.isActive    = true;
            player.isDead      = false;
            player.score       = 0;
            player.health      = 100;
            player.maxHealth   = 100;
            player.armour      = 100;
            player.maxArmour   = 100;
            player.shield      = 100;
            player.maxShield   = 100;
            gamePlayer.InitPlayer(PLAYER_1, player);
            // Fade out GameMenu, then create and fade in GamePlayTypes
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName, gptName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
                    RemoveWindow(windowName);
                    CreateGamePlayTypesWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, gptName);
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Exception in Normal handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    diffWindow->AddControl(normalButton);

    // ---------- Button 3 — Hard ----------
    GUIControl hardButton;
    hardButton.type             = GUIControlType::Button;
    hardButton.position         = Vector2(startX, startY + 2.0f * (btnH + btnGap));
    hardButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    hardButton.bgColor          = MyColor(0, 0, 0, 255);
    hardButton.txtColor         = MyColor(255, 255, 0, 255);
    hardButton.useShadowedText  = true;
    hardButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    hardButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    hardButton.label            = L"HARD";
    hardButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        hardButton.lblFontSize  = 13.0f;
    #else
        hardButton.lblFontSize  = 16.0f;
    #endif
    hardButton.isVisible = true;

    hardButton.onMouseOver = [weakDiffWindow]() {
        if (auto window = weakDiffWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    hardButton.onMouseBtnDown = [this, windowName = std::string(DIFFICULTY_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Hard selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            PlayerInfo player;
            player.Difficulty  = DifficultyLevel::DIFFICULTY_HARD;
            player.lives       = 3;
            player.isActive    = true;
            player.isDead      = false;
            player.score       = 0;
            player.health      = 75;
            player.maxHealth   = 75;
            player.armour      = 75;
            player.maxArmour   = 75;
            player.shield      = 75;
            player.maxShield   = 75;
            gamePlayer.InitPlayer(PLAYER_1, player);
            // Fade out GameMenu, then create and fade in GamePlayTypes
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName, gptName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
                    RemoveWindow(windowName);
                    CreateGamePlayTypesWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, gptName);
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Exception in Hard handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    diffWindow->AddControl(hardButton);

    // ---------- Button 4 — Very Hard ----------
    GUIControl veryHardButton;
    veryHardButton.type             = GUIControlType::Button;
    veryHardButton.position         = Vector2(startX, startY + 3.0f * (btnH + btnGap));
    veryHardButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    veryHardButton.bgColor          = MyColor(0, 0, 0, 255);
    veryHardButton.txtColor         = MyColor(255, 255, 0, 255);
    veryHardButton.useShadowedText  = true;
    veryHardButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    veryHardButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    veryHardButton.label            = L"VERY HARD";
    veryHardButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        veryHardButton.lblFontSize  = 13.0f;
    #else
        veryHardButton.lblFontSize  = 16.0f;
    #endif
    veryHardButton.isVisible = true;

    veryHardButton.onMouseOver = [weakDiffWindow]() {
        if (auto window = weakDiffWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    veryHardButton.onMouseBtnDown = [this, windowName = std::string(DIFFICULTY_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Very Hard selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            PlayerInfo player;
            player.Difficulty  = DifficultyLevel::DIFFICULTY_VERYHARD;
            player.lives       = 2;
            player.isActive    = true;
            player.isDead      = false;
            player.score       = 0;
            player.health      = 50;
            player.maxHealth   = 50;
            player.armour      = 50;
            player.maxArmour   = 50;
            player.shield      = 50;
            player.maxShield   = 50;
            gamePlayer.InitPlayer(PLAYER_1, player);
            // Fade out GameMenu, then create and fade in GamePlayTypes
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName, gptName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
                    RemoveWindow(windowName);
                    CreateGamePlayTypesWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, gptName);
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Exception in Very Hard handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    diffWindow->AddControl(veryHardButton);

    // ---------- Button 5 — Mate! (Hell) ----------
    GUIControl mateButton;
    mateButton.type             = GUIControlType::Button;
    mateButton.position         = Vector2(startX, startY + 4.0f * (btnH + btnGap));
    mateButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    mateButton.bgColor          = MyColor(0, 0, 0, 255);
    mateButton.txtColor         = MyColor(255, 255, 0, 255);
    mateButton.useShadowedText  = true;
    mateButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    mateButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    mateButton.label            = L"MATE! (HELL)";
    mateButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        mateButton.lblFontSize  = 13.0f;
    #else
        mateButton.lblFontSize  = 16.0f;
    #endif
    mateButton.isVisible = true;

    mateButton.onMouseOver = [weakDiffWindow]() {
        if (auto window = weakDiffWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    mateButton.onMouseBtnDown = [this, windowName = std::string(DIFFICULTY_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Mate! (Hell) selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            PlayerInfo player;
            player.Difficulty  = DifficultyLevel::DIFFICULTY_HELL;
            player.lives       = 1;
            player.isActive    = true;
            player.isDead      = false;
            player.score       = 0;
            player.health      = 25;
            player.maxHealth   = 25;
            player.armour      = 25;
            player.maxArmour   = 25;
            player.shield      = 25;
            player.maxShield   = 25;
            gamePlayer.InitPlayer(PLAYER_1, player);
            // Fade out GameMenu, then create and fade in GamePlayTypes
            ApplyWindowFadeCallback(
                GUIWindowFadeType::FadeOut, 0.8f, windowName,
                [this, windowName, gptName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
                    RemoveWindow(windowName);
                    CreateGamePlayTypesWindow();
                    ApplyWindowFade(GUIWindowFadeType::FadeIn, 1.0f, gptName);
                }
            );
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateDifficultyWindow - Exception in Mate! handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    diffWindow->AddControl(mateButton);

    // All controls added — safe to make visible now (matches CreateConfigWindow pattern).
    diffWindow->isVisible = true;

    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateDifficultyWindow - Difficulty window created successfully with %d controls",
        static_cast<int>(diffWindow->controls.size()));
}

//-------------------------------------------------------------------------------------------------
// CreateGamePlayTypesWindow — full-height side panel matching the GameMenu style.
// Six buttons centred horizontally and vertically; Stage Select is ghosted / inactive.
// Call: guiManager.CreateGamePlayTypesWindow();
//-------------------------------------------------------------------------------------------------
void GUIManager::CreateGamePlayTypesWindow() {
    if (!renderer) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGamePlayTypesWindow - renderer is null, cannot create window");
        return;
    }

    // Create window — same position and dimensions as GameMenuWindow
    CreateMyWindow(
        GAMEPLAYTYPES_WINDOW_NAME,                                                        // Window name
        GUIWindowType::Dialog,                                              // Dialog type (no close chrome)
        Vector2(renderer->iOrigWidth - GAMEMENU_WINDOW_WIDTH, 0),          // Right-side panel, full height
        Vector2(GAMEMENU_WINDOW_WIDTH, renderer->iOrigHeight),             // Full screen height
        MyColor(0, 0, 0, 0),                                               // Transparent background
        int(BlitObj2DIndexType::NONE)                                       // No background texture
    );

    std::shared_ptr<GUIWindow> gptWindow = GetWindow(GAMEPLAYTYPES_WINDOW_NAME);
    if (!gptWindow) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGamePlayTypesWindow - Failed to retrieve window after creation");
        return;
    }

    // Hide during setup — same race guard as CreateConfigWindow / CreateDifficultyWindow.
    gptWindow->isVisible = false;

    std::weak_ptr<GUIWindow> weakGptWindow = gptWindow;

    // Title bar — identical graphics and height to GameMenuWindow
    GUIControl titleBar;
    titleBar.type             = GUIControlType::TitleBar;
    titleBar.position         = Vector2(gptWindow->position.x, gptWindow->position.y);
    titleBar.size             = Vector2(gptWindow->size.x, 40);
    titleBar.bgColor          = MyColor(0, 0, 0, 255);
    titleBar.txtColor         = MyColor(255, 255, 0, 255);
    titleBar.bgTextureId      = int(BlitObj2DIndexType::IMG_TITLEBAR2);
    titleBar.bgTextureHoverId = int(BlitObj2DIndexType::IMG_TITLEBAR2);
    titleBar.label            = L"";
    titleBar.lblFontSize      = 18.0f;
    titleBar.isVisible        = true;
    gptWindow->AddControl(titleBar);

    // --- Button layout: top-aligned, matching GameMenu/DifficultyWindow style ---
    // 7 buttons × 30px + 6 gaps × 15px = 300px total cluster height.
    // Campaign sits near the top (y+55); Arcade, Time Rush, Cockpit Mode, Random,
    // Stage Select, and 1 Life Mission are all ghosted — unlocked after Campaign completion.
    const float btnH   = 30.0f;
    const float btnGap = 15.0f;
    const float startY = gptWindow->position.y + 55.0f;                                                                    // Near top, matching GameMenu button start position
    const float startX = gptWindow->position.x + (GAMEMENU_WINDOW_WIDTH - GAMEMENU_BUTTON_WIDTH) * 0.5f;                   // Horizontal centre in window (25px)

    // ---------- Button 1 — Campaign (ACTIVE) ----------
    GUIControl campaignButton;
    campaignButton.type             = GUIControlType::Button;
    campaignButton.position         = Vector2(startX, startY);
    campaignButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    campaignButton.bgColor          = MyColor(0, 0, 0, 255);
    campaignButton.txtColor         = MyColor(255, 255, 0, 255);
    campaignButton.useShadowedText  = true;
    campaignButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    campaignButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2DOWN);
    campaignButton.label            = L"CAMPAIGN";
    campaignButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        campaignButton.lblFontSize  = 13.0f;
    #else
        campaignButton.lblFontSize  = 16.0f;
    #endif
    campaignButton.isVisible = true;

    campaignButton.onMouseOver = [weakGptWindow]() {
        if (auto window = weakGptWindow.lock()) {
            if (!window->bWindowDestroy) { }
        }
    };
    campaignButton.onMouseBtnDown = [this, windowName = std::string(GAMEPLAYTYPES_WINDOW_NAME)]() {
        try {
            debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGamePlayTypesWindow - Campaign selected");
            soundManager.PlayImmediateSFX(SFX_ID::SFX_VOICE1);
            // Set game play type to Campaign and proceed
            PlayerInfo* player = gamePlayer.GetPlayerInfo(PLAYER_1);
            player->gameMode = GameMode::MODE_CAMPAIGN;
            StartGame();
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateGamePlayTypesWindow - Exception in Campaign handler: %s",
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    };
    gptWindow->AddControl(campaignButton);

    // ---------- Button 2 — Arcade (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl arcadeButton;
    arcadeButton.type             = GUIControlType::Button;
    arcadeButton.position         = Vector2(startX, startY + 1.0f * (btnH + btnGap));
    arcadeButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    arcadeButton.bgColor          = MyColor(0, 0, 0, 255);
    arcadeButton.txtColor         = MyColor(80, 80, 80, 180);                                                               // Ghosted — grey semi-transparent text
    arcadeButton.useShadowedText  = false;                                                                                  // No shadow on ghosted buttons
    arcadeButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    arcadeButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);                                                 // No hover change
    arcadeButton.label            = L"ARCADE";
    arcadeButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        arcadeButton.lblFontSize  = 13.0f;
    #else
        arcadeButton.lblFontSize  = 16.0f;
    #endif
    arcadeButton.isVisible      = true;
    arcadeButton.isClickHandled = false;                                                                                    // Prevent input system consuming this click
    // No handlers — button is inactive until Campaign is completed
    gptWindow->AddControl(arcadeButton);

    // ---------- Button 3 — Time Rush (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl timeRushButton;
    timeRushButton.type             = GUIControlType::Button;
    timeRushButton.position         = Vector2(startX, startY + 2.0f * (btnH + btnGap));
    timeRushButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    timeRushButton.bgColor          = MyColor(0, 0, 0, 255);
    timeRushButton.txtColor         = MyColor(80, 80, 80, 180);
    timeRushButton.useShadowedText  = false;
    timeRushButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    timeRushButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    timeRushButton.label            = L"TIME RUSH";
    timeRushButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        timeRushButton.lblFontSize  = 13.0f;
    #else
        timeRushButton.lblFontSize  = 16.0f;
    #endif
    timeRushButton.isVisible      = true;
    timeRushButton.isClickHandled = false;
    gptWindow->AddControl(timeRushButton);

    // ---------- Button 4 — Cockpit Mode (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl cockpitButton;
    cockpitButton.type             = GUIControlType::Button;
    cockpitButton.position         = Vector2(startX, startY + 3.0f * (btnH + btnGap));
    cockpitButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    cockpitButton.bgColor          = MyColor(0, 0, 0, 255);
    cockpitButton.txtColor         = MyColor(80, 80, 80, 180);
    cockpitButton.useShadowedText  = false;
    cockpitButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    cockpitButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    cockpitButton.label            = L"COCKPIT MODE";
    cockpitButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        cockpitButton.lblFontSize  = 13.0f;
    #else
        cockpitButton.lblFontSize  = 16.0f;
    #endif
    cockpitButton.isVisible      = true;
    cockpitButton.isClickHandled = false;
    gptWindow->AddControl(cockpitButton);

    // ---------- Button 5 — Random (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl randomButton;
    randomButton.type             = GUIControlType::Button;
    randomButton.position         = Vector2(startX, startY + 4.0f * (btnH + btnGap));
    randomButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    randomButton.bgColor          = MyColor(0, 0, 0, 255);
    randomButton.txtColor         = MyColor(80, 80, 80, 180);
    randomButton.useShadowedText  = false;
    randomButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    randomButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    randomButton.label            = L"RANDOM";
    randomButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        randomButton.lblFontSize  = 13.0f;
    #else
        randomButton.lblFontSize  = 16.0f;
    #endif
    randomButton.isVisible      = true;
    randomButton.isClickHandled = false;
    gptWindow->AddControl(randomButton);

    // ---------- Button 6 — Stage Select (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl stageSelectButton;
    stageSelectButton.type             = GUIControlType::Button;
    stageSelectButton.position         = Vector2(startX, startY + 5.0f * (btnH + btnGap));
    stageSelectButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    stageSelectButton.bgColor          = MyColor(0, 0, 0, 255);
    stageSelectButton.txtColor         = MyColor(80, 80, 80, 180);
    stageSelectButton.useShadowedText  = false;
    stageSelectButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    stageSelectButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    stageSelectButton.label            = L"STAGE SELECT";
    stageSelectButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        stageSelectButton.lblFontSize  = 13.0f;
    #else
        stageSelectButton.lblFontSize  = 16.0f;
    #endif
    stageSelectButton.isVisible      = true;
    stageSelectButton.isClickHandled = false;
    gptWindow->AddControl(stageSelectButton);

    // ---------- Button 7 — 1 Life Mission (GHOSTED — unlocks after Campaign completion) ----------
    GUIControl lifeMissionButton;
    lifeMissionButton.type             = GUIControlType::Button;
    lifeMissionButton.position         = Vector2(startX, startY + 6.0f * (btnH + btnGap));
    lifeMissionButton.size             = Vector2(GAMEMENU_BUTTON_WIDTH, btnH);
    lifeMissionButton.bgColor          = MyColor(0, 0, 0, 255);
    lifeMissionButton.txtColor         = MyColor(80, 80, 80, 180);
    lifeMissionButton.useShadowedText  = false;
    lifeMissionButton.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    lifeMissionButton.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTON2UP);
    lifeMissionButton.label            = L"1 LIFE MISSION";
    lifeMissionButton.bold             = true;
    #if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
        lifeMissionButton.lblFontSize  = 13.0f;
    #else
        lifeMissionButton.lblFontSize  = 16.0f;
    #endif
    lifeMissionButton.isVisible      = true;
    lifeMissionButton.isClickHandled = false;
    gptWindow->AddControl(lifeMissionButton);

    // All controls added — safe to make visible now.
    gptWindow->isVisible = true;

    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateGamePlayTypesWindow - Game play types window created successfully with %d controls",
        static_cast<int>(gptWindow->controls.size()));
}

//-------------------------------------------------------------------------------------------------
// CreateQuitConfirmDialog — modal "About to Quit" confirmation window.
// ESC in SCENE_GAMETITLE now shows this instead of shutting down immediately.
// OK  : fade to black → stop music → signal render thread → PostMessage(WM_CLOSE)
// CANCEL : simply close this dialog and return to the game menu.
// This is a CPGE engine-level dialog (no PROJECT_ONLY_CODE guard).
//-------------------------------------------------------------------------------------------------
void GUIManager::CreateQuitConfirmDialog()
{
    if (!renderer) return;

    // Remove a stale copy only when it exists. RemoveWindow logs missing windows as LOG_ERROR.
    if (GetWindow(QUIT_CONFIRM_WINDOW_NAME))
        RemoveWindow(QUIT_CONFIRM_WINDOW_NAME);

    constexpr int dlgW = 520;
    constexpr int dlgH = 150;
    const int dlgX = (renderer->iOrigWidth  - dlgW) / 2;
    const int dlgY = (renderer->iOrigHeight - dlgH) / 2;

    // Chrome (semi-transparent body + magenta/purple gradient title bar) comes from the
    // QuitWindow template — see GUITemplates.h/.cpp. Only content controls are added below.
    CreateMyWindow(
        QUIT_CONFIRM_WINDOW_NAME,
        GUIWindowType::Dialog,
        Vector2(static_cast<float>(dlgX), static_cast<float>(dlgY)),
        Vector2(static_cast<float>(dlgW), static_cast<float>(dlgH)),
        MyColor(0, 0, 0, 230), // Transparency on background.
        int(BlitObj2DIndexType::NONE),
        GUIWindowTemplateType::QuitWindow,
        L"CONFIRM EXIT"
    );

    auto dlgWin = GetWindow(QUIT_CONFIRM_WINDOW_NAME);
    if (!dlgWin) return;

    dlgWin->isModal   = true;
    dlgWin->isVisible = false;

    // ---- Message text area ----
    GUIControl msgText;
    msgText.type             = GUIControlType::TextArea;
    msgText.position         = Vector2(static_cast<float>(dlgX + 14),
                                       static_cast<float>(dlgY) + TITLEBAR_HEIGHT + 10.0f);
    msgText.size             = Vector2(static_cast<float>(dlgW - 28), 38.0f);
    msgText.label            = L"You are about to Quit the Game.";
    msgText.lblFontSize      = 14.0f;
    msgText.txtColor         = MyColor(255, 255, 255, 255);
    msgText.bgColor          = MyColor(0, 0, 0, 0);
    msgText.bgTextureId      = -1;
    msgText.bgTextureHoverId = -1;
    msgText.hoverColor       = MyColor(0, 0, 0, 0);
    msgText.isVisible        = true;
    dlgWin->AddControl(msgText);

    // ---- OK button — near right → full shutdown ----
    GUIControl okBtn;
    okBtn.type             = GUIControlType::Button;
    okBtn.position         = Vector2(static_cast<float>(dlgX + dlgW - 236),
                                     static_cast<float>(dlgY + dlgH - 46));
    okBtn.size             = Vector2(108.0f, 30.0f);
    okBtn.bgColor          = MyColor(0, 0, 0, 128);
    okBtn.txtColor         = MyColor(255, 255, 0, 255);
    okBtn.useShadowedText  = true;
    okBtn.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    okBtn.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    okBtn.label            = L"OK";
    okBtn.lblFontSize      = 14.0f;
    okBtn.bold             = true;
    okBtn.isVisible        = true;

    okBtn.onMouseBtnDown = [this, windowName = std::string(QUIT_CONFIRM_WINDOW_NAME)]() {
        try {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            RemoveWindow(windowName);
            fxManager.FadeOutThenCallback(
                { 0.0f, 0.0f, 0.0f, 1.0f }, 0.8f, 0.06f,
                []() {
                    StopMusicPlayback();
                    threadManager.threadVars.bIsShuttingDown.store(true);
                    #if defined(_WIN32) || defined(_WIN64)
                        std::thread([]() {
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                            PostMessage(hwnd, WM_CLOSE, 0, 0);
                        }).detach();
                    #else
                        // Linux / Android: no message loop to quit; request a
                        // clean shutdown via the shared flag (polled by main).
                        g_cpgeQuitRequested = true;
                    #endif
                });
        }
        catch (...) {
            debug.logDebugMessage(LogLevel::LOG_WARNING, L"Quit confirm OK button - unknown exception in handler");
        }
    };
    dlgWin->AddControl(okBtn);

    // ---- Cancel button — near right side → close dialog ----
    GUIControl cancelBtn;
    cancelBtn.type             = GUIControlType::Button;
    cancelBtn.position         = Vector2(static_cast<float>(dlgX + dlgW - 120),
                                         static_cast<float>(dlgY + dlgH - 46));
    cancelBtn.size             = Vector2(108.0f, 30.0f);
    cancelBtn.bgColor          = MyColor(0, 0, 0, 128);
    cancelBtn.txtColor         = MyColor(255, 255, 0, 255);
    cancelBtn.useShadowedText  = true;
    cancelBtn.bgTextureId      = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    cancelBtn.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
    cancelBtn.label            = L"CANCEL";
    cancelBtn.lblFontSize      = 14.0f;
    cancelBtn.bold             = true;
    cancelBtn.isVisible        = true;

    cancelBtn.onMouseBtnDown = [this, windowName = std::string(QUIT_CONFIRM_WINDOW_NAME)]() {
        try {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            RemoveWindow(windowName);
        }
        catch (...) {
            debug.logDebugMessage(LogLevel::LOG_WARNING, L"Quit confirm CANCEL button - unknown exception in handler");
        }
    };
    dlgWin->AddControl(cancelBtn);

    // Safe to show now — fade in from transparent so the dialog materialises.
    dlgWin->isVisible = true;
    ApplyWindowFade(GUIWindowFadeType::FadeIn, 0.35f, QUIT_CONFIRM_WINDOW_NAME);
}
