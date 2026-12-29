#pragma once

//-------------------------------------------------------------------------------------------------
// GUIManager.h - Graphical UI Management System
//-------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "Vectors.h"
#include "VectorRender.h"          // shared vector text/chrome primitives used by animated configuration windows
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
    Graphic,        // explicit bitmap/retained-renderer surface (same path as legacy window types)
    Vector,         // animated vector-surface window; controls are rendered by the vector GUI path
    Panel,          // vector kit panel frame (VectorWindowParams); its content is drawn entirely by onCustomRender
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

// ---- VECTOR WINDOW KIT ----------------------------------------------------------------------------------------------------------------------------------------------------
// The shared sci-fi window look of the vector games (System Explorer's galaxy map, sector map, station, menus ...): a rounded glass panel with depth (soft drop shadows, lit top, dark foot), an
// animated background (a perspective grid rushing toward the viewer, scan bands, rain of data streaks, expanding pulse rings, sparkles), a glowing raised bevel, an inner rim, an energy pulse that
// circles the outline and a tab with chasing lights; plus animated CONTROLS (buttons and list rows: bevel, hover glow, an animated selection bar with a travelling shimmer).
// Everything is drawn through the Renderer's 2D primitives, so a game only passes a rectangle, an accent colour, the open animation (0..1) and the time.
// VectorWindowType presets: Standard (full-strength background), Map (a quiet background so a chart stays readable), Menu (larger corners), Dialog (no tab, softer background).
// Panel: an information / HUD panel frame (the same look as Standard; the type MARKS the frame as a panel).
// WINDOWS AND PANELS - the boundary between them (GUIManager::IsVectorPanel is the one test; do not repeat the list elsewhere):
//   WINDOW types (Standard, Map, Menu, Dialog, Panel): something that OPENS over the game.  Grows with `open`, plays the open sound (unless lite / silent) and reports its rectangle through
//       s_panelDrawnHook so prompts keep clear of it.  (VectorWindowType::Panel is on this side: it is the kit's glass frame, marked as an information panel.)
//   HUD PANEL types (Flat, Hud, Instrument): permanent screen furniture.  Drawn exactly in the rectangle given, no open animation (open <= 0 only hides them), no sound, no hook, no
//       allocation.  They use only x, y, w, h, accent, open, time and their own fields below; intensity, cornerRadius, lite, bodyAlpha, showTab and silent are ignored.
// Neither kind of DRAWING takes input.  Only a managed GUIWindow (CreateMyWindow / CreatePanelWindow) has focus, z-order, dragging, modality and callbacks.
// Flat: a filled box (`fill`) with a `border`-pixel edge in `accent` (a fill with alpha 0 gives an edge-only frame).
// Hud: the transparent sci-fi glass band behind a score / status area - stepped corners, rolling perspective grid, scanner, brackets, centre tab, ticks and status lamps, all tinted by
//      `accent`; `mirrored` = false for a top band, true for a bottom band.  `screenH` sizes the details.
// Instrument: the dressing of a cockpit instrument - a tinted header strip with a blinking dot, an accent line and bottom corner ticks.  The caller draws the title.
enum class VectorWindowType : uint8_t { Standard = 0, Map, Menu, Dialog, Panel, Flat, Hud, Instrument };
struct VectorWindowParams {
    float x = 0.0f, y = 0.0f, w = 100.0f, h = 100.0f;                      // the window's rectangle in render pixels (the open animation grows it out of its centre line)
    MyColor accent = MyColor(90, 190, 230, 255);
    float open = 1.0f;                                                     // 0 closed .. 1 fully open (drive it from the time since the window opened, ~0.4 s)
    float time = 0.0f;                                                     // seconds, for the animations
    VectorWindowType type = VectorWindowType::Standard;
    float intensity = -1.0f;                                               // background strength 0..1; negative = the type's default
    float cornerRadius = -1.0f;                                            // corner radius in pixels; negative = proportional to the window's size (small panels want a small one)
    bool noLamps = false;                                                  // Hud type: leave out the three pulsing status lamps by the inner left corner (they overlap a game's own HUD text)
    bool lite = false;                                                     // PERFORMANCE: a cheap in-game variant (about 1/3 of the draw calls): no drop shadows, a sparse background, single-pass frame lines, no inner rim.  For panels redrawn every frame at small size (cockpit screens)
    float bodyAlpha = 1.0f;                                               // opacity of the glass body and its shadows, 0..1 (1 = the normal solid panel; lower lets the game show through, e.g. an in-game HUD panel)
    bool  showTab = true;                                                  // the tab with the chasing lights on top (never on a Dialog)
    bool  silent = false;                                                  // true = never fire the window-open sound hook (the caller already announced the window)
    // ---- Flat / Hud only (the other types ignore these) ----
    MyColor fill = MyColor(8, 10, 20, 205);                                // Flat: the body colour
    float border = 2.0f;                                                   // Flat: edge thickness in pixels (0 = no edge)
    bool  mirrored = false;                                                // Hud: false = top band (tab hangs below), true = bottom band (tab stands above)
    float screenH = 720.0f;                                                // Hud: screen height in pixels; corner cut, tab, ticks and lamps scale from it
};

// ---- GUI ANIMATION SYSTEM ------------------------------------------------------------------------------------------------------------------------------------------------
// Small allocation-free helpers shared by animated windows: easing curves, staggered list reveals, frame-rate independent smoothing and a pulsing wave.
struct GUIAnim {
    static float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
    static float EaseOutCubic(float k) { const float i = 1.0f - Clamp01(k); return 1.0f - i * i * i; }
    // Overshoots a little past 1 and settles: used for items that "pop" into place.
    static float EaseOutBack(float k) { const float u = Clamp01(k) - 1.0f; return 1.0f + u * u * (2.70158f * u + 1.70158f); }
    // Progress (0..1, eased) of item `index` of a list whose items start `step` seconds apart and each take `duration` seconds.
    static float Stagger(float age, int index, float step, float duration) { return EaseOutCubic((age - static_cast<float>(index) * step) / (duration > 0.001f ? duration : 0.001f)); }
    // Moves `current` toward `target` at an exponential rate that does not depend on the frame rate.
    static float Damp(float current, float target, float dt, float rate) { return target + (current - target) * std::exp(-rate * dt); }
    static float Pulse(float time, float speed) { return 0.5f + 0.5f * std::sin(time * speed); }        // 0..1
};

class GUIManager;                                       // Forward declare

// TEST (11 Dec 2026, to be confirmed by the user): on Android, panel windows are enlarged to suit the screen.  false = the old size.
constexpr bool kGuiMobileZoom = true;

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
    bool m_closeRequested = false;                      // Vector close animation is running; input is disabled until final removal.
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

    // Panel windows are vector windows too (they share the close animation).
    bool IsVectorWindow() const { return type == GUIWindowType::Vector || type == GUIWindowType::Panel; }
    bool IsGraphicWindow() const { return !IsVectorWindow(); }

    void AddControl(const GUIControl& control);
    void Render();
    void RenderPanel(Renderer* r, float time);          // Panel windows: the animated kit frame, then onCustomRender (generic controls are not drawn)
    VectorWindowParams panelStyle;                      // Panel windows: accent / intensity / corner radius of the frame (its rectangle follows position and size)
    std::chrono::steady_clock::time_point panelOpened;  // Panel windows: when the open animation started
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
    uint32_t vectorSeed = 0;                               // per-window seed for procedural vector FX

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
    float UiScale() const { return m_uiScale.load(std::memory_order_relaxed); }     // mobile panel zoom (1 = none)
    std::atomic<float> m_uiScale{ 1.0f };               // render thread writes it, input handling reads it
    GUIManager();
    ~GUIManager();

    // Vector window kit (see VectorWindowParams above): the shared curved, 3D, animated window and its controls.  Static: it needs only a Renderer.
    static void  DrawVectorWindow(Renderer& r, const VectorWindowParams& p);
    // WINDOW-OPEN HOOK: called when a main panel opens - a GUI window is created (the argument is its GUIWindowType) or a vector window starts its open animation (-1).  The game sets it to play
    // its 'panel opens' sound (nullptr = silent).  It runs on whichever thread opens the window and must be quick.
    static void (*s_windowOpenHook)(int windowType);
    // PANEL HOOK: called with the screen rectangle of every vector window as it is drawn, so overlays (the demo's prompts) can keep out of its way.  nullptr = none.
    static void (*s_panelDrawnHook)(float x, float y, float w, float h);
    // true = a HUD PANEL type (see WINDOWS AND PANELS above); false = a window type.
    static constexpr bool IsVectorPanel(VectorWindowType t) { return t == VectorWindowType::Flat || t == VectorWindowType::Hud || t == VectorWindowType::Instrument; }
    // Shorthand for VectorWindowType::Flat: a filled box with a coloured edge.  Pass a fill with alpha 0 to draw the edge only.
    static void  DrawVectorFlat(Renderer& r, float x, float y, float w, float h, const MyColor& fill, const MyColor& edge, float border = 2.0f);
    // Height of the header strip of an Instrument window of height h (callers centre their title in it and lay gauges out below it).
    static float VectorInstrumentHeader(float h) { const float hh = h * 0.15f; return hh < 22.0f ? hh : 22.0f; }
    static void  DrawVectorControl(Renderer& r, float x, float y, float w, float h, const MyColor& accent, bool hover, bool selected, float time);   // an animated button / list row
    // An animated scroll bar.  `visibleFrac` = view height / content height, `pos01` = scroll position 0..1.
    static void  DrawVectorScrollbar(Renderer& r, float x, float y, float w, float h, float visibleFrac, float pos01, const MyColor& accent, bool hover, bool dragging, float time);
    // The thumb rectangle (top and height) of that scroll bar, for hit testing.
    static void  VectorScrollThumb(float y, float h, float w, float visibleFrac, float pos01, float& thumbY, float& thumbH);
    // An animated search field: rocking magnifier, typed text or placeholder, blinking caret and a travelling underline.
    static void  DrawVectorSearchBar(Renderer& r, float x, float y, float w, float h, const std::wstring& text, const std::wstring& placeholder, float fontSize, const MyColor& accent, float time);
    static float VectorEase(float k);                                      // smoothstep 0..1, the open animation's easing
    static int   VectorRoundRect(Vector2* pts, float x, float y, float w, float h, float rc);        // a rounded rectangle as a convex polygon (28 points); returns the count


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

    // Creates a HIDDEN Panel window with the given frame style; the caller installs its callbacks and then sets isVisible = true
    // (so the render thread never sees a half-built window).  Returns nullptr when the name already exists.
    std::shared_ptr<GUIWindow> CreatePanelWindow(const std::string& name, const Vector2& position, const Vector2& size, const VectorWindowParams& style);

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

private:
    void UpdateLanguage();             // once per frame (end of Render): applies the configured language and draws the download screen
public:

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
