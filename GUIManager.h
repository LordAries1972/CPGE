#pragma once

//-------------------------------------------------------------------------------------------------
// GUIManager.h - Graphical UI Management System
//-------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "Vectors.h"
#include "Color.h"
#include "Renderer.h"
#include "SoundManager.h"
#include "GUITemplates.h"

// Forward declarations — renderer-specific
#if defined(__USE_DIRECTX_11__)
class DX11Renderer;
#elif defined(__USE_DIRECTX_12__)
class DX12Renderer;
#elif defined(__USE_OPENGL__)
class OpenGLRenderer;
#elif defined(__USE_VULKAN__)
class VulkanRenderer;
#elif defined(__USE_METAL__)
class MetalRenderer;
#endif
class Debug;

// Forward declaration for scene switching function from main.cpp
extern void SwitchToGamePlay();

using namespace SoundSystem;

const float SNAP_THRESHOLD = 10.0f;                     // Distance to screen edge to trigger snapping

enum class GUIWindowOverlayType {
    Overlay2D,
    Overlay3D,
};

enum class GUIWindowType {
    Standard,
    Alert,
    Dialog,
};

enum class GUIWindowFadeType {
    FadeIn,
    FadeOut,
};

#ifdef None
#pragma push_macro("None")
#undef None
#define CPGE_NONE_SUSPENDED
#endif
// NOTE: X11 defines None as a macro (0L); it is suspended above while
// this enum is declared, then restored below so X11 code (e.g.
// glXMakeCurrent(..., None, ...)) keeps working.
enum class GUIControlType {
    None,
    Button,
    Scrollbar,
    HSlider,
    ToggleSlider,
    TitleBar,
    TextArea,
    Panel,          // 3D raised or sunken decorative panel (sliderValue >= 0.5 = raised)
    TextInput,      // Editable single-line text field with cursor and focus highlight
    ListBox,        // Scrollable list of selectable items with embedded scrollbar
    ComboBox,       // Dropdown selector — closed shows selected item; open shows item list
};

const float SCROLLBAR_WIDTH = 10;
const float BUTTON_WIDTH = 128;
const float GAMEMENU_BUTTON_WIDTH  = 250;
const float GAMEMENU_WINDOW_WIDTH  = 300;
const float CLOSEWINBUTTON_SIZE = 16;
const float TITLEBAR_HEIGHT = 28;
const float HSLIDER_KNOB_WIDTH = 16.0f;                 // Shared by HSlider hit-mapping and rendering so the knob tracks the cursor

struct GUIControl {
    std::string id;
    std::wstring label;
    bool isClickHandled = true;                         // Safety state flag to ensure clicking of mouse is handle correctly.  
    bool isVisible = true;                              // State if the window is visible and should be rendered.
    bool useShadowedText = false;                       // State if we are to use text shadowing.
    Vector2 position;
    Vector2 size;
    float lblFontSize = 8;                              // Label Font Size to use.
    MyColor bgColor;                                    // Background color
    int bgTextureId = -1;                               // Optional background texture ID
    int bgTextureHoverId = -1;                          // Optional background texture ID for when the control is hovered over (used with bgTextureID)

    MyColor shadowedTxtColor = MyColor(0, 0, 0, 255);   // Shadowed Text color (default: black)
    MyColor txtColor = MyColor(255, 255, 255, 255);     // Text color (default: white)
    MyColor hoverColor = MyColor(200, 200, 200, 255);   // Hover color (default: light gray)

    std::function<void()> onMouseBtnDown;
    std::function<void()> onMouseBtnUp;
    std::function<void()> onMouseOver;
    std::function<void()> onMouseMove;                  // Used for TitleBar Control
    std::function<void(int)> onScroll;                  // For scrollbar events
    std::function<void(float)> onSliderChanged;         // For HSlider: fires with normalised [min..max] value
    float sliderMin   = 0.0f;
    float sliderMax   = 1.0f;
    float sliderValue = 0.0f;
    bool isHovered   = false;
    bool isPressed   = false;
    bool isActive    = false;                           // HSlider: active knob flag; ListBox: scrollbar drag in progress
    bool isReadOnly  = false;                           // HSlider: renders normally but ignores clicks/drags (display-only gauge)
    bool isDisabled  = false;                           // HSlider/ToggleSlider: greyed out and ignores clicks/drags (parent option is off)
    bool lblCenterH  = true;                           // TitleBar: true=H+V centered, false=left-aligned+V centered
    bool clipContent = false;                           // true = this control is scissored to the window's m_clipRect
    bool bold           = false;                        // true = button label rendered bold
    bool useCircleShape = false;                        // true = Button renders as a filled circle
    bool useGradient    = false;                        // true = TitleBar renders as a vertical top→bottom gradient
    MyColor gradientTopColor    = MyColor(128, 128, 128, 255); // Gradient top colour (useGradient=true)
    MyColor gradientBottomColor = MyColor(0, 0, 0, 255);       // Gradient bottom colour (useGradient=true)
    bool    drawAsPill    = false;                      // true = HSlider renders as a filled pill gauge
    MyColor pillFillColor = MyColor(40, 180, 40, 255); // Fill colour for pill gauge (drawAsPill=true)
    GUIControlType type = GUIControlType::None;         // New field to specify control type

    // -----------------------------------------------------------------------
    // TextInput fields
    // -----------------------------------------------------------------------
    std::wstring inputText;                             // Current typed text
    int          cursorPos      = 0;                    // Cursor position (index into inputText)
    bool         isFocused      = false;                // Has keyboard focus; drives cursor blink and blue ring
    int          maxInputLength = 260;                  // Maximum number of characters allowed
    std::wstring placeholder;                           // Grey hint text shown when inputText is empty

    // -----------------------------------------------------------------------
    // ListBox / ComboBox shared fields
    // -----------------------------------------------------------------------
    std::vector<std::wstring> items;                    // Display strings for each row
    int  selectedIndex    = -1;                         // Currently highlighted item (-1 = none)
    int  listScrollOffset = 0;                          // Index of first visible item
    bool isDropdownOpen   = false;                      // ComboBox: true while the dropdown panel is visible
    int  dropdownMaxRows  = 6;                          // ComboBox: maximum rows shown in the open dropdown
    int  listItemHeight   = 22;                         // Pixel height of each list row
    int  hoverIndex       = -1;                         // ComboBox: item row under the cursor in the open dropdown (-1 = none)

    // -----------------------------------------------------------------------
    // Callbacks for new control types
    // -----------------------------------------------------------------------
    std::function<void(int)>               onSelectionChanged; // ListBox / ComboBox — fires with selectedIndex
    std::function<void(const std::wstring&)> onTextChanged;    // TextInput — fires with the new full text
};

class GUIManager;                                       // Forward declare

class GUIWindow {
public:
    std::string name;                                   // Windows Assigned Name for Lookup
    GUIWindowType type;                                 // Window Type
    GUIWindowOverlayType overlayType = GUIWindowOverlayType::Overlay2D;   // Overlay Type used for Rendering, 2D or 3D ?
    Vector2 position;                                   // Starting Position for our Window
    Vector2 dragStartPosition;                          // Start Position from when dragging began.
    Vector2 dragStartMousePosition;                     // where the mouse was clicked initially
    Vector2 size;                                       // Size of our Window.    
    MyColor backgroundColor;                            // Background Colour.
    int backgroundTextureId;                            // Optional background texture
    bool isVisible = true;                              // State of Window Visibility
    bool isMinimised = false;                           // State true if the window is minimised.
    bool isDragging = false;                            // true while dragging a window
    bool wasDragging = false;
    bool bWindowDestroy = false;                        // Safety Flag to state when window is closing.
    bool isModal = false;                               // When true, all other windows are blocked from receiving input.
    int  zOrder  = 0;                                   // Draw/input order; higher value = on top.
    std::vector<GUIControl> controls;                   // Our Controls list pertaining to this window.
    int scrollPosition = 0;                             // Current scroll position
    int maxScrollPosition = 0;                          // Maximum scroll position
    std::wstring contentText;                           // Text content for the window

    // --- Exclusive pointer capture ---
    // A press is claimed on the button-down edge by exactly ONE control (the topmost
    // visible interactive control under the cursor). Until the button is released,
    // only that control receives click/move/hover processing; every other control on
    // the window is ignored, so a drag can never pick up a second control.
    int  m_captureIndex  = -1;                          // Index into controls of the capturing control (-1 = none)
    bool m_customCapture = false;                       // true when the press began on no control (owned by onCustomMouseInput)
    bool m_mouseHeld     = false;                       // Left button state last seen by HandleMouseClick
    int  FindPressTarget(const Vector2& mousePosition) const;
    void ClearPointerCapture();

    // Clip rect applied to all controls that have clipContent=true.
    // Screen coordinates; set by the creator (e.g. GUIConfigWindow) to the
    // content area so tab controls are scissored inside the bevel box.
    bool    m_hasClip  = false;
    Vector2 m_clipPos  = {};
    Vector2 m_clipSize = {};
    Renderer* myRenderer = nullptr;                     // Renderer reference
    Vector2 contentAreaSize;                            // Size of the content area

    GUIWindow(const std::string& name, GUIWindowType type, const Vector2& position,
        const Vector2& size, const MyColor& backgroundColor, int backgroundTextureId, Renderer* myRenderer);

    void AddControl(const GUIControl& control);
    void Render();
    void UpdateScrollbar(int newPosition);
    void HandleMouseMove(const Vector2& mousePosition, const std::unordered_map<std::string, std::shared_ptr<GUIWindow>>& allWindows);
    void HandleMouseClick(const Vector2& mousePosition, bool& isLeftClick, bool pressEdge, GUIManager* guiMgr, bool& clickConsumed);
    void CalculateScrollbarRange(float FontSize);
    std::wstring WrapText(const std::wstring& text, float maxWidth, float FontSize);
    void MoveWindow(const Vector2& newPosition, const std::unordered_map<std::string, std::shared_ptr<GUIWindow>>& allWindows);

    // Pre-render callback — invoked BEFORE the window background so geometry drawn
    // here (e.g. drop shadows) appears behind the window body and all controls.
    std::function<void(Renderer*)>        onPreRender;

    // Custom rendering callback — invoked at the end of Render() for windows whose
    // content (e.g. scrollable text, command line) is drawn outside the GUIControl set.
    std::function<void(Renderer*)>        onCustomRender;

    // Keyboard and wheel callbacks — dispatched by GUIManager::HandleChar /
    // HandleBackspace / HandleEnter / HandleMouseWheel to the focused window.
    std::function<void(wchar_t)>          onCharInput;
    std::function<void()>                 onBackspace;
    std::function<void()>                 onEnter;
    std::function<void()>                 onArrowLeft;
    std::function<void()>                 onArrowRight;
    std::function<void(int)>              onMouseWheel;

    // Custom mouse hit-test extension — called when a left-click lands inside the
    // window bounds but was not consumed by any registered GUIControl (e.g. a
    // custom scrollbar implemented outside the control system).
    std::function<void(float, float)>     onCustomMouseInput;

    // --- Window Fade ---
    float m_fadeAlpha = 1.0f;                              // Current opacity multiplier (0.0=transparent, 1.0=opaque)

    struct WindowFadeState {
        bool                                  active   = false;
        GUIWindowFadeType                     fadeType = GUIWindowFadeType::FadeIn;
        float                                 duration = 0.0f;            // Total fade duration in seconds
        std::chrono::steady_clock::time_point startTime;                  // Time the fade began
        std::function<void()>                 onComplete;                 // Optional callback fired on completion
    };
    WindowFadeState m_fade;

    friend class GUIManager;                                               // Allow GUIManager access to internals

private:
    std::timed_mutex mutex;                                                // Mutex for thread safety
};

class GUIManager {
public:
    GUIManager();
    ~GUIManager();

    void Initialize(Renderer* renderer);                                    // Updated to accept Renderer
    void CreateAlertWindow(const std::wstring& message);                    // No longer needs Renderer parameter
    void CreateGameMenuWindow(const std::wstring& message);
    void RefreshGameMenuRecordingButton();  // Recompute the Game Menu recording entry's label / disabled state from live state (config + IsRecording + 60 fps gate); no-op when the menu is not open.  See GUIWindows.cpp (METAL_DESIGN.md §8).
    void CreateDifficultyWindow();
    void CreateGamePlayTypesWindow();
    void CreateConfigWindow();

    // Quit-confirmation modal — shown when ESC is pressed in SCENE_GAMETITLE.
    // Displays "You are about to Quit the Game" with OK (shutdown) and Cancel (dismiss).
    // No PROJECT_ONLY_CODE guard: this is a CPGE engine-level dialog.
    void CreateQuitConfirmDialog();

    // templateType — optional visual chrome (see GUITemplates.h). When not None, the template
    //                overrides backgroundColor/backgroundTextureId and installs its own frame;
    //                templateTitle is drawn as the template's title bar caption (if it has one).
    void CreateMyWindow(const std::string& name, GUIWindowType type,
        const Vector2& position, const Vector2& size,
        const MyColor& backgroundColor,
        int backgroundTextureId,
        GUIWindowTemplateType templateType = GUIWindowTemplateType::None,
        const std::wstring& templateTitle = L"");                           // No longer needs Renderer parameter

    // File dialogs — Windows 11-style Load and Save dialog boxes centered on screen.
    // filters  : list of { display label, glob pattern } pairs e.g. { L"Text Files", L"*.txt" }
    // onConfirm: called with the full file path string when the user clicks Open/Save
    // onCancel : optional callback fired when the user clicks Cancel or closes the dialog
    void CreateLoadDialog(const std::wstring& title,
                          const std::wstring& initialPath,
                          const std::vector<std::pair<std::wstring,std::wstring>>& filters,
                          std::function<void(const std::wstring&)> onConfirm,
                          std::function<void()> onCancel = nullptr);

    void CreateSaveDialog(const std::wstring& title,
                          const std::wstring& initialPath,
                          const std::wstring& defaultFilename,
                          const std::vector<std::pair<std::wstring,std::wstring>>& filters,
                          std::function<void(const std::wstring&)> onConfirm,
                          std::function<void()> onCancel = nullptr);

    void RemoveWindow(const std::string& name);
    void CloseAllWindows();
    void OnWindowResize(int newWidth, int newHeight);
    void Render();
    void HandleInput(const std::string& windowName, const Vector2& mousePosition, bool& isLeftClick);
    void HandleAllInput(const Vector2& mousePosition, bool& isLeftClick);
    void SetWindowVisibility(const std::string& name, bool isVisible);
    void BringWindowToFront(const std::string& name);

    // Keyboard and scroll-wheel routing — dispatched to the currently focused
    // (highest-zOrder visible) window that has registered the matching callback.
    void HandleChar(wchar_t c);
    void HandleBackspace();
    void HandleDelete();
    void HandleEnter();
    void HandleArrowLeft();
    void HandleArrowRight();
    void HandleMouseWheel(int delta);

    std::shared_ptr<GUIWindow> GetWindow(const std::string& name);
    std::unordered_map<std::string, std::shared_ptr<GUIWindow>> windows;

    // Window fade — non-blocking alpha transparency transitions.
    // ApplyWindowFade     : fire-and-forget fade; completes silently.
    // ApplyWindowFadeCallback : same, but fires a lambda when the fade finishes.
    void ApplyWindowFade(GUIWindowFadeType winfadeType, float overTimePeriod, const std::string& windowName);
    void ApplyWindowFadeCallback(GUIWindowFadeType winfadeType, float overTimePeriod, const std::string& windowName, std::function<void()> callback);

    // Returns the visible, non-destroyed window with the highest zOrder (the focused window).
    std::shared_ptr<GUIWindow> GetFocusedWindow();

private:
    bool bHasCleanedUp = false;
    char buffer[256] = { 0 };

    Renderer* myRenderer = nullptr;                                           // Store the renderer

    std::timed_mutex mutex;                                                   // Mutex for thread safety

    int  m_nextZOrder = 0;                                   // Monotonic counter assigned to each new window.

    // Previous left-button state. Callers pass a HELD flag (true from WM_LBUTTONDOWN
    // until WM_LBUTTONUP), so the press edge is derived here: held && !m_prevLeftDown.
    bool m_prevLeftDown = false;

    // Click-event cooldown: prevents cross-window event bleed within the same frame
    // (clickConsumed flag) and across frames (1-second timestamp lock).
    // Applies to Buttons only (guards against double-activation); list, combo, text
    // and scrollbar controls are protected by press-edge capture instead, so fast
    // follow-up clicks on them (e.g. open combo -> pick item) are never swallowed.
    std::chrono::steady_clock::time_point m_clickLockExpiry{};
    static constexpr std::chrono::milliseconds kClickCooldown{ 1000 };
    bool IsClickCoolingDown() const;
    void AcquireClickLock();


    friend class GUIWindow;
};


// X11's None macro was suspended above (before the enum declarations
// that use None as an enumerator). Restore it here, at the end of this
// header, so X11 code after the includes (e.g. glXMakeCurrent(...,
// None, ...)) keeps working. The restore must be at end-of-header,
// not right after each enum: enumerator uses later in this header
// (default member initialisers such as TunnelSpinCycle::None) are
// parsed while the macro is suspended.
#ifdef CPGE_NONE_SUSPENDED
#pragma pop_macro("None")
#undef CPGE_NONE_SUSPENDED
#endif
