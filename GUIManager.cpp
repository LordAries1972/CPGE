/* ---------------------------------------------------------------------------------------------------------
Description: GUIManager.cpp

This file contains the implementation of the GUIManager class, which manages GUI windows, events and controls.

It includes methods for creating, removing, and rendering GUI windows, as well as handling input events.

Dependencies: Includes.h, Renderer.h, DX11Renderer.h, DX12Renderer.h, VulkanRenderer.h, OpenGLRenderer.h,
              GUIManager.h, SoundManager.h, Debug.h, GamePlayer.h

*/
#pragma once

#define NOMINMAN

#include "Includes.h"
#include "translate.h"
#include "Renderer.h"

#if defined(_WIN32) || defined(_WIN64)
    #if defined(__USE_DIRECTX_11__)
        #include "DX11Renderer.h"
    #elif defined(__USE_DIRECTX_12__)
        #include "DX12Renderer.h"
    #elif defined(__USE_VULKAN__)
        #include "VULKAN_Renderer.h"
    #elif defined(__USE_OPENGL__)
        #include "OpenGLRenderer.h"
    #endif
#endif  // End of #if defined(_WIN32) || defined(_WIN64)

#include "GUIManager.h"
#include "SoundManager.h"
#include "FXManager.h"
#include "Debug.h"
#include "FastTrig.h"       // table sine/cosine: Hud / Instrument vector windows and the per-frame vector backdrops (replaces std::sin/cos; float args stay float, double args fall back to std)
#include "ThreadManager.h"  // extern ThreadManager threadManager (came transitively on Windows)

extern FXManager fxManager;
extern SoundManager soundManager;
extern HWND hwnd;
extern Debug debug;
extern ThreadManager threadManager;


// TRANSLATED CAPTIONS (translate.h).  English keeps the vector UI lettering; another language goes to the platform text renderer, which has every script.
static void GuiUiText(Renderer& r, const std::wstring& english, float x, float y, float h, const MyColor& col, bool centered = false, float maxWidth = 0.0f)
{
    if (!Translator::Get().Active()) { MyVectorText::DrawUiText(r, english, x, y, h, col, centered, maxWidth); return; }
    const std::wstring& text = Translator::Get().Tr(english);
    float size = h * 1.25f, w = static_cast<float>(text.size()) * size * 0.52f;
    if (maxWidth > 0.0f && w > maxWidth && w > 0.0f) { size *= maxWidth / w; w = maxWidth; }
    r.DrawMyText(text, Vector2(centered ? x - w * 0.5f : x, y - size * 0.65f), col, size);      // (y is the text's vertical centre)
}
GUIWindow::GUIWindow(const std::string& name, GUIWindowType type, const Vector2& position,
    const Vector2& size, const MyColor& backgroundColor, int backgroundTextureId, Renderer* renderer)
    : name(name), type(type), position(position), size(size), backgroundColor(backgroundColor),
    backgroundTextureId(backgroundTextureId), myRenderer(renderer)
{
    // Ensure proper initialization of all required properties
    controls.clear(); // Ensure controls list is empty initially
    isVisible = true; // Default visibility
    // The window name is stable (the configuration window is recreated with
    // the same name), so time+name alone can repeat the same low seed bits when
    // a panel is reopened quickly.  A process-local sequence guarantees a new
    // background-library choice for every vector-window instance without using
    // a per-frame RNG or allocation.
    static std::atomic<uint32_t> vectorWindowSequence{ 0x6D2B79F5u };
    const uint32_t instanceSeed = vectorWindowSequence.fetch_add(0x9E3779B9u, std::memory_order_relaxed);
    const uint64_t clockSeed = static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    vectorSeed = static_cast<uint32_t>(clockSeed ^ (clockSeed >> 32) ^
        std::hash<std::string>{}(name) ^ instanceSeed);
}

void GUIWindow::AddControl(const GUIControl& control) 
{
    controls.push_back(control);
}

// GUIManager Implementation
GUIManager::GUIManager()
{
    //SecureZeroMemory(&buffer, sizeof(buffer));
}

GUIManager::~GUIManager()
{
    if (bHasCleanedUp) { return; }
    windows.clear();
    debug.logLevelMessage(LogLevel::LOG_INFO, L"GUIManager cleaned up.\n");
    bHasCleanedUp = true;
}

void GUIManager::Initialize(Renderer* renderer) {
    this->myRenderer = renderer;
    debug.logLevelMessage(LogLevel::LOG_INFO, L"Initializing GUIManager...\n");
}

bool GUIManager::IsClickCoolingDown() const {
    return std::chrono::steady_clock::now() < m_clickLockExpiry;
}

void GUIManager::AcquireClickLock() {
    m_clickLockExpiry = std::chrono::steady_clock::now() + kClickCooldown;
}

void (*GUIManager::s_windowOpenHook)(int) = nullptr;
void (*GUIManager::s_panelDrawnHook)(float, float, float, float) = nullptr;

void GUIManager::CreateMyWindow(const std::string& name, GUIWindowType type, const Vector2& position, const Vector2& size,
    const MyColor& backgroundColor, int backgroundTextureId,
    GUIWindowTemplateType templateType, const std::wstring& templateTitle) {
    std::lock_guard<std::timed_mutex> lock(mutex);
    if (windows.find(name) != windows.end()) {
        debug.LogError("Window with name '" + name + "' already exists.\n");
        return;
    }

    // Create the window and pass the stored renderer
    std::shared_ptr<GUIWindow> window = std::make_shared<GUIWindow>(name, type, position, size, backgroundColor, backgroundTextureId, this->myRenderer);
    window->zOrder     = m_nextZOrder++;
    window->myRenderer = this->myRenderer;
    windows[name] = window;

    if (templateType != GUIWindowTemplateType::None)
        ApplyGUIWindowTemplate(window, templateType, templateTitle);
    if (s_windowOpenHook) s_windowOpenHook(static_cast<int>(type));                      // a panel opened: the start menu, the game selection, the system configuration ...
}

std::shared_ptr<GUIWindow> GUIManager::CreatePanelWindow(const std::string& name, const Vector2& position, const Vector2& size, const VectorWindowParams& style) {
    if (!myRenderer || GetWindow(name)) return nullptr;
    CreateMyWindow(name, GUIWindowType::Panel, position, size, MyColor(0, 0, 0, 0), int(BlitObj2DIndexType::NONE));
    std::shared_ptr<GUIWindow> window = GetWindow(name);
    if (!window) return nullptr;
    window->isVisible   = false;                                                   // the caller shows it once its callbacks are installed
    window->panelStyle  = style;
    window->panelOpened = std::chrono::steady_clock::now();
    return window;
}

void GUIManager::RemoveWindow(const std::string& name) {
    // Make a local copy of the name to prevent iterator invalidation
    std::string localWindowName = name;

    // Use debug output with proper string handling to prevent iterator issues
    debug.logDebugMessage(LogLevel::LOG_INFO, L"GUIManager::RemoveWindow - Attempting to remove window: %s",
        std::wstring(localWindowName.begin(), localWindowName.end()).c_str());

    // Use a timed lock so RemoveWindow doesn't silently no-op if the renderer
    // briefly holds the mutex during its snapshot phase.
    std::unique_lock<std::timed_mutex> lock(mutex, std::chrono::milliseconds(16));
    if (!lock.owns_lock()) {
        debug.logDebugMessage(LogLevel::LOG_WARNING, L"GUIManager::RemoveWindow - Could not acquire mutex for window removal: %s",
            std::wstring(localWindowName.begin(), localWindowName.end()).c_str());
        return;
    }

    // Find the window with proper bounds checking using local copy
    auto it = windows.find(localWindowName);
    if (it == windows.end()) {
        // Log error for non-existent window with safe string handling
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"GUIManager::RemoveWindow - Window '%s' does not exist",
            std::wstring(localWindowName.begin(), localWindowName.end()).c_str());
        return;
    }

    // Verify window pointer is valid before accessing properties
    if (!it->second) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"GUIManager::RemoveWindow - Window '%s' has null pointer",
            std::wstring(localWindowName.begin(), localWindowName.end()).c_str());
        windows.erase(it); // Remove the invalid entry
        return;
    }

    // Check if window is already marked for destruction to prevent double-destruction
    if (it->second->bWindowDestroy) {
        debug.logDebugMessage(LogLevel::LOG_WARNING, L"GUIManager::RemoveWindow - Window '%s' already marked for destruction",
            std::wstring(localWindowName.begin(), localWindowName.end()).c_str());
        return;
    }

    // Vector windows get a real close animation instead of disappearing on
    // the same frame as the close click.  The second RemoveWindow call is the
    // completion callback and falls through to the normal, safe destruction
    // path below.
    if (it->second->IsVectorWindow() && !it->second->m_closeRequested) {
        auto win = it->second;
        win->m_closeRequested = true;
        win->m_fade.active = true;
        win->m_fade.fadeType = GUIWindowFadeType::FadeOut;
        win->m_fade.duration = 0.48f + static_cast<float>(win->vectorSeed % 4u) * 0.08f;
        win->m_fade.startTime = std::chrono::steady_clock::now();
        win->m_fade.onComplete = [this, localWindowName]() { RemoveWindow(localWindowName); };
        return;
    }

    // Mark window for destruction first. This flag is checked by the render thread
    // and by HandleMouseClick after every callback, so they can bail out safely
    // without touching a half-destroyed vector.
    it->second->bWindowDestroy = true;

    // Null the renderer pointer so any in-flight Render() call that slips past the
    // bWindowDestroy check returns immediately on the !r guard.
    it->second->myRenderer = nullptr;

    // Clear all lambda callbacks on the live controls to break any circular
    // captures (e.g. [this] lambdas that reference the GUIManager). We do NOT
    // call controls.clear() here — doing so while the render thread or
    // HandleMouseClick may be iterating the same vector causes an access violation.
    // The vector is destroyed safely when the last shared_ptr to this window drops
    // (the render-thread snapshot holds one until end of frame).
    for (auto& control : it->second->controls) {
        control.onMouseBtnDown  = nullptr;
        control.onMouseBtnUp    = nullptr;
        control.onMouseOver     = nullptr;
        control.onMouseMove     = nullptr;
        control.onScroll        = nullptr;
        control.onSliderChanged = nullptr;
    }

    it->second->contentText.clear();

    // Remove from map — the shared_ptr ref-count drops but other holders
    // (render snapshot, the caller's stack) keep the object alive until they release.
    windows.erase(it);

    debug.logDebugMessage(LogLevel::LOG_INFO, L"GUIManager::RemoveWindow - Window '%s' successfully removed",
        std::wstring(localWindowName.begin(), localWindowName.end()).c_str());
}

void GUIManager::CloseAllWindows() {
    std::vector<std::string> names;
    {
        std::lock_guard<std::timed_mutex> lock(mutex);
        names.reserve(windows.size());
        for (const auto& [name, _] : windows)
            names.push_back(name);
    }
    for (const auto& name : names)
        RemoveWindow(name);
}

void GUIManager::OnWindowResize(int newWidth, int newHeight)
{
    auto menu = GetWindow("GameMenuWindow");
    if (!menu || menu->bWindowDestroy) return;

    // Move to correct right-edge position (screenWidth - menuWidth); MoveWindow applies delta to all controls.
    float newX = static_cast<float>(newWidth) - GAMEMENU_WINDOW_WIDTH;
    menu->MoveWindow(Vector2(newX, 0.0f), windows);

    // Update full-height panel to match new client height.
    menu->size.y = static_cast<float>(newHeight);
}

void GUIManager::Render() {
    if (!myRenderer) return;

    // Collect completed-fade callbacks to fire AFTER the mutex is released
    // so they can safely re-enter GUIManager methods without deadlocking.
    std::vector<std::function<void()>> completedCallbacks;

    // Build an owned-snapshot under the mutex so no concurrent RemoveWindow()
    // can free a window while we render it.  The lock is blocking (not try),
    // so the renderer thread waits the tiny fraction of a millisecond that
    // HandleAllInput or RemoveWindow may hold it — this eliminates the
    // starvation that try_to_lock caused when the renderer ran faster than
    // the message loop could win a single-shot race.
    std::vector<std::shared_ptr<GUIWindow>> snapshot;
    {
        std::lock_guard<std::timed_mutex> lock(mutex);

        // --- Tick all active window fades ---
        auto now = std::chrono::steady_clock::now();
        for (auto& [name, win] : windows) {
            if (!win || win->bWindowDestroy || !win->m_fade.active) continue;

            // Compute normalised progress [0, 1]
            float elapsed  = std::chrono::duration<float>(now - win->m_fade.startTime).count();
            float t        = (win->m_fade.duration > 0.0f)
                             ? std::clamp(elapsed / win->m_fade.duration, 0.0f, 1.0f)
                             : 1.0f;

            win->m_fadeAlpha = (win->m_fade.fadeType == GUIWindowFadeType::FadeIn)
                               ? t : (1.0f - t);

            if (t >= 1.0f) {
                // Fade finished
                win->m_fade.active = false;
                if (win->m_fade.fadeType == GUIWindowFadeType::FadeOut) {
                    // Hide the window and restore full alpha for the next show
                    win->isVisible   = false;
                    win->m_fadeAlpha = 1.0f;
                } else {
                    win->m_fadeAlpha = 1.0f;   // Ensure fully opaque after fade-in
                }
                // Queue callback for post-mutex dispatch
                if (win->m_fade.onComplete) {
                    completedCallbacks.push_back(std::move(win->m_fade.onComplete));
                    win->m_fade.onComplete = nullptr;
                }
            }
        }

        snapshot.reserve(windows.size());
        for (const auto& [name, window] : windows) {
            if (window && !window->bWindowDestroy && window->isVisible)
                snapshot.push_back(window);
        }
        #if defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS)
        {   // The largest zoom that still keeps every visible panel on screen (zoomed about the screen centre).
            const float cx = static_cast<float>(myRenderer->iOrigWidth) * 0.5f, cy = static_cast<float>(myRenderer->iOrigHeight) * 0.5f;
            float s = 2.6f;
            for (const auto& w : snapshot)
            {
                const float hx = (std::max)(std::fabs(w->position.x - cx), std::fabs(w->position.x + w->size.x - cx));
                const float hy = (std::max)(std::fabs(w->position.y - cy), std::fabs(w->position.y + w->size.y - cy));
                if (hx > 1.0f && hy > 1.0f) s = (std::min)(s, (std::min)(cx * 0.98f / hx, cy * 0.94f / hy));
            }
            m_uiScale.store((kGuiMobileZoom && !snapshot.empty()) ? (std::max)(1.0f, s) : 1.0f, std::memory_order_relaxed);
        }
        #endif
        // Render lowest zOrder first so the highest (topmost) window appears on top.
        std::sort(snapshot.begin(), snapshot.end(),
            [](const auto& a, const auto& b) { return a->zOrder < b->zOrder; });
    }  // mutex released before any rendering or callbacks

    // Fire completed-fade callbacks outside the mutex to prevent deadlocks
    for (auto& cb : completedCallbacks) {
        if (cb) cb();
    }

    for (const auto& window : snapshot) {
        if (!window->bWindowDestroy && window->isVisible)
            window->Render();
    }

    UpdateLanguage();                      // drawn last: the download screen covers every window
}

// LANGUAGE (translate.h).  The configured language is loaded at start-up and again whenever the options window has closed with another one.
// A language that is not on this machine is downloaded when the player picks it; a saved one that is missing at start-up gives English.
void GUIManager::UpdateLanguage()
{
    Translator& tr = Translator::Get();
    static bool started = false;
    if (!started)
    {
        started = true;
        tr.SetDirectory(AssetsDir / L"Lang");
        if (!tr.IsInstalled(config.myConfig.language)) { config.myConfig.language = "en"; config.saveConfig(); }
    }
    bool optionsOpen = false;
    {
        std::lock_guard<std::timed_mutex> lock(mutex);
        const auto it = windows.find("ConfigWindow");
        optionsOpen = it != windows.end() && it->second && !it->second->bWindowDestroy && it->second->isVisible;
    }
    if (!optionsOpen && tr.Code() != config.myConfig.language) tr.SetLanguage(config.myConfig.language);
    tr.Poll();

    const Translator::Progress dl = tr.Status();
    if (dl.state == Translator::Download::Idle) return;
    Renderer& r = *myRenderer;
    const bool failed = dl.state == Translator::Download::Failed;
    const float W = static_cast<float>(r.iOrigWidth), H = static_cast<float>(r.iOrigHeight);
    const float pw = W * 0.62f, ph = H * 0.30f, px = (W - pw) * 0.5f, py = (H - ph) * 0.5f;
    const float fs = H * 0.034f, bx = px + pw * 0.06f, bw = pw * 0.88f, by = py + ph * 0.48f, bh = ph * 0.14f;
    r.DrawRectangle(Vector2(0.0f, 0.0f), Vector2(W, H), MyColor(0, 0, 8, 220), true);
    r.DrawRectangle(Vector2(px, py), Vector2(pw, ph), MyColor(10, 14, 36, 250), true);
    r.DrawMyText((failed ? L"DOWNLOAD FAILED:  " : L"DOWNLOADING LANGUAGE:  ") + Translator::NameOf(dl.code), Vector2(bx, py + ph * 0.18f), MyColor(255, 255, 255, 255), fs);
    r.DrawRectangle(Vector2(bx, by), Vector2(bw, bh), MyColor(30, 40, 80, 255), true);
    if (!failed && dl.total > 0)
        r.DrawRectangle(Vector2(bx, by), Vector2(bw * (std::min)(1.0f, static_cast<float>(dl.done) / static_cast<float>(dl.total)), bh), MyColor(80, 220, 140, 255), true);
    r.DrawMyText(failed ? L"Check your internet connection.  Click to continue in English" : L"Click to cancel and stay in English",
                 Vector2(bx, py + ph * 0.72f), MyColor(180, 196, 240, 255), fs * 0.7f);
}

void GUIManager::HandleAllInput(const Vector2& screenPosition, bool& isLeftClick) {
    // A zoomed panel (see Render) takes the touch mapped back to its own unzoomed coordinates.
    Vector2 mousePosition = screenPosition;
    const float uiScale = UiScale();
    if (uiScale > 1.0f && myRenderer)
    {
        const float cx = static_cast<float>(myRenderer->iOrigWidth) * 0.5f, cy = static_cast<float>(myRenderer->iOrigHeight) * 0.5f;
        mousePosition.x = cx + (screenPosition.x - cx) / uiScale;
        mousePosition.y = cy + (screenPosition.y - cy) / uiScale;
    }
    // Use a timed lock: wait up to 8 ms for the mutex.  A plain try_to_lock
    // loses to the renderer thread (which holds this mutex briefly every frame)
    // causing permanent input starvation.  8 ms is short enough to keep
    // WndProc responsive but long enough to survive normal renderer contention.
    std::unique_lock<std::timed_mutex> lock(mutex, std::chrono::milliseconds(8));
    if (!lock.owns_lock()) {
        debug.logDebugMessage(LogLevel::LOG_WARNING, L"GUIManager::HandleAllInput - Could not acquire mutex, skipping input handling");
        return;
    }

    // Derive the button-down edge from the held flag. Only the edge may start a
    // new control press; held frames can only continue the existing capture.
    const bool pressEdge = isLeftClick && !m_prevLeftDown;
    m_prevLeftDown = isLeftClick;

    // The language download screen is modal: a click cancels it (back to English) and nothing underneath sees the input.
    if (Translator::Get().Status().state != Translator::Download::Idle)
    {
        if (pressEdge) { Translator::Get().CancelDownload(); config.myConfig.language = "en"; config.saveConfig(); }
        return;
    }

    // Create a snapshot of valid windows to avoid iterator invalidation
    std::vector<std::pair<std::string, std::shared_ptr<GUIWindow>>> validWindows;
    validWindows.reserve(windows.size());

    // Determine whether any modal window is currently active.
    // If so, only that window may receive input — all others are blocked.
    bool anyModal = false;
    for (const auto& windowPair : windows) {
        if (windowPair.second && !windowPair.second->bWindowDestroy && !windowPair.second->m_closeRequested &&
            windowPair.second->isVisible && windowPair.second->isModal) {
            anyModal = true;
            break;
        }
    }

    for (const auto& windowPair : windows) {
        if (!windowPair.second || windowPair.second->bWindowDestroy || windowPair.second->m_closeRequested || !windowPair.second->isVisible)
            continue;
        if (anyModal && !windowPair.second->isModal)
            continue;
        validWindows.emplace_back(windowPair.first, windowPair.second);
    }

    // Sort topmost (highest zOrder) first so we can short-circuit input routing
    // as soon as the highest window in the stack claims the mouse position.
    std::sort(validWindows.begin(), validWindows.end(),
        [](const auto& a, const auto& b) { return a.second->zOrder > b.second->zOrder; });

    lock.unlock();

    if (validWindows.empty()) return;

    // --- Strict focused-window exclusive input model ---
    // The topmost (highest zOrder) visible window holds exclusive input focus.
    // ALL other windows receive NO input whatsoever — no hover, no clicks, no
    // callbacks.  Clicks outside the focused window's bounds are silently absorbed:
    // there is NO raise-to-front mechanism.  A window gains focus only when it is
    // created (CreateMyWindow assigns m_nextZOrder++) or explicitly brought to front
    // via BringWindowToFront() (e.g. ConsoleWindow::Toggle).  This guarantees that
    // no control on a background window can ever fire while a foreground window is
    // open, on ALL render pipelines.

    auto& focusedWin = *validWindows[0].second;

    bool mouseInFocused =
        mousePosition.x >= focusedWin.position.x &&
        mousePosition.x <= focusedWin.position.x + focusedWin.size.x &&
        mousePosition.y >= focusedWin.position.y &&
        mousePosition.y <= focusedWin.position.y + focusedWin.size.y;

    // An open ComboBox dropdown may hang outside the window rect (e.g. a combo at
    // the bottom of a dialog). Its panel still belongs to the focused window.
    if (!mouseInFocused) {
        for (const auto& c : focusedWin.controls) {
            if (c.type != GUIControlType::ComboBox || !c.isVisible || !c.isDropdownOpen) continue;
            const int   rows  = std::min(c.dropdownMaxRows, static_cast<int>(c.items.size()));
            const float iH    = static_cast<float>(c.listItemHeight > 0 ? c.listItemHeight : 22);
            const float dropY = c.position.y + c.size.y;
            if (mousePosition.x >= c.position.x && mousePosition.x <= c.position.x + c.size.x &&
                mousePosition.y >= dropY && mousePosition.y <= dropY + static_cast<float>(rows) * iH + 4.0f) {
                mouseInFocused = true;
                break;
            }
        }
    }

    // Continue feeding mouse-move to the focused window during an in-progress drag
    // or slider interaction so the gesture does not freeze when the cursor leaves.
    bool hasActiveInteraction = focusedWin.isDragging ||
                                focusedWin.m_captureIndex >= 0 ||
                                focusedWin.m_customCapture;

    if (mouseInFocused || hasActiveInteraction) {
        try {
            bool clickConsumed = false;
            focusedWin.HandleMouseClick(mousePosition, isLeftClick, pressEdge, this, clickConsumed);

            // Custom hit-test extension (e.g. console scrollbar) — called only when the
            // press began on no registered GUIControl, so a control drag can never leak
            // into the custom handler (and vice versa).
            if (isLeftClick && mouseInFocused && focusedWin.m_customCapture && focusedWin.onCustomMouseInput)
                focusedWin.onCustomMouseInput(mousePosition.x, mousePosition.y);

            focusedWin.HandleMouseMove(mousePosition, windows);
        }
        catch (const std::exception& e) {
            debug.logDebugMessage(LogLevel::LOG_ERROR,
                L"GUIManager::HandleAllInput - Exception in focused window '%s': %s",
                std::wstring(validWindows[0].first.begin(), validWindows[0].first.end()).c_str(),
                std::wstring(e.what(), e.what() + strlen(e.what())).c_str());
        }
    } else {
        // Mouse is outside the focused window with no active interaction.
        // Clear hover and release stale states; the click is absorbed — nothing fires.
        for (auto& ctrl : focusedWin.controls) {
            ctrl.isHovered = false;
            ctrl.hoverIndex = -1;
            if (pressEdge && ctrl.type == GUIControlType::ComboBox)
                ctrl.isDropdownOpen = false;               // click-away dismisses an open dropdown
        }
        if (!isLeftClick) {
            focusedWin.isDragging = false;
            for (auto& ctrl : focusedWin.controls)
                ctrl.isPressed = false;
            focusedWin.ClearPointerCapture();
        }
    }

    // Background windows: strip all hover and release stale interactions.
    // They receive zero input — guaranteed.
    for (size_t i = 1; i < validWindows.size(); ++i) {
        if (!validWindows[i].second || validWindows[i].second->bWindowDestroy) continue;
        auto& bgWin = *validWindows[i].second;
        for (auto& ctrl : bgWin.controls)
            ctrl.isHovered = false;
        if (!isLeftClick) {
            bgWin.isDragging = false;
            for (auto& ctrl : bgWin.controls)
                ctrl.isPressed = false;
            bgWin.ClearPointerCapture();
        }
    }
}

void GUIManager::HandleInput(const std::string& windowName, const Vector2& mousePosition, bool& isLeftClick) {
    std::shared_ptr<GUIWindow> window = GetWindow(windowName);
    if (!window || !window->isVisible || window->bWindowDestroy) return;

    const bool pressEdge = isLeftClick && !m_prevLeftDown;
    m_prevLeftDown = isLeftClick;

    bool clickConsumed = false;
    window->HandleMouseClick(mousePosition, isLeftClick, pressEdge, this, clickConsumed);
    window->HandleMouseMove(mousePosition, windows);
}

void GUIManager::SetWindowVisibility(const std::string& name, bool isVisible) {
    std::shared_ptr<GUIWindow> window = GetWindow(name);
    if (window) {
        window->isVisible = isVisible;

        std::snprintf(buffer, sizeof(buffer), "Window '%s' visibility set to %d.\n", name.c_str(), isVisible);
        debug.Log(buffer);
    }
    else {
        std::snprintf(buffer, sizeof(buffer), "Window '%s' does not exist!\n", name.c_str());
        debug.Log(buffer);
    }
}

std::shared_ptr<GUIWindow> GUIManager::GetWindow(const std::string& name) {
    auto it = windows.find(name);
    if (it != windows.end()) {
        return it->second;
    }
    std::snprintf(buffer, sizeof(buffer), "Window '%s' not found.\n", name.c_str());
    return std::shared_ptr<GUIWindow>();
}

std::shared_ptr<GUIWindow> GUIManager::GetFocusedWindow() {
    std::unique_lock<std::timed_mutex> lock(mutex, std::chrono::milliseconds(8));
    if (!lock.owns_lock()) return nullptr;
    std::shared_ptr<GUIWindow> focused;
    int maxZ = -1;
    for (const auto& [name, win] : windows) {
        if (win && !win->bWindowDestroy && win->isVisible && win->zOrder > maxZ) {
            maxZ = win->zOrder;
            focused = win;
        }
    }
    return focused;
}

void GUIManager::BringWindowToFront(const std::string& name) {
    std::lock_guard<std::timed_mutex> lock(mutex);
    auto it = windows.find(name);
    if (it != windows.end() && it->second && !it->second->bWindowDestroy)
        it->second->zOrder = m_nextZOrder++;
}

void GUIManager::ApplyWindowFade(GUIWindowFadeType winfadeType, float overTimePeriod, const std::string& windowName) {
    ApplyWindowFadeCallback(winfadeType, overTimePeriod, windowName, nullptr);
}

void GUIManager::ApplyWindowFadeCallback(GUIWindowFadeType winfadeType, float overTimePeriod, const std::string& windowName, std::function<void()> callback) {
    std::lock_guard<std::timed_mutex> lock(mutex);
    auto it = windows.find(windowName);
    if (it == windows.end() || !it->second || it->second->bWindowDestroy) {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"ApplyWindowFadeCallback - Window not found or already destroyed");
        return;
    }

    auto& win           = *it->second;

    // Vector windows use the procedural close choreography instead of the
    // generic opacity-only fade.  Keep the callback contract intact, but let
    // Render() select the seeded shutter/collapse/scan/ring style and animate
    // it for the full transition.  Graphic/dialog windows retain the legacy
    // fade semantics.
    if (win.IsVectorWindow() && winfadeType == GUIWindowFadeType::FadeOut) {
        win.m_closeRequested = true;
        win.m_fade.active = true;
        win.m_fade.fadeType = GUIWindowFadeType::FadeOut;
        win.m_fade.duration = std::max(0.42f,
            0.48f + static_cast<float>(win.vectorSeed % 4u) * 0.08f);
        win.m_fade.startTime = std::chrono::steady_clock::now();
        win.m_fade.onComplete = std::move(callback);
        win.m_fadeAlpha = 1.0f;
        win.isVisible = true;
        return;
    }

    win.m_fade.active   = true;
    win.m_fade.fadeType = winfadeType;
    win.m_fade.duration = overTimePeriod;
    win.m_fade.startTime= std::chrono::steady_clock::now();
    win.m_fade.onComplete = std::move(callback);

    if (winfadeType == GUIWindowFadeType::FadeIn) {
        // Start fully transparent and make window visible so it appears this frame
        win.m_closeRequested = false;
        win.m_fadeAlpha = 0.0f;
        win.isVisible   = true;
    } else {
        // Start fully opaque; the tick will hide the window once alpha reaches 0
        win.m_fadeAlpha = 1.0f;
        win.isVisible   = true;
    }
}

void GUIManager::HandleChar(wchar_t c) {
    // WM_CHAR also delivers control codes (Backspace 0x08, Tab 0x09, Enter 0x0D,
    // Esc 0x1B, DEL 0x7F). Those are handled by the dedicated key routes, so they
    // must never be inserted into text as characters.
    if (c < 32 || c == 127) return;

    auto focused = GetFocusedWindow();
    if (!focused) return;
    if (focused->onCharInput) {
        focused->onCharInput(c);
        return;
    }

    // Default engine behaviour: type into the focused TextInput, so a TextInput
    // works in any window without the window registering its own char handler.
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::TextInput || !ctrl.isFocused || !ctrl.isVisible) continue;
        if (static_cast<int>(ctrl.inputText.size()) >= ctrl.maxInputLength) return;
        ctrl.cursorPos = std::clamp(ctrl.cursorPos, 0, static_cast<int>(ctrl.inputText.size()));
        ctrl.inputText.insert(ctrl.inputText.begin() + ctrl.cursorPos, c);
        ++ctrl.cursorPos;
        if (ctrl.onTextChanged) ctrl.onTextChanged(ctrl.inputText);
        return;
    }
}

void GUIManager::HandleBackspace() {
    auto focused = GetFocusedWindow();
    if (!focused) return;
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::TextInput || !ctrl.isFocused) continue;
        ctrl.cursorPos = std::clamp(ctrl.cursorPos, 0, static_cast<int>(ctrl.inputText.size()));
        if (ctrl.cursorPos > 0 && !ctrl.inputText.empty()) {
            ctrl.inputText.erase(ctrl.cursorPos - 1, 1);
            --ctrl.cursorPos;
            if (ctrl.onTextChanged) ctrl.onTextChanged(ctrl.inputText);
        }
        return;
    }
    if (focused->onBackspace)
        focused->onBackspace();
}

void GUIManager::HandleDelete() {
    auto focused = GetFocusedWindow();
    if (!focused) return;
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::TextInput || !ctrl.isFocused) continue;
        if (ctrl.cursorPos < static_cast<int>(ctrl.inputText.size())) {
            ctrl.inputText.erase(ctrl.cursorPos, 1);
            if (ctrl.onTextChanged) ctrl.onTextChanged(ctrl.inputText);
        }
        return;
    }
}

void GUIManager::HandleArrowLeft() {
    auto focused = GetFocusedWindow();
    if (!focused) return;
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::TextInput || !ctrl.isFocused) continue;
        if (ctrl.cursorPos > 0)
            --ctrl.cursorPos;
        return;
    }
    if (focused->onArrowLeft)
        focused->onArrowLeft();
}

void GUIManager::HandleArrowRight() {
    auto focused = GetFocusedWindow();
    if (!focused) return;
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::TextInput || !ctrl.isFocused) continue;
        if (ctrl.cursorPos < static_cast<int>(ctrl.inputText.size()))
            ++ctrl.cursorPos;
        return;
    }
    if (focused->onArrowRight)
        focused->onArrowRight();
}

void GUIManager::HandleEnter() {
    auto focused = GetFocusedWindow();
    if (focused && focused->onEnter)
        focused->onEnter();
}

void GUIManager::HandleMouseWheel(int delta) {
    auto focused = GetFocusedWindow();
    if (!focused) return;

    // An open ComboBox dropdown is the topmost surface, so it takes the wheel first.
    // delta is positive = scroll up (decrease offset), negative = scroll down.
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::ComboBox || !ctrl.isVisible || !ctrl.isDropdownOpen) continue;
        const int total   = static_cast<int>(ctrl.items.size());
        const int maxRows = std::min(ctrl.dropdownMaxRows, total);
        ctrl.listScrollOffset = std::clamp(
            ctrl.listScrollOffset + ((delta > 0) ? -3 : 3), 0, std::max(0, total - maxRows));
        ctrl.hoverIndex = -1;                              // row under cursor changed; refreshed on next move
        return;
    }

    // If the focused window has registered its own wheel handler, use it.
    if (focused->onMouseWheel) {
        focused->onMouseWheel(delta);
        return;
    }

    // Otherwise try to scroll the first visible ListBox in that window.
    for (auto& ctrl : focused->controls) {
        if (ctrl.type != GUIControlType::ListBox || !ctrl.isVisible) continue;
        const int iH    = ctrl.listItemHeight > 0 ? ctrl.listItemHeight : 22;
        const int vis   = static_cast<int>(ctrl.size.y / static_cast<float>(iH));
        const int total = static_cast<int>(ctrl.items.size());
        int step        = (delta > 0) ? -3 : 3;          // 3-row scroll per tick
        ctrl.listScrollOffset = std::clamp(
            ctrl.listScrollOffset + step, 0, std::max(0, total - vis));
        break;                                             // only scroll the first ListBox
    }
}

void GUIWindow::HandleMouseMove(const Vector2& mousePosition, const std::unordered_map<std::string, std::shared_ptr<GUIWindow>>& allWindows) {
    if (bWindowDestroy || !isVisible) return;
    if (m_fade.active) return;

    for (size_t ci = 0; ci < controls.size(); ++ci) {
        if (bWindowDestroy) break;
        auto& control = controls[ci];

        // Exclusive capture: while the button is held, only the capturing control
        // may hover, drag or fire callbacks. Everything else is inert.
        if (m_mouseHeld && static_cast<int>(ci) != m_captureIndex) {
            control.isHovered = false;
            continue;
        }

        bool isMouseOver =
            mousePosition.x >= control.position.x &&
            mousePosition.x <= control.position.x + control.size.x &&
            mousePosition.y >= control.position.y &&
            mousePosition.y <= control.position.y + control.size.y;

        control.isHovered = isMouseOver;

        switch (control.type)
        {
            case GUIControlType::TitleBar:
            {
                if ((isDragging) && (this->type != GUIWindowType::Dialog))
                {
                    Vector2 delta = mousePosition - dragStartMousePosition;
                    Vector2 newPos = dragStartPosition + delta;
                    MoveWindow(newPos, allWindows); 
                }

                break;
            }

            case GUIControlType::Button:
            {
                // Locked by a parent option: no hover highlight, no hover callback
                if (control.isDisabled) { control.isHovered = false; break; }
                if (isMouseOver)
                {
                   if (control.onMouseOver) control.onMouseOver();
                }

                break;
            }

            case GUIControlType::HSlider:
            {
                // Sole owner of HSlider value updates (press and drag) so each mouse
                // event fires onSliderChanged exactly once.
                if (control.isVisible && control.isPressed && !control.isReadOnly && !control.isDisabled) {
                    const float knobW  = HSLIDER_KNOB_WIDTH;
                    float usableW = control.size.x - knobW;
                    if (usableW > 0.0f) {
                        float t = std::clamp(
                            (mousePosition.x - control.position.x - knobW * 0.5f) / usableW,
                            0.0f, 1.0f);
                        control.sliderValue = control.sliderMin + t * (control.sliderMax - control.sliderMin);
                        if (control.onSliderChanged) control.onSliderChanged(control.sliderValue);
                    }
                }
                break;
            }

            case GUIControlType::Scrollbar:
            {
                // Sole owner of Scrollbar position updates (press and drag) so onScroll
                // fires once per mouse event.
                if (control.isPressed) {
                    int newPosition = static_cast<int>(mousePosition.y - control.position.y);
                    UpdateScrollbar(newPosition);
                }
                break;
            }

            case GUIControlType::ToggleSlider:
                break;  // click-only control, no drag logic

            case GUIControlType::Panel:
                break;  // decorative only

            case GUIControlType::TextInput:
                break;  // cursor placement handled in HandleMouseClick

            case GUIControlType::ListBox:
            {
                // Continue scrollbar thumb drag while button is held
                if (control.isPressed && control.isActive) {
                    const int   total = static_cast<int>(control.items.size());
                    const int   vis   = static_cast<int>(control.size.y /
                        static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22));
                    float maxScr  = static_cast<float>(total - vis);
                    if (maxScr > 0.0f) {
                        float delta   = mousePosition.y - control.sliderValue;
                        control.sliderValue = mousePosition.y;
                        float trackH  = control.size.y - 2.0f;
                        float iHf     = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
                        float thumbH  = std::max(20.0f, trackH * (static_cast<float>(vis) / static_cast<float>(total)));
                        float step    = (maxScr / std::max(1.0f, trackH - thumbH)) * delta;
                        float newOff  = std::clamp(
                            static_cast<float>(control.listScrollOffset) + step,
                            0.0f, maxScr);
                        control.listScrollOffset = static_cast<int>(std::round(newOff));
                    }
                }
                break;
            }

            case GUIControlType::ComboBox:
            {
                // Track which dropdown row is under the cursor for hover highlighting
                control.hoverIndex = -1;
                if (!control.isVisible || !control.isDropdownOpen) break;
                const int   total   = static_cast<int>(control.items.size());
                const int   maxRows = std::min(control.dropdownMaxRows, total);
                const float iH      = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
                const float dropY   = control.position.y + control.size.y;
                if (mousePosition.x >= control.position.x &&
                    mousePosition.x <= control.position.x + control.size.x &&
                    mousePosition.y >= dropY + 2.0f &&
                    mousePosition.y <  dropY + 2.0f + static_cast<float>(maxRows) * iH) {
                    int row = static_cast<int>((mousePosition.y - dropY - 2.0f) / iH);
                    if (row >= 0 && row < maxRows)
                        control.hoverIndex = control.listScrollOffset + row;
                }
                break;
            }

            default:
                break;
        }
    }
}

void GUIWindow::ClearPointerCapture() {
    m_captureIndex  = -1;
    m_customCapture = false;
    m_mouseHeld     = false;
}

// Returns the index of the single control that should own a press at mousePosition:
// the topmost (last drawn) visible, interactive control under the cursor. An open
// ComboBox dropdown is drawn above everything, so its panel takes priority.
// Returns -1 when the press lands on no interactive control.
int GUIWindow::FindPressTarget(const Vector2& mousePosition) const {
    auto inRect = [&](const Vector2& p, const Vector2& s) {
        return mousePosition.x >= p.x && mousePosition.x <= p.x + s.x &&
               mousePosition.y >= p.y && mousePosition.y <= p.y + s.y;
    };

    // Open dropdown panels first (rendered in a final pass on top of all controls)
    for (int i = static_cast<int>(controls.size()) - 1; i >= 0; --i) {
        const auto& c = controls[i];
        if (c.type != GUIControlType::ComboBox || !c.isVisible || !c.isDropdownOpen) continue;
        const int   total   = static_cast<int>(c.items.size());
        const int   maxRows = std::min(c.dropdownMaxRows, total);
        const float iH      = static_cast<float>(c.listItemHeight > 0 ? c.listItemHeight : 22);
        const float dropH   = static_cast<float>(maxRows) * iH + 4.0f;
        if (inRect(c.position, c.size) ||
            inRect(Vector2(c.position.x, c.position.y + c.size.y), Vector2(c.size.x, dropH)))
            return i;
    }

    for (int i = static_cast<int>(controls.size()) - 1; i >= 0; --i) {
        const auto& c = controls[i];
        if (!c.isVisible) continue;
        switch (c.type) {
            case GUIControlType::None:
            case GUIControlType::Panel:
            case GUIControlType::TextArea:
                continue;                                   // decorative / non-interactive
            case GUIControlType::HSlider:
                if (c.isReadOnly || c.isDisabled) continue; // display-only gauge / locked by parent option
                break;
            case GUIControlType::ToggleSlider:
                if (c.isDisabled) continue;                 // locked by parent option
                break;
            case GUIControlType::Button:
                if (c.isDisabled) continue;                 // locked by parent option (e.g. Game Menu recording entry below 60 fps)
                break;
            default:
                break;
        }
        // Scissored content outside the clip rect is not visible, so it cannot be hit
        if (c.clipContent && m_hasClip && !inRect(m_clipPos, m_clipSize)) continue;
        if (inRect(c.position, c.size)) return i;
    }
    return -1;
}

void GUIWindow::HandleMouseClick(const Vector2& mousePosition, bool& isLeftClick, bool pressEdge, GUIManager* guiMgr, bool& clickConsumed) {
    if (bWindowDestroy) return;
    if (m_fade.active) return;

    m_mouseHeld = isLeftClick;
    if (m_captureIndex >= static_cast<int>(controls.size()))
        m_captureIndex = -1;                                // controls were rebuilt mid-gesture

    // On the button-down edge, pick the ONE control that owns this gesture.
    // Held frames never pick a new owner, so dragging across other controls
    // can never press, toggle, focus or drag them.
    int pressTarget = -1;
    if (pressEdge) {
        m_captureIndex  = -1;
        pressTarget     = FindPressTarget(mousePosition);
        m_customCapture = (pressTarget < 0);                // blank-area press -> onCustomMouseInput owns it
    }

    // Pre-pass: close any open ComboBox whose click lands outside both its main
    // rect AND its open dropdown panel so the dropdown dismisses properly.
    if (pressEdge) {
        for (auto& ctrl : controls) {
            if (ctrl.type != GUIControlType::ComboBox || !ctrl.isDropdownOpen) continue;
            // Main box rect
            bool inMain = (mousePosition.x >= ctrl.position.x &&
                           mousePosition.x <= ctrl.position.x + ctrl.size.x &&
                           mousePosition.y >= ctrl.position.y &&
                           mousePosition.y <= ctrl.position.y + ctrl.size.y);
            // Dropdown rect (below the control)
            const int   total    = static_cast<int>(ctrl.items.size());
            const int   maxRows  = std::min(ctrl.dropdownMaxRows, total);
            const float iH       = static_cast<float>(ctrl.listItemHeight > 0 ? ctrl.listItemHeight : 22);
            const float dropH    = static_cast<float>(maxRows) * iH + 4.0f;
            float dropY          = ctrl.position.y + ctrl.size.y;
            bool inDrop = (mousePosition.x >= ctrl.position.x &&
                           mousePosition.x <= ctrl.position.x + ctrl.size.x &&
                           mousePosition.y >= dropY &&
                           mousePosition.y <= dropY + dropH);
            if (!inMain && !inDrop) {
                ctrl.isDropdownOpen = false;
            }
        }
    }

    for (size_t ci = 0; ci < controls.size(); ++ci) {
        auto& control = controls[ci];
        const int idx = static_cast<int>(ci);

        // Exclusive capture gate: while the button is down, only the press target
        // (on the edge) or the capturing control (on held frames) is processed.
        // Release frames run for every control so stale press states are cleared;
        // only the control that actually holds isPressed can fire on release.
        if (isLeftClick && idx != (pressEdge ? pressTarget : m_captureIndex)) {
            control.isHovered = false;
            continue;
        }

        bool isMouseOver =
            mousePosition.x >= control.position.x &&
            mousePosition.x <= control.position.x + control.size.x &&
            mousePosition.y >= control.position.y &&
            mousePosition.y <= control.position.y + control.size.y;

        control.isHovered = isMouseOver;

        switch (control.type) {
        case GUIControlType::TitleBar:
        {
            if (isMouseOver && isLeftClick && !isDragging) {
                // Start dragging
                isDragging = true;
                dragStartMousePosition = mousePosition;
                dragStartPosition = position;
                control.isPressed = true;
            #if defined(PLATFORM_WINDOWS)
                SetCapture(hwnd); // capture the mouse
            #endif
                // Linux: no SetCapture — the drag still works while the pointer
                // stays over the window; a real XGrabPointer is Phase B polish.
            }
            else if (!isLeftClick && isDragging) {
                // Stop dragging
                isDragging = false;
                control.isPressed = false;
            #if defined(PLATFORM_WINDOWS)
                ReleaseCapture(); // release mouse capture
            #endif
            }
            break;
        }

        case GUIControlType::Button:
        {
            if (control.isDisabled) { control.isPressed = false; break; }   // locked by parent option — never fires
            if (isMouseOver && isLeftClick) {
                if (!control.isPressed) {
                    // Guard: skip if another control already claimed this click this frame,
                    // or if the 1-second cross-frame cooldown is still active.
                    if (!clickConsumed && (!guiMgr || !guiMgr->IsClickCoolingDown())) {
                        control.isPressed = true;
                        clickConsumed = true;
                        if (guiMgr) guiMgr->AcquireClickLock();
                        if (control.onMouseBtnDown) control.onMouseBtnDown();
                        // The callback may have called RemoveWindow on this window
                        // (e.g. a close button). If so, stop iterating immediately —
                        // continuing would access the now-destroyed controls vector.
                        if (bWindowDestroy) return;
                    }
                }
            }
            else if (isMouseOver && !isLeftClick && control.isPressed) {
                // Button released while still over the control — completed click.
                // Up always fires for the control that owns isPressed; also marks consumed
                // so other windows cannot simultaneously claim the release.
                control.isPressed = false;
                clickConsumed = true;
                if (control.onMouseBtnUp) control.onMouseBtnUp();
                if (bWindowDestroy) return;
            }
            else if (!isLeftClick) {
                // Released outside the control — cancel press without firing
                control.isPressed = false;
            }
            break;
        }

        case GUIControlType::Scrollbar:
        {
            if (isLeftClick) {
                if (isMouseOver && !control.isPressed && !clickConsumed) {
                    control.isPressed = true;
                    clickConsumed = true;
                    // No click cooldown: press-edge capture already stops cross-window bleed.
                #if defined(PLATFORM_WINDOWS)
                    SetCapture(hwnd);
                #endif
                    if (control.onMouseBtnDown) control.onMouseBtnDown();
                    if (bWindowDestroy) return;
                }
                // Position updates are applied by HandleMouseMove (runs right after
                // this call) so onScroll fires once per mouse event, not twice.
            } else {
                if (control.isPressed) {
                    control.isPressed = false;
                #if defined(PLATFORM_WINDOWS)
                    ReleaseCapture();
                #endif
                    if (control.onMouseBtnUp) control.onMouseBtnUp();
                }
            }
            break;
        }

        case GUIControlType::HSlider:
        {
            if (!control.isVisible || control.isReadOnly) break;
            if (control.isDisabled) { control.isPressed = false; control.isActive = false; break; }
            if (isMouseOver && isLeftClick && !control.isPressed) {
                control.isPressed = true;
                control.isActive  = true;                   // gold knob while dragging
                // Deactivate every other slider on this window
                for (auto& other : controls)
                    if (&other != &control && other.type == GUIControlType::HSlider)
                        other.isActive = false;
                // The value itself is applied by HandleMouseMove (runs right after
                // this call) so onSliderChanged fires once per mouse event.
            }
            else if (!isLeftClick) {
                control.isPressed = false;
                control.isActive  = false;                  // drag finished
            }
            break;
        }

        case GUIControlType::ToggleSlider:
        {
            if (!control.isVisible) break;
            if (control.isDisabled) { control.isPressed = false; break; }
            if (isMouseOver && isLeftClick) {
                if (!control.isPressed) {
                    control.isPressed   = true;
                    control.sliderValue = (control.sliderValue >= 0.5f) ? 0.0f : 1.0f;
                    if (control.onSliderChanged) control.onSliderChanged(control.sliderValue);
                }
            }
            else if (!isLeftClick) {
                control.isPressed = false;
            }
            break;
        }

        // Panel controls are purely decorative — no click handling needed.
        case GUIControlType::Panel:
            break;

        case GUIControlType::TextInput:
        {
            if (!control.isVisible) break;
            if (isMouseOver && isLeftClick) {
                if (!control.isPressed && !clickConsumed) {
                    control.isPressed   = true;
                    clickConsumed       = true;
                    // No click cooldown: press-edge capture already stops cross-window bleed.

                    // Give keyboard focus to this TextInput; strip it from every other
                    for (auto& other : controls)
                        if (&other != &control && other.type == GUIControlType::TextInput)
                            other.isFocused = false;
                    control.isFocused = true;

                    // Position cursor at the click point
                    const float fs     = control.lblFontSize > 0.0f ? control.lblFontSize : 12.0f;
                    const float textX  = control.position.x + 6.0f;
                    float runX         = textX;
                    int   newCursor    = 0;
                    for (int ci = 0; ci < (int)control.inputText.size(); ++ci) {
                        float cw = myRenderer ? myRenderer->GetCharacterWidth(control.inputText[ci], fs, control.bold) : fs * 0.6f;
                        if (mousePosition.x < runX + cw * 0.5f) break;
                        runX += cw;
                        newCursor = ci + 1;
                    }
                    control.cursorPos = newCursor;
                }
            }
            else if (!isLeftClick) {
                control.isPressed = false;
            }
            break;
        }

        case GUIControlType::ListBox:
        {
            if (!control.isVisible) break;
            const float sbW  = 12.0f;
            const float iH   = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
            const float sbX  = control.position.x + control.size.x - sbW - 1.0f;
            const int   total= static_cast<int>(control.items.size());
            const int   vis  = static_cast<int>(control.size.y / iH);

            bool inScrollbar = (isMouseOver &&
                                mousePosition.x >= sbX &&
                                total > vis);

            if (isLeftClick) {
                if (isMouseOver && !clickConsumed) {
                    if (!control.isPressed) {
                        control.isPressed = true;
                        clickConsumed     = true;
                        // No click cooldown: press-edge capture already stops cross-window bleed.

                        if (inScrollbar) {
                            // Start scrollbar thumb drag
                            control.isActive    = true;
                            control.sliderValue = mousePosition.y;  // drag anchor Y
                        #if defined(PLATFORM_WINDOWS)
                            SetCapture(hwnd);
                        #endif
                        } else {
                            // Item selection
                            control.isActive = false;
                            int clicked = control.listScrollOffset +
                                          static_cast<int>((mousePosition.y - control.position.y) / iH);
                            if (clicked >= 0 && clicked < total) {
                                control.selectedIndex = clicked;
                                if (control.onSelectionChanged)
                                    control.onSelectionChanged(control.selectedIndex);
                            }
                        }
                    } else if (control.isActive) {
                        // Continue scrollbar drag in the same press
                        float delta    = mousePosition.y - control.sliderValue;
                        control.sliderValue = mousePosition.y;
                        float maxScr   = static_cast<float>(total - vis);
                        if (maxScr > 0.0f) {
                            float trackH  = control.size.y - 2.0f;
                            float thumbH  = std::max(20.0f, trackH * (float(vis) / float(total)));
                            float step    = (maxScr / std::max(1.0f, trackH - thumbH)) * delta;
                            float newOff  = std::clamp(
                                static_cast<float>(control.listScrollOffset) + step,
                                0.0f, maxScr);
                            control.listScrollOffset = static_cast<int>(std::round(newOff));
                        }
                    }
                }
            } else {
                if (control.isPressed) {
                    control.isPressed = false;
                    if (control.isActive) {
                        control.isActive = false;
                    #if defined(PLATFORM_WINDOWS)
                        ReleaseCapture();
                    #endif
                    }
                }
            }
            break;
        }

        case GUIControlType::ComboBox:
        {
            if (!control.isVisible) break;

            const int   total   = static_cast<int>(control.items.size());
            const int   maxRows = std::min(control.dropdownMaxRows, total);
            const float iH      = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
            const float dropY   = control.position.y + control.size.y;
            const float dropH   = static_cast<float>(maxRows) * iH + 4.0f;

            // The open dropdown panel lies BELOW the control's own rect, so it needs
            // its own hit-test; isMouseOver alone can never reach the item rows.
            const bool inDrop = control.isDropdownOpen &&
                mousePosition.x >= control.position.x &&
                mousePosition.x <= control.position.x + control.size.x &&
                mousePosition.y >= dropY &&
                mousePosition.y <= dropY + dropH;

            // SCROLL BAR (right edge of the open list): press or drag to move through it; the list stays open
            if (inDrop && isLeftClick && total > maxRows && maxRows > 0 && mousePosition.x >= control.position.x + control.size.x - 16.0f) {
                const float k = std::clamp((mousePosition.y - dropY) / dropH, 0.0f, 1.0f);
                control.listScrollOffset = std::clamp(static_cast<int>(k * static_cast<float>(total - maxRows) + 0.5f), 0, total - maxRows);
                control.hoverIndex = -1;
                control.isPressed  = false;
                clickConsumed      = true;
                break;
            }

            if ((isMouseOver || inDrop) && isLeftClick) {
                if (!control.isPressed && !clickConsumed) {
                    control.isPressed = true;
                    clickConsumed     = true;
                    // No click cooldown: press-edge capture already stops cross-window bleed.

                    if (!control.isDropdownOpen) {
                        // Open the dropdown, scrolled so the current selection is visible
                        control.isDropdownOpen = true;
                        control.hoverIndex     = -1;
                        const int maxOff = std::max(0, total - maxRows);
                        if (control.selectedIndex >= 0 && maxRows > 0)
                            control.listScrollOffset = std::clamp(control.selectedIndex - maxRows + 1, 0, maxOff);
                        else
                            control.listScrollOffset = 0;
                    } else {
                        if (inDrop) {
                            // Clicked an item row (rows start 2px below the panel top)
                            int row = static_cast<int>((mousePosition.y - dropY - 2.0f) / iH);
                            int item = control.listScrollOffset + row;
                            if (row >= 0 && row < maxRows && item >= 0 && item < total) {
                                control.selectedIndex = item;
                                if (control.onSelectionChanged)
                                    control.onSelectionChanged(control.selectedIndex);
                                if (bWindowDestroy) return;
                            }
                        }
                        // Clicking the closed box again, or choosing an item, closes it
                        control.isDropdownOpen = false;
                        control.hoverIndex     = -1;
                    }
                }
            }
            else if (!isLeftClick) {
                control.isPressed = false;
            }
            break;
        }

        default:
            break;
        }

        // Claim exclusive capture once the target has accepted the press.
        // A target that refuses (e.g. click cooldown) captures nothing, and the
        // rest of this held gesture is then ignored by every control.
        if (bWindowDestroy) return;
        if (pressEdge && idx == pressTarget && ci < controls.size() && controls[ci].isPressed)
            m_captureIndex = idx;
    }

    // Button released: the gesture is over, nothing owns the pointer any more.
    if (!isLeftClick) {
        m_captureIndex  = -1;
        m_customCapture = false;
    }
}

void GUIWindow::MoveWindow(const Vector2& newPosition, const std::unordered_map<std::string, std::shared_ptr<GUIWindow>>& allWindows) 
{
    const float screenWidth = renderer->iOrigWidth;
    const float screenHeight = renderer->iOrigHeight;

    Vector2 constrainedPosition = newPosition;

    // --- Snap to screen edges ---
    if (abs(constrainedPosition.x) <= SNAP_THRESHOLD) {
        constrainedPosition.x = 0.0f;
    }
    else if (abs(screenWidth - (constrainedPosition.x + size.x)) <= SNAP_THRESHOLD) {
        constrainedPosition.x = screenWidth - size.x;
    }

    if (abs(constrainedPosition.y) <= SNAP_THRESHOLD) {
        constrainedPosition.y = 0.0f;
    }
    else if (abs(screenHeight - (constrainedPosition.y + size.y)) <= SNAP_THRESHOLD) {
        constrainedPosition.y = screenHeight - size.y;
    }

    // --- Snap to peer windows ---
    for (const auto& [name, peer] : allWindows) {
        if (!peer || peer.get() == this || peer->bWindowDestroy || !peer->isVisible)
            continue;

        Vector2 peerPos = peer->position;
        Vector2 peerSize = peer->size;

        // Snap left edge to peer's right
        if (abs((constrainedPosition.x) - (peerPos.x + peerSize.x)) <= SNAP_THRESHOLD) {
            constrainedPosition.x = peerPos.x + peerSize.x;
        }
        // Snap right edge to peer's left
        else if (abs((constrainedPosition.x + size.x) - peerPos.x) <= SNAP_THRESHOLD) {
            constrainedPosition.x = peerPos.x - size.x;
        }

        // Snap top edge to peer's bottom
        if (abs((constrainedPosition.y) - (peerPos.y + peerSize.y)) <= SNAP_THRESHOLD) {
            constrainedPosition.y = peerPos.y + peerSize.y;
        }
        // Snap bottom edge to peer's top
        else if (abs((constrainedPosition.y + size.y) - peerPos.y) <= SNAP_THRESHOLD) {
            constrainedPosition.y = peerPos.y - size.y;
        }
    }

    // Clamp as fallback
    constrainedPosition.x = std::max(0.0f, std::min(constrainedPosition.x, screenWidth - size.x));
    constrainedPosition.y = std::max(0.0f, std::min(constrainedPosition.y, screenHeight - size.y));

    Vector2 delta = constrainedPosition - position;

    if (delta.x != 0 || delta.y != 0) {
        position = constrainedPosition;
        for (auto& control : controls) {
            control.position += delta;
        }

        // Clip rectangles use screen coordinates too. Keep the content
        // viewport attached to the moved frame or the body will be clipped at
        // its original location after a vector window drag.
        if (m_hasClip) {
            m_clipPos += delta;
        }
    }
}

void GUIWindow::UpdateScrollbar(int newPosition) {
    scrollPosition = newPosition;
    if (scrollPosition < 0) scrollPosition = 0;
    if (scrollPosition > maxScrollPosition) scrollPosition = maxScrollPosition;

    // Calculate thumb size based on maxScrollPosition
    float thumbSize = 0.0f;
    if (maxScrollPosition > 0) {
        // Adjust thumb size based on the number of scrollable lines
        thumbSize = static_cast<float>(size.y) / (maxScrollPosition + 1);
    }
    else {
        // If no scrolling, thumb size matches the scrollbar size
        thumbSize = size.y;
    }

    // Ensure thumb size is within reasonable bounds
    thumbSize = std::max(thumbSize, 20.0f); // Minimum thumb size
    thumbSize = std::min(thumbSize, size.y); // Maximum thumb size

    // Fire scroll event
    for (size_t ci = 0; ci < controls.size(); ++ci) {
        auto& control = controls[ci];
        if (control.type == GUIControlType::Scrollbar && control.onScroll) {
            control.onScroll(scrollPosition);
        }
    }
}

// Calculate maxScrollPosition based on wrapped text height
void GUIWindow::CalculateScrollbarRange(float FontSize) {
    if (!myRenderer) return;
//    float textHeight = myRenderer->CalculateTextHeight(contentText, FontSize);
    maxScrollPosition = 0;
//    maxScrollPosition = static_cast<int>(textHeight - contentAreaSize.y);
    if (maxScrollPosition < 0) maxScrollPosition = 0; // Ensure it's not negative
}

// Helper function to wrap text
std::wstring GUIWindow::WrapText(const std::wstring& text, float maxWidth, float FontSize) {
    if (!myRenderer || maxWidth <= 0.0f) return text;

    // Word wrap: break at the last space that fits; hard-break words wider than
    // the whole line. Existing newlines are preserved.
    std::wstring wrappedText;
    std::wstring currentLine;
    float currentWidth = 0.0f;
    size_t lastSpace   = std::wstring::npos;         // index into currentLine

    auto measure = [&](const std::wstring& s) {
        float w = 0.0f;
        for (wchar_t c : s) w += myRenderer->GetCharacterWidth(c, FontSize);
        return w;
    };

    for (wchar_t ch : text) {
        if (ch == L'\n') {
            wrappedText += currentLine + L"\n";
            currentLine.clear();
            currentWidth = 0.0f;
            lastSpace    = std::wstring::npos;
            continue;
        }

        float charWidth = myRenderer->GetCharacterWidth(ch, FontSize);
        if (!currentLine.empty() && currentWidth + charWidth > maxWidth) {
            if (lastSpace != std::wstring::npos) {
                // Break at the last space; carry the partial word to the next line
                wrappedText += currentLine.substr(0, lastSpace) + L"\n";
                currentLine  = currentLine.substr(lastSpace + 1);
                currentWidth = measure(currentLine);
            } else {
                // Single word longer than the line: hard break
                wrappedText += currentLine + L"\n";
                currentLine.clear();
                currentWidth = 0.0f;
            }
            lastSpace = std::wstring::npos;
            if (ch == L' ' && currentLine.empty()) continue;   // no leading space on a new line
        }

        if (ch == L' ') lastSpace = currentLine.size();
        currentLine  += ch;
        currentWidth += charWidth;
    }

    if (!currentLine.empty()) {
        wrappedText += currentLine;
    }

    return wrappedText;
}

void GUIWindow::RenderPanel(Renderer* r, float time) {
    VectorWindowParams p = panelStyle;
    p.x = position.x; p.y = position.y; p.w = size.x; p.h = size.y; p.time = time; p.silent = true;
    // Opening grows the frame over 0.45 s; closing runs the same animation backwards from the fade alpha.
    const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - panelOpened).count();
    p.open = m_closeRequested ? GUIAnim::Clamp01(m_fadeAlpha) : GUIAnim::Clamp01(age / 0.45f);
    GUIManager::DrawVectorWindow(*r, p);
    if (onCustomRender) {
        try { onCustomRender(r); }
        catch (...) {
            // Per-frame path: intentionally silent to avoid flooding the log; the frame has already been drawn.
        }
    }
}

void GUIWindow::Render() {
    // Snapshot myRenderer into a local so a concurrent RemoveWindow() nulling
    // the member cannot cause a null-ptr crash mid-frame.
    Renderer* r = myRenderer;
    if (!isVisible || !r || bWindowDestroy) return;
    if (!r->bIsInitialized.load() ||
        threadManager.threadVars.bIsShuttingDown.load() ||
        threadManager.threadVars.bSettingFullScreen.load() ||
        threadManager.threadVars.bIsResizing.load()) return;

    // Fade alpha helper — scales a colour's alpha channel by the current window
    // opacity so all draw calls honour the fade state across all render pipelines.
    auto fc = [this](MyColor c) -> MyColor {
        c.a = static_cast<uint8_t>(c.a * m_fadeAlpha);
        return c;
    };

    // Pre-render hook — draw drop shadows or other geometry that must appear
    // behind the window background and all controls.
    if (onPreRender) {
        try { onPreRender(r); }
        catch (...) {
            // Per-frame path: intentionally silent to avoid flooding the log; the window still renders.
        }
    }

    const bool vectorWindow = IsVectorWindow();
    const float vectorTime = static_cast<float>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()) * 0.001f;
    // Panel windows own their whole picture: the kit frame plus onCustomRender.
    if (type == GUIWindowType::Panel) {
        RenderPanel(r, vectorTime);
        return;
    }
    const uint32_t backgroundStyle = vectorSeed % 33u;
    // The same accent is reused by the frame and controls so the window
    // inherits the colour language of its chosen animated backdrop.
    const MyColor vectorAccent = (backgroundStyle >= 28u)
        ? MyColor(235, 150, 255, 255)
        : (backgroundStyle >= 24u)
            ? MyColor(105, 205, 255, 255)
            : (backgroundStyle >= 20u)
                ? MyColor(80, 225, 205, 255)
                : (backgroundStyle >= 16u)
                    ? MyColor(150, 125, 255, 255)
                    : MyColor(65, 190, 255, 255);

    // Vector windows own their background surface.  The fixed-count FX field
    // deliberately uses a stable name seed, so it feels random while remaining
    // deterministic for the lifetime of a window and allocation-free per frame.
    if (vectorWindow) {
        // FX particles and sweep lines are intentionally allowed to orbit the
        // whole panel, but never beyond it.  The clip is local to this pass so
        // the following controls can establish their own content clip.
        const float shadowPulse = 0.55f + 0.45f * FastTrig::Sin(vectorTime * 1.7f + static_cast<float>(vectorSeed & 31u));
        for (int layer = 5; layer >= 1; --layer) {
            const float spread = static_cast<float>(layer) * 3.0f;
            const uint8_t alpha = static_cast<uint8_t>(12.0f + shadowPulse * 7.0f + (5 - layer) * 3.0f);
            r->DrawRectangle(Vector2(position.x - spread, position.y - spread),
                Vector2(size.x + spread * 2.0f, size.y + spread * 2.0f),
                fc(MyColor(0, 4, 18, alpha)), true);
        }
        r->PushClipRect(position.x, position.y, size.x, size.y);
        r->DrawRectangle(position, size, fc(MyColor(
            static_cast<uint8_t>(2 + vectorAccent.r / 24),
            static_cast<uint8_t>(5 + vectorAccent.g / 32),
            static_cast<uint8_t>(14 + vectorAccent.b / 20), 246)), true);
        // A readable mid-layer keeps the backdrop visible behind dense vector
        // controls.  It is clipped to the panel and deliberately low-alpha so
        // the animation reads as depth rather than washing out the labels.
        const float sweep = std::fmod(vectorTime * 72.0f + static_cast<float>(vectorSeed & 127u), size.x + size.y) - size.y;
        for (int beam = 0; beam < 5; ++beam) {
            const float x = position.x + sweep + beam * (size.x + 18.0f) * 0.24f;
            r->DrawLine(x, position.y + size.y, x + size.y * 0.32f, position.y,
                fc(MyColor(vectorAccent.r, vectorAccent.g, vectorAccent.b, 78)), 2.0f, true);
        }
        const float pulse = 0.5f + 0.5f * FastTrig::Sin(vectorTime * 2.1f + static_cast<float>(vectorSeed & 15u));
        for (int band = 0; band < 4; ++band) {
            const float y = position.y + size.y * (0.18f + band * 0.22f) + FastTrig::Sin(vectorTime * 1.25f + band) * 4.0f;
            r->DrawLine(position.x + 8.0f, y, position.x + size.x - 8.0f, y,
                fc(MyColor(vectorAccent.r, vectorAccent.g, vectorAccent.b,
                    static_cast<uint8_t>(42.0f + pulse * 34.0f))), 1.5f, true);
        }
        const uint32_t seed = vectorSeed;
        for (int i = 0; i < 46; ++i) {
            const float fi = static_cast<float>(i);
            const float phase = static_cast<float>((seed >> (i & 15)) & 255u) * 0.0245436926f;
            const float px = position.x + size.x * (0.5f + 0.47f * FastTrig::Sin(phase + fi * 2.17f));
            const float py = position.y + size.y * (0.5f + 0.47f * FastTrig::Cos(phase * 1.31f + fi * 1.73f));
            const float twinkle = 0.5f + 0.5f * FastTrig::Sin(vectorTime * (0.8f + (i % 5) * 0.17f) + phase);
            const float radius = 0.8f + (i % 4) * 0.55f;
            r->DrawCircle(Vector2(px, py), radius,
                fc(MyColor(vectorAccent.r, static_cast<uint8_t>(vectorAccent.g * 0.55f + twinkle * 120.0f), vectorAccent.b,
                    static_cast<uint8_t>(42.0f + twinkle * 70.0f))), true);
            if ((i % 7) == 0) {
                const float drift = std::fmod(vectorTime * (18.0f + i), size.x + 80.0f) - 40.0f;
                r->DrawLine(position.x + drift, position.y + 2.0f,
                    position.x + drift + 22.0f, position.y + size.y - 2.0f,
                    fc(MyColor(52, 176, 255, 34)), 1.0f, true);
            }
        }
        // Background library: the seed chooses one of several lightweight
        // vector atmospheres on opening, while the shared stars remain the
        // common visual language for every window.
        if (backgroundStyle == 1u || backgroundStyle == 4u) {
            for (int ring = 0; ring < 5; ++ring) {
                const float rr = 20.0f + ring * 34.0f + std::fmod(vectorTime * 12.0f, 34.0f);
                r->DrawCircle(Vector2(position.x + size.x * 0.5f, position.y + size.y * 0.52f), rr,
                    fc(MyColor(35, 150, 255, static_cast<uint8_t>(12 + ring * 3))), false);
            }
        } else if (backgroundStyle == 2u || backgroundStyle == 5u) {
            for (int beam = 0; beam < 7; ++beam) {
                const float u = std::fmod(vectorTime * (24.0f + beam * 3.0f) + beam * 41.0f, size.x + 100.0f) - 50.0f;
                r->DrawLine(position.x + u, position.y + size.y,
                    position.x + u + size.y * 0.32f, position.y,
                    fc(MyColor(95, 190, 255, 18)), 1.0f, true);
            }
        } else if (backgroundStyle == 3u) { // waveform grid
            for (int row = 0; row < 9; ++row) {
                const float y = position.y + size.y * (row + 1) / 10.0f;
                for (int seg = 0; seg < 18; ++seg) {
                    const float x0 = position.x + size.x * seg / 18.0f;
                    const float x1 = position.x + size.x * (seg + 1) / 18.0f;
                    const float y0 = y + FastTrig::Sin(vectorTime * 1.4f + seg * 0.7f + row) * 5.0f;
                    const float y1 = y + FastTrig::Sin(vectorTime * 1.4f + (seg + 1) * 0.7f + row) * 5.0f;
                    r->DrawLine(x0, y0, x1, y1, fc(MyColor(40, 170, 235, 22)), 1.0f, true);
                }
            }
        } else if (backgroundStyle == 6u) { // rotating radar sweep
            const float a = vectorTime * 0.7f;
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int ring = 1; ring <= 4; ++ring) r->DrawCircle(Vector2(cx, cy), ring * 26.0f, fc(MyColor(40, 155, 220, 20)), false);
            r->DrawLine(cx, cy, cx + FastTrig::Cos(a) * size.x, cy + FastTrig::Sin(a) * size.y, fc(MyColor(70, 225, 255, 65)), 1.0f, true);
        } else if (backgroundStyle == 7u) { // falling data rain
            for (int col = 0; col < 18; ++col) {
                const float x = position.x + (col + 0.5f) * size.x / 18.0f;
                const float y = position.y + std::fmod(vectorTime * (18.0f + col) + col * 29.0f, size.y + 30.0f) - 30.0f;
                r->DrawLine(x, y, x, y + 12.0f + (col % 4) * 5.0f, fc(MyColor(55, 205, 170, 34)), 1.0f, true);
            }
        } else if (backgroundStyle == 8u) { // hex lattice
            for (int row = -1; row < 8; ++row) for (int col = -1; col < 14; ++col) {
                const float x = position.x + col * 38.0f + ((row & 1) ? 19.0f : 0.0f);
                const float y = position.y + row * 32.0f;
                r->DrawLine(x, y, x + 14.0f, y, fc(MyColor(55, 130, 215, 18)), 1.0f, true);
                r->DrawLine(x + 14.0f, y, x + 21.0f, y + 12.0f, fc(MyColor(55, 130, 215, 18)), 1.0f, true);
            }
        } else if (backgroundStyle == 9u) { // breathing vertical columns
            for (int col = 0; col < 16; ++col) {
                const float h = 18.0f + (0.5f + 0.5f * FastTrig::Sin(vectorTime * 1.8f + col * 0.55f)) * size.y * 0.42f;
                r->DrawRectangle(Vector2(position.x + col * size.x / 16.0f, position.y + size.y - h),
                    Vector2(size.x / 16.0f - 2.0f, h), fc(MyColor(30, 105, 190, 15)), true);
            }
        } else if (backgroundStyle == 10u) { // orbiting nodes
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int node = 0; node < 8; ++node) {
                const float a = vectorTime * (0.4f + node * 0.03f) + node * 0.785f;
                const float rr = 28.0f + node * 10.0f;
                r->DrawCircle(Vector2(cx + FastTrig::Cos(a) * rr, cy + FastTrig::Sin(a) * rr * 0.55f), 2.0f + node % 2, fc(MyColor(110, 220, 255, 90)), true);
            }
        } else if (backgroundStyle == 11u) { // diagonal lattice
            for (int line = -8; line < 18; ++line) {
                const float x = position.x + line * 34.0f + std::fmod(vectorTime * 15.0f, 34.0f);
                r->DrawLine(x, position.y, x + size.y * 0.5f, position.y + size.y, fc(MyColor(75, 135, 230, 20)), 1.0f, true);
            }
        } else if (backgroundStyle == 12u) { // pulsing central core
            const float core = 8.0f + (0.5f + 0.5f * FastTrig::Sin(vectorTime * 2.3f)) * 22.0f;
            r->DrawCircle(Vector2(position.x + size.x * 0.5f, position.y + size.y * 0.5f), core, fc(MyColor(55, 170, 255, 30)), true);
            r->DrawCircle(Vector2(position.x + size.x * 0.5f, position.y + size.y * 0.5f), core + 8.0f, fc(MyColor(80, 220, 255, 35)), false);
        } else if (backgroundStyle == 13u) { // side-to-side energy ribbons
            for (int ribbon = 0; ribbon < 5; ++ribbon) {
                const float y = position.y + size.y * (ribbon + 1) / 6.0f;
                const float off = FastTrig::Sin(vectorTime * 1.1f + ribbon) * 18.0f;
                r->DrawLine(position.x, y + off, position.x + size.x * 0.5f, y - off,
                    fc(MyColor(105, 145, 255, 24)), 1.0f, true);
                r->DrawLine(position.x + size.x * 0.5f, y - off, position.x + size.x, y + off,
                    fc(MyColor(65, 220, 255, 24)), 1.0f, true);
            }
        } else if (backgroundStyle == 14u) { // starburst rays
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int ray = 0; ray < 20; ++ray) {
                const float a = ray * 0.31415926f + vectorTime * 0.18f;
                r->DrawLine(cx, cy, cx + FastTrig::Cos(a) * size.x, cy + FastTrig::Sin(a) * size.y,
                    fc(MyColor(85, 175, 255, 15)), 1.0f, true);
            }
        } else if (backgroundStyle == 15u) { // slow horizontal scan bands
            for (int band = 0; band < 12; ++band) {
                const float y = position.y + std::fmod(vectorTime * 22.0f + band * size.y / 12.0f, size.y);
                r->DrawRectangle(Vector2(position.x, y), Vector2(size.x, 1.0f), fc(MyColor(65, 180, 255, 22)), true);
            }
        } else if (backgroundStyle == 16u) { // perspective launch tunnel
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            const float z = std::fmod(vectorTime * 0.35f, 1.0f);
            for (int ring = 0; ring < 7; ++ring) {
                const float q = std::fmod(z + ring / 7.0f, 1.0f);
                const float w = 10.0f + q * size.x * 0.72f, h = 8.0f + q * size.y * 0.72f;
                r->DrawLine(cx - w, cy - h, cx + w, cy - h, fc(MyColor(65, 190, 255, 24)), 1.0f, true);
                r->DrawLine(cx + w, cy - h, cx + w, cy + h, fc(MyColor(65, 190, 255, 24)), 1.0f, true);
                r->DrawLine(cx + w, cy + h, cx - w, cy + h, fc(MyColor(65, 190, 255, 24)), 1.0f, true);
                r->DrawLine(cx - w, cy + h, cx - w, cy - h, fc(MyColor(65, 190, 255, 24)), 1.0f, true);
            }
        } else if (backgroundStyle == 17u) { // vortex spiral
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int arm = 0; arm < 3; ++arm) for (int seg = 0; seg < 18; ++seg) {
                const float a0 = vectorTime * 0.55f + arm * 2.094f + seg * 0.24f;
                const float a1 = a0 + 0.24f;
                const float r0 = 5.0f + seg * 7.0f, r1 = r0 + 7.0f;
                r->DrawLine(cx + FastTrig::Cos(a0) * r0, cy + FastTrig::Sin(a0) * r0,
                    cx + FastTrig::Cos(a1) * r1, cy + FastTrig::Sin(a1) * r1, fc(MyColor(130, 100, 255, 22)), 1.0f, true);
            }
        } else if (backgroundStyle == 18u) { // triangular hologram facets
            for (int facet = 0; facet < 12; ++facet) {
                const float a = facet * 0.52f + vectorTime * 0.25f;
                const float x = position.x + size.x * (0.5f + 0.42f * FastTrig::Cos(a));
                const float y = position.y + size.y * (0.5f + 0.42f * FastTrig::Sin(a));
                r->DrawLine(x, y, position.x + size.x * 0.5f, position.y + size.y * 0.5f,
                    fc(MyColor(65, 205, 255, 28)), 1.0f, true);
            }
        } else if (backgroundStyle == 19u) { // dual rotating arcs
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int seg = 0; seg < 16; ++seg) {
                const float a = vectorTime * 0.8f + seg * 0.39f;
                r->DrawLine(cx + FastTrig::Cos(a) * 26.0f, cy + FastTrig::Sin(a) * 18.0f,
                    cx + FastTrig::Cos(a + 0.18f) * 26.0f, cy + FastTrig::Sin(a + 0.18f) * 18.0f,
                    fc(MyColor(80, 220, 245, 40)), 2.0f, true);
            }
        } else if (backgroundStyle == 20u) { // pulsing circuit traces
            for (int trace = 0; trace < 9; ++trace) {
                const float y = position.y + (trace + 1) * size.y / 10.0f;
                const float x = position.x + std::fmod(vectorTime * (14.0f + trace) + trace * 31.0f, size.x);
                r->DrawLine(position.x, y, x, y, fc(MyColor(55, 190, 230, 20)), 1.0f, true);
                r->DrawLine(x, y, x + 12.0f, y - 8.0f, fc(MyColor(95, 235, 255, 42)), 1.0f, true);
                r->DrawCircle(Vector2(x + 12.0f, y - 8.0f), 2.0f, fc(MyColor(120, 245, 255, 75)), true);
            }
        } else if (backgroundStyle == 21u) { // rotating compass rose
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f, a = vectorTime * 0.4f;
            for (int spoke = 0; spoke < 8; ++spoke) {
                const float t = a + spoke * 0.785f;
                r->DrawLine(cx, cy, cx + FastTrig::Cos(t) * size.x * 0.38f, cy + FastTrig::Sin(t) * size.y * 0.38f,
                    fc(MyColor(80, 165, 255, 28)), 1.0f, true);
            }
        } else if (backgroundStyle == 22u) { // cascading prism bars
            for (int bar = 0; bar < 10; ++bar) {
                const float x = position.x + std::fmod(vectorTime * (22.0f + bar * 2.0f) + bar * 43.0f, size.x + 70.0f) - 35.0f;
                r->DrawLine(x, position.y + size.y, x + 32.0f, position.y,
                    fc(MyColor(static_cast<uint8_t>(55 + bar * 12), 150, 255, 24)), 2.0f, true);
            }
        } else if (backgroundStyle == 23u) { // layered interference field
            for (int row = 0; row < 18; ++row) {
                const float y = position.y + row * size.y / 18.0f;
                const float amp = 4.0f + (row % 4) * 2.0f;
                r->DrawLine(position.x, y + FastTrig::Sin(vectorTime * 2.0f + row) * amp,
                    position.x + size.x, y + FastTrig::Cos(vectorTime * 1.7f + row * 0.6f) * amp,
                    fc(MyColor(85, 150, 240, 18)), 1.0f, true);
            }
        } else if (backgroundStyle == 24u) { // recursive mandala petals
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int layer = 0; layer < 4; ++layer) for (int petal = 0; petal < 12; ++petal) {
                const float a = vectorTime * (0.15f + layer * 0.04f) + petal * 0.5236f;
                const float rr = 16.0f + layer * 24.0f;
                const float px = cx + FastTrig::Cos(a) * rr, py = cy + FastTrig::Sin(a) * rr;
                r->DrawCircle(Vector2(px, py), 4.0f + layer * 1.5f, fc(MyColor(120, 90, 255, 25)), false);
                r->DrawLine(cx, cy, px, py, fc(MyColor(70, 180, 255, 22)), 1.0f, true);
            }
        } else if (backgroundStyle == 25u) { // plasma ribbon field
            for (int ribbon = 0; ribbon < 6; ++ribbon) {
                const float base = position.y + size.y * (ribbon + 1) / 7.0f;
                for (int seg = 0; seg < 20; ++seg) {
                    const float x0 = position.x + size.x * seg / 20.0f;
                    const float x1 = position.x + size.x * (seg + 1) / 20.0f;
                    const float y0 = base + FastTrig::Sin(vectorTime * 1.7f + seg * 0.45f + ribbon) * (8.0f + ribbon);
                    const float y1 = base + FastTrig::Sin(vectorTime * 1.7f + (seg + 1) * 0.45f + ribbon) * (8.0f + ribbon);
                    r->DrawLine(x0, y0, x1, y1, fc(MyColor(80, static_cast<uint8_t>(150 + ribbon * 12), 255, 30)), 2.0f, true);
                }
            }
        } else if (backgroundStyle == 26u) { // perspective horizon grid
            const float horizon = position.y + size.y * 0.42f;
            for (int line = 0; line < 12; ++line) {
                const float q = static_cast<float>(line + 1) / 12.0f;
                const float y = horizon + q * q * size.y * 0.58f;
                r->DrawLine(position.x, y, position.x + size.x, y, fc(MyColor(55, 145, 240, 26)), 1.0f, true);
            }
            for (int ray = -8; ray <= 8; ++ray)
                r->DrawLine(position.x + size.x * 0.5f, horizon,
                    position.x + size.x * 0.5f + ray * size.x * 0.22f, position.y + size.y,
                    fc(MyColor(55, 175, 255, 22)), 1.0f, true);
        } else if (backgroundStyle == 27u) { // flocking data motes
            for (int mote = 0; mote < 28; ++mote) {
                const float a = vectorTime * (0.25f + (mote % 5) * 0.06f) + mote * 1.17f;
                const float px = position.x + size.x * (0.5f + 0.43f * FastTrig::Sin(a + mote));
                const float py = position.y + size.y * (0.5f + 0.43f * FastTrig::Sin(a * 1.31f + mote * 0.4f));
                const float tx = px + FastTrig::Cos(a) * 9.0f, ty = py + FastTrig::Sin(a) * 9.0f;
                r->DrawLine(px, py, tx, ty, fc(MyColor(90, 235, 210, 42)), 1.0f, true);
                r->DrawCircle(Vector2(px, py), 1.0f + (mote % 3), fc(MyColor(120, 255, 230, 70)), true);
            }
        } else if (backgroundStyle == 28u) { // portal iris
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            for (int ring = 0; ring < 8; ++ring) {
                const float rr = 10.0f + ring * 17.0f + FastTrig::Sin(vectorTime * 1.2f + ring) * 4.0f;
                for (int arc = 0; arc < 6; ++arc) {
                    const float a0 = vectorTime * 0.55f + arc * 1.047f + ring * 0.13f;
                    const float a1 = a0 + 0.48f;
                    r->DrawLine(cx + FastTrig::Cos(a0) * rr, cy + FastTrig::Sin(a0) * rr,
                        cx + FastTrig::Cos(a1) * rr, cy + FastTrig::Sin(a1) * rr,
                        fc(MyColor(160, 90, 255, 34)), 1.5f, true);
                }
            }
        } else if (backgroundStyle == 29u) { // orbiting solar system
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f;
            r->DrawCircle(Vector2(cx, cy), 9.0f + FastTrig::Sin(vectorTime * 2.0f) * 2.0f, fc(MyColor(255, 170, 70, 75)), true);
            for (int orbit = 0; orbit < 4; ++orbit) {
                const float rr = 22.0f + orbit * 19.0f;
                r->DrawCircle(Vector2(cx, cy), rr, fc(MyColor(80, 150, 230, 22)), false);
                const float a = vectorTime * (0.5f - orbit * 0.06f) + orbit * 1.4f;
                r->DrawCircle(Vector2(cx + FastTrig::Cos(a) * rr, cy + FastTrig::Sin(a) * rr * 0.6f), 2.0f + orbit, fc(MyColor(115, 225, 255, 75)), true);
            }
        } else if (backgroundStyle == 30u) { // chromatic interference waves
            for (int wave = 0; wave < 5; ++wave) {
                const float phase = vectorTime * (1.0f + wave * 0.13f);
                for (int seg = 0; seg < 22; ++seg) {
                    const float x0 = position.x + size.x * seg / 22.0f, x1 = position.x + size.x * (seg + 1) / 22.0f;
                    const float y0 = position.y + size.y * (0.18f + wave * 0.16f) + FastTrig::Sin(phase + seg * 0.6f) * 12.0f;
                    const float y1 = position.y + size.y * (0.18f + wave * 0.16f) + FastTrig::Sin(phase + (seg + 1) * 0.6f) * 12.0f;
                    r->DrawLine(x0, y0, x1, y1, fc(MyColor(static_cast<uint8_t>(80 + wave * 30), 120, 255, 25)), 1.0f, true);
                }
            }
        } else if (backgroundStyle == 31u) { // rotating polyhedral cage
            const float cx = position.x + size.x * 0.5f, cy = position.y + size.y * 0.5f, a = vectorTime * 0.42f;
            const float pts[8][2] = { {-1,-1},{1,-1},{1,1},{-1,1},{-0.55f,-0.55f},{0.55f,-0.55f},{0.55f,0.55f},{-0.55f,0.55f} };
            for (int edge = 0; edge < 4; ++edge) {
                const int n = (edge + 1) & 3, in = edge + 4, inn = n + 4;
                const float x0 = cx + (pts[edge][0] * FastTrig::Cos(a) - pts[edge][1] * FastTrig::Sin(a)) * size.x * 0.25f;
                const float y0 = cy + (pts[edge][0] * FastTrig::Sin(a) + pts[edge][1] * FastTrig::Cos(a)) * size.y * 0.25f;
                const float x1 = cx + (pts[n][0] * FastTrig::Cos(a) - pts[n][1] * FastTrig::Sin(a)) * size.x * 0.25f;
                const float y1 = cy + (pts[n][0] * FastTrig::Sin(a) + pts[n][1] * FastTrig::Cos(a)) * size.y * 0.25f;
                r->DrawLine(x0, y0, x1, y1, fc(MyColor(70, 215, 255, 42)), 1.5f, true);
                (void)in; (void)inn;
            }
        } else if (backgroundStyle == 32u) { // high-score matrix dots
            // Port the high-score screen's falling matrix rhythm into the
            // reusable vector backdrop library.  Columns use deterministic
            // phases derived from the per-window seed, so this remains
            // allocation-free while every newly opened window gets a distinct
            // stream pattern.
            for (int column = 0; column < 30; ++column) {
                uint32_t h = vectorSeed ^ (static_cast<uint32_t>(column) * 0x9E3779B9u);
                h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15;
                const float phase = static_cast<float>(h & 0xFFFFu) / 65535.0f;
                const float speed = 0.18f + static_cast<float>((h >> 16) & 0xFFu) / 255.0f * 0.28f;
                const float head = position.y + std::fmod(vectorTime * speed * size.y + phase * (size.y + 40.0f), size.y + 40.0f) - 20.0f;
                const float x = position.x + (static_cast<float>(column) + 0.5f) * size.x / 30.0f;
                const int dots = 5 + static_cast<int>((h >> 24) & 7u);
                for (int dot = 0; dot < dots; ++dot) {
                    const float y = head - static_cast<float>(dot) * size.y * 0.032f;
                    if (y < position.y - 4.0f || y > position.y + size.y + 4.0f) continue;
                    const float trail = 1.0f - static_cast<float>(dot) / static_cast<float>(dots);
                    const float flicker = 0.72f + 0.28f * FastTrig::Sin(vectorTime * (3.0f + column * 0.07f) + phase * 6.2831853f + dot);
                    const float radius = 0.8f + (dot == 0 ? 1.0f : 0.35f);
                    r->DrawCircle(Vector2(x, y), radius,
                        fc(MyColor(static_cast<uint8_t>(45.0f + 65.0f * trail),
                                   static_cast<uint8_t>(185.0f + 70.0f * trail),
                                   static_cast<uint8_t>(105.0f + 75.0f * trail),
                                   static_cast<uint8_t>(18.0f + 105.0f * trail * flicker))), true);
                }
            }
        }
        r->PopClipRect();
    }
    // Render the background texture if it exists for ordinary windows.
    else if (backgroundTextureId != -1) {
        r->DrawTexture(backgroundTextureId, position, size,
                       fc(MyColor(255, 255, 255, 255)), true);
    }
    else {
        // Render the window background
        r->DrawRectangle(position, size, fc(backgroundColor), true);
    }

    // Render each control. Vector windows replace the stock button/slider
    // skins with retained, hit-test-compatible vector controls; callbacks and
    // input routing remain the same, so settings do not need a second model.
    // Controls marked clipContent=true are wrapped in a renderer scissor rect so that
    // content overflowing the bevel box (e.g. scrolled tab controls) is pixel-accurately
    // clipped.  The clip is pushed on the first visible clipContent control and popped
    // when the first subsequent visible non-clipContent control is hit (or at loop end),
    // so title bar, tab buttons, and bottom buttons are never scissored.
    bool clipActive = false;
    for (size_t ci = 0; ci < controls.size(); ++ci) {
        auto& control = controls[ci];
        // The render thread holds a snapshot shared_ptr so the window object stays
        // alive, but RemoveWindow can set bWindowDestroy while we are mid-loop.
        // Check each iteration so we never touch a control whose callbacks were
        // already nulled by RemoveWindow.
        if (bWindowDestroy) break;
        if (!control.isVisible) continue;

        // A vector window must never fall through to bitmap-backed skins,
        // including controls that use the generic TextArea/TitleBar paths.
        // Keep the source control metadata intact for input, but suppress
        // texture selection for this render pass.
        if (vectorWindow) {
            control.bgTextureId = int(BlitObj2DIndexType::NONE);
            control.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        }

        // Push clip rect the first time we hit a clipContent control
        if (control.clipContent && !clipActive && m_hasClip) {
            r->PushClipRect(m_clipPos.x, m_clipPos.y, m_clipSize.x, m_clipSize.y);
            clipActive = true;
        }
        // Pop clip rect when we leave the clipContent block
        else if (!control.clipContent && clipActive) {
            r->PopClipRect();
            clipActive = false;
        }

        // Hover highlighting belongs only to interactive controls.  The
        // vector window background, titlebar and decorative panels must keep
        // their stable animated chrome when the pointer passes over them.
        const bool hoverPaint = control.isHovered &&
            (control.type == GUIControlType::Button ||
             control.type == GUIControlType::HSlider ||
             control.type == GUIControlType::ToggleSlider ||
             control.type == GUIControlType::TextInput ||
             control.type == GUIControlType::ListBox ||
             control.type == GUIControlType::ComboBox);
        MyColor bgColor = hoverPaint ? control.hoverColor : control.bgColor;

        if (vectorWindow && (control.type == GUIControlType::Button ||
                             control.type == GUIControlType::HSlider ||
                             control.type == GUIControlType::ToggleSlider ||
                             control.type == GUIControlType::Panel)) {
            const float pulse = 0.5f + 0.5f * FastTrig::Sin(vectorTime * 2.2f + static_cast<float>(ci) * 0.41f);
            const float hoverPhase = vectorTime * (1.65f + static_cast<float>((vectorSeed + static_cast<uint32_t>(ci) * 13u) % 7u) * 0.11f)
                + static_cast<float>((vectorSeed >> (ci & 7u)) & 31u) * 0.17f;
            const float hoverPulse = control.isHovered && !control.isDisabled
                ? 0.5f + 0.5f * FastTrig::Sin(hoverPhase) : 0.0f;
            const float lift = control.isHovered ? (-2.0f - pulse) : 0.0f;
            const Vector2 drawPos(control.position.x, control.position.y + lift);
            // Vector controls are intentionally glass/transparent: the window's
            // animated backdrop remains visible through the control body.  The
            // shadow and perimeter energy still provide depth and a clear hit
            // target without restoring an opaque bitmap-style panel.
            const MyColor body = control.isDisabled
                ? fc(MyColor(22, 28, 42, 34))
                : fc(control.isHovered
                    ? MyColor(static_cast<uint8_t>(vectorAccent.r * 0.28f),
                              static_cast<uint8_t>(vectorAccent.g * (0.36f + hoverPulse * 0.20f)),
                              static_cast<uint8_t>(vectorAccent.b * (0.44f + hoverPulse * 0.20f)), 18)
                    : MyColor(12, 28, 52, 0));
            // Vector controls use layered geometry instead of bitmap skins:
            // a recessed body, animated perimeter energy and a crisp inner
            // highlight make the same control readable at every resolution.
                r->DrawRectangle(Vector2(control.position.x + 3.0f, control.position.y + 4.0f),
                Vector2(control.size.x - 4.0f, control.size.y - 3.0f), fc(MyColor(0, 0, 0, 42)), true);
            r->DrawRectangle(drawPos, control.size, body, true);
            const MyColor edge = fc(control.isDisabled
                ? MyColor(70, 78, 96, 140)
                : MyColor(static_cast<uint8_t>(vectorAccent.r * (0.55f + pulse * 0.35f)),
                          static_cast<uint8_t>(vectorAccent.g * (0.70f + pulse * 0.30f)),
                          vectorAccent.b, 220));
            // ToggleSlider supplies its own capsule and glass highlight below;
            // the generic top rails visually cut across that control, so leave
            // those two rails out while retaining the shared depth treatment
            // for buttons, panels, and ordinary sliders.
            if (control.type != GUIControlType::ToggleSlider) {
                r->DrawLine(drawPos.x, drawPos.y,
                    drawPos.x + control.size.x, drawPos.y, edge, 1.0f, true);
                r->DrawLine(drawPos.x + 3.0f, drawPos.y + 2.0f,
                    drawPos.x + control.size.x - 3.0f, drawPos.y + 2.0f,
                    fc(MyColor(170, 235, 255, 90)), 1.0f, true);
            }
            r->DrawLine(drawPos.x, drawPos.y + control.size.y - 1.0f,
                drawPos.x + control.size.x, drawPos.y + control.size.y - 1.0f,
                fc(MyColor(6, 18, 38, 230)), 1.0f, true);

            // Small, deterministic effect library.  Each control gets a
            // different family from the window seed; hover raises intensity
            // without changing geometry or input behaviour.
            const int effect = static_cast<int>((vectorSeed + static_cast<uint32_t>(ci) * 7u) % 10u);
            const float effectPower = control.isHovered ? (0.62f + hoverPulse * 0.38f) : 0.42f;
            const MyColor fx = fc(MyColor(vectorAccent.r, vectorAccent.g, vectorAccent.b,
                static_cast<uint8_t>((38.0f + pulse * 80.0f + hoverPulse * 54.0f) * effectPower)));
            const float ex = drawPos.x, ey = drawPos.y;
            const float ew = control.size.x, eh = control.size.y;
            switch (effect) {
            case 0: // travelling top/bottom scan
            {
                const float u = std::fmod(vectorTime * (0.18f + effectPower * 0.12f) + ci * 0.13f, 1.0f);
                const float sx = ex + u * ew;
                r->DrawLine(sx, ey + 2.0f, sx + 10.0f, ey + eh - 2.0f, fx, 1.0f, true);
                break;
            }
            case 1: // four animated corner brackets
                r->DrawLine(ex, ey, ex + 9.0f, ey, fx, 1.3f, true);
                r->DrawLine(ex, ey, ex, ey + 6.0f, fx, 1.3f, true);
                r->DrawLine(ex + ew, ey + eh, ex + ew - 9.0f, ey + eh, fx, 1.3f, true);
                r->DrawLine(ex + ew, ey + eh, ex + ew, ey + eh - 6.0f, fx, 1.3f, true);
                break;
            case 2: // central pulse marker
                r->DrawCircle(Vector2(ex + ew * 0.5f, ey + eh * 0.5f),
                    2.0f + pulse * 3.0f * effectPower, fx, false);
                break;
            case 3: // diagonal telemetry ticks
                r->DrawLine(ex + 4.0f, ey + eh - 3.0f, ex + 13.0f, ey + eh - 3.0f, fx, 1.0f, true);
                r->DrawLine(ex + ew - 13.0f, ey + 3.0f, ex + ew - 4.0f, ey + 3.0f, fx, 1.0f, true);
                break;
            case 4: // hover spark field
                if (control.isHovered) for (int spark = 0; spark < 4; ++spark) {
                    const float a = vectorTime * (1.4f + spark * 0.2f) + spark * 1.57f;
                    r->DrawCircle(Vector2(ex + ew * (0.18f + 0.64f * (0.5f + 0.5f * FastTrig::Sin(a))),
                                          ey + eh * (0.20f + 0.60f * (0.5f + 0.5f * FastTrig::Cos(a)))),
                        1.0f + 0.5f * pulse, fx, true);
                }
                break;
            case 5: // moving edge pulse
                r->DrawLine(ex + ew * (0.15f + 0.7f * pulse), ey + eh - 2.0f,
                    ex + ew * (0.25f + 0.7f * pulse), ey + eh - 2.0f, fx, 1.5f, true);
                break;
            case 6: // twin status LEDs
                r->DrawCircle(Vector2(ex + 5.0f, ey + eh * 0.5f), 1.5f + pulse, fx, true);
                r->DrawCircle(Vector2(ex + ew - 5.0f, ey + eh * 0.5f), 1.5f + (1.0f - pulse), fx, true);
                break;
            case 7: // stepped telemetry bars
                for (int bar = 0; bar < 4; ++bar)
                    r->DrawRectangle(Vector2(ex + ew - 18.0f + bar * 4.0f, ey + eh - 3.0f - (bar + 1) * 2.0f),
                        Vector2(2.0f, (bar + 1) * 2.0f), fx, true);
                break;
            case 8: // expanding hover reticle
                if (control.isHovered) {
                    const float rr = 3.0f + pulse * 5.0f;
                    r->DrawCircle(Vector2(ex + ew * 0.5f, ey + eh * 0.5f), rr, fx, false);
                    r->DrawLine(ex + ew * 0.5f - rr - 3.0f, ey + eh * 0.5f,
                        ex + ew * 0.5f - rr, ey + eh * 0.5f, fx, 1.0f, true);
                    r->DrawLine(ex + ew * 0.5f + rr, ey + eh * 0.5f,
                        ex + ew * 0.5f + rr + 3.0f, ey + eh * 0.5f, fx, 1.0f, true);
                }
                break;
            default: // diagonal data sweep
                r->DrawLine(ex + ew * pulse, ey + 2.0f, ex + ew * pulse - 12.0f, ey + eh - 2.0f, fx, 1.0f, true);
                r->DrawLine(ex + ew * pulse + 8.0f, ey + 2.0f, ex + ew * pulse - 4.0f, ey + eh - 2.0f, fx, 1.0f, true);
                break;
            }

            // Buttons get a second, breathing perimeter while hovered. The
            // seeded phase differs per control, so neighbouring buttons do not
            // pulse in lockstep or all flash at once.
            if (control.type == GUIControlType::Button && control.isHovered && !control.isDisabled) {
                const uint8_t hoverAlpha = static_cast<uint8_t>(70.0f + hoverPulse * 130.0f);
                const MyColor hoverEdge = fc(MyColor(86, 224, 255, hoverAlpha));
                r->DrawLine(ex + 1.0f, ey + 1.0f, ex + ew - 1.0f, ey + 1.0f, hoverEdge, 1.5f, true);
                r->DrawLine(ex + ew - 1.0f, ey + 1.0f, ex + ew - 1.0f, ey + eh - 1.0f, hoverEdge, 1.5f, true);
                r->DrawLine(ex + ew - 1.0f, ey + eh - 1.0f, ex + 1.0f, ey + eh - 1.0f, hoverEdge, 1.5f, true);
                r->DrawLine(ex + 1.0f, ey + eh - 1.0f, ex + 1.0f, ey + 1.0f, hoverEdge, 1.5f, true);
            }

            if (control.type == GUIControlType::Button || control.type == GUIControlType::Panel) {
                if (!control.label.empty())
                    GuiUiText(*r, control.label,
                        drawPos.x + control.size.x * 0.5f,
                        drawPos.y + control.size.y * 0.5f,
                        control.lblFontSize * 0.78f, fc(control.txtColor), true,
                        control.size.x - 10.0f);
            } else if (control.type == GUIControlType::ToggleSlider) {
                // Detailed vector toggle: a recessed capsule, state colour,
                // animated scan line, concentric illuminated thumb and a
                // tiny vector ON/OFF legend.  Hit testing remains the shared
                // ToggleSlider path, so no control semantics are duplicated.
                const bool on = control.sliderValue >= 0.5f;
                const float pad = (std::max)(3.0f, control.size.y * 0.12f);
                const float trackH = (std::max)(8.0f, control.size.y - pad * 2.0f);
                const float trackY = drawPos.y + (control.size.y - trackH) * 0.5f;
                const float radius = trackH * 0.5f;
                const float left = drawPos.x + radius;
                const float right = drawPos.x + control.size.x - radius;
                const MyColor track = control.isDisabled ? MyColor(28, 35, 52, 190)
                    : (on ? MyColor(20, 132, 112, 235) : MyColor(42, 53, 76, 235));
                r->DrawRectangle(Vector2(left, trackY), Vector2(right - left, trackH), fc(track), true);
                r->DrawCircle(Vector2(left, trackY + radius), radius, fc(track), true);
                r->DrawCircle(Vector2(right, trackY + radius), radius, fc(track), true);
                r->DrawLine(left, trackY + 1.0f, right, trackY + 1.0f,
                    fc(on ? MyColor(145, 255, 232, 170) : MyColor(130, 165, 210, 110)), 1.0f, true);
                const float kx = on ? right - radius : left;
                const float ky = trackY + radius;
                const float glow = control.isDisabled ? 0.0f : (0.35f + 0.25f * pulse);
                r->DrawCircle(Vector2(kx, ky), radius + 3.0f,
                    fc(on ? MyColor(40, 255, 210, static_cast<uint8_t>(35.0f + glow * 80.0f))
                         : MyColor(80, 150, 255, static_cast<uint8_t>(25.0f + glow * 60.0f))), true);
                r->DrawCircle(Vector2(kx + 1.2f, ky + 1.8f), radius * 0.86f,
                    fc(MyColor(0, 0, 0, 130)), true);
                r->DrawCircle(Vector2(kx, ky), radius * 0.86f,
                    fc(on ? MyColor(210, 255, 240, 255) : MyColor(190, 204, 232, 255)), true);
                r->DrawCircle(Vector2(kx - radius * 0.22f, ky - radius * 0.25f), radius * 0.34f,
                    fc(MyColor(255, 255, 255, 180)), true);
                r->DrawCircle(Vector2(kx, ky), radius * 0.86f,
                    fc(on ? MyColor(90, 255, 220, 210) : MyColor(120, 160, 220, 180)), false);
                MyVectorText::DrawUiText(*r, on ? L"ON" : L"OFF",
                    on ? drawPos.x + 5.0f : drawPos.x + control.size.x - 24.0f,
                    drawPos.y + control.size.y * 0.5f, (std::max)(7.0f, control.size.y * 0.30f),
                    fc(on ? MyColor(235, 255, 248, 255) : MyColor(200, 220, 245, 240)), false);
            } else {
                const float knobW = HSLIDER_KNOB_WIDTH;
                const float usable = (std::max)(1.0f, control.size.x - knobW);
                const float range = control.sliderMax - control.sliderMin;
                const float norm = range > 0.0001f ? std::clamp((control.sliderValue - control.sliderMin) / range, 0.0f, 1.0f) : 0.0f;
                const float kx = drawPos.x + norm * usable;
                const float cy = drawPos.y + control.size.y * 0.5f;
                r->DrawLine(control.position.x + knobW * 0.5f, cy,
                    control.position.x + control.size.x - knobW * 0.5f, control.position.y + control.size.y * 0.5f,
                    fc(MyColor(44, 116, 168, 210)), 4.0f, true);
                r->DrawLine(control.position.x + knobW * 0.5f, cy - 2.0f,
                    kx + knobW * 0.5f, cy - 2.0f, fc(MyColor(90, 225, 255, 180)), 2.0f, true);
                r->DrawCircle(Vector2(kx + knobW * 0.5f, cy), knobW * 0.56f,
                    fc(MyColor(0, 0, 0, 150)), true);
                // Layered light bands give the slider thumb a lit, glassy 3D
                // surface without textures or per-frame allocations.
                r->DrawCircle(Vector2(kx + knobW * 0.5f, cy), knobW * 0.50f,
                    fc(MyColor(30, 120, 180, 220)), true);
                r->DrawCircle(Vector2(kx + knobW * 0.5f, cy), knobW * 0.42f, edge, true);
                r->DrawCircle(Vector2(kx + knobW * 0.5f - knobW * 0.10f, cy - knobW * 0.12f),
                    knobW * 0.24f, fc(MyColor(190, 250, 255, 180)), true);
                r->DrawCircle(Vector2(kx + knobW * 0.36f, cy - knobW * 0.14f), knobW * 0.13f,
                    fc(MyColor(230, 255, 255, 200)), true);
            }
            continue;
        }

        switch (control.type) {
            case GUIControlType::Button: {
                if (control.useCircleShape) {
                    // Render button as a 3D filled circle with drop shadow
                    float cx = control.position.x + control.size.x * 0.5f;
                    float cy = control.position.y + control.size.y * 0.5f;
                    float radius = std::min(control.size.x, control.size.y) * 0.5f;
                    MyColor circleColor = control.isHovered ? control.hoverColor : control.bgColor;
                    // Drop shadow: slightly larger, offset down-right, semi-transparent black
                    r->DrawCircle(Vector2(cx + 2.5f, cy + 2.5f), radius + 1.0f,
                        fc(MyColor(0, 0, 0, 120)), true);
                    // Main circle fill
                    r->DrawCircle(Vector2(cx, cy), radius, fc(circleColor), true);
                    // Dark outline ring for definition
                    r->DrawCircle(Vector2(cx, cy), radius, fc(MyColor(0, 0, 0, 160)), false);
                    // 3D top-left shine: small bright highlight arc
                    r->DrawCircle(Vector2(cx - radius * 0.22f, cy - radius * 0.28f),
                        radius * 0.42f, fc(MyColor(255, 255, 255, 80)), true);
                    if (control.useShadowedText) {
                        r->DrawMyTextCentered(Translator::Get().Tr(control.label),
                            Vector2(control.position.x + 1.0f, control.position.y + 1.0f),
                            fc(control.shadowedTxtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                    }
                    r->DrawMyTextCentered(Translator::Get().Tr(control.label), control.position,
                        fc(control.txtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                    // Locked by a parent option: dim the whole button so it reads as unavailable
                    if (control.isDisabled) {
                        r->DrawRectangle(control.position, control.size, fc(MyColor(18, 18, 24, 170)), true);
                    }
                    break;
                }
                if (control.bgTextureId != -1)
                {
                    if (control.isHovered) {
                        // Hover: always fully opaque regardless of bgColor.a
                        r->DrawTexture(control.bgTextureHoverId, control.position, control.size, fc(MyColor(255, 255, 255, 255)), true);
                    }
                    else
                    {
                        // Default: use bgColor.a as the alpha tint so semi-transparent
                        // buttons (bgColor.a < 255) render at the correct opacity.
                        r->DrawTexture(control.bgTextureId, control.position, control.size,
                                       fc(MyColor(255, 255, 255, control.bgColor.a)), true);
                    }

                    // Pass the button's top-left corner and dimensions; DrawMyTextCentered
                    // measures the text itself and computes the true centre position.
                    if (control.useShadowedText)
                    {
                        r->DrawMyTextCentered(Translator::Get().Tr(control.label),
                            Vector2(control.position.x + 2.0f, control.position.y + 2.0f),
                            fc(control.shadowedTxtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                    }
                    r->DrawMyTextCentered(Translator::Get().Tr(control.label), control.position,
                        fc(control.txtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                    // Locked by a parent option: dim the whole button so it reads as unavailable
                    if (control.isDisabled) {
                        r->DrawRectangle(control.position, control.size, fc(MyColor(18, 18, 24, 170)), true);
                    }
                    break;
                }
                else
                {
                    // Draw the button background
                    r->DrawRectangle(control.position, control.size, fc(bgColor), true);

                    if (control.useShadowedText)
                    {
                        r->DrawMyTextCentered(Translator::Get().Tr(control.label),
                            Vector2(control.position.x + 2.0f, control.position.y + 2.0f),
                            fc(control.shadowedTxtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                    }
                    r->DrawMyTextCentered(Translator::Get().Tr(control.label), control.position,
                        fc(control.txtColor), control.lblFontSize, control.size.x, control.size.y, control.bold);
                }
                // Locked by a parent option: dim the whole button so it reads as unavailable
                if (control.isDisabled) {
                    r->DrawRectangle(control.position, control.size, fc(MyColor(18, 18, 24, 170)), true);
                }
                break;
            }

            case GUIControlType::TextArea: {
                if (control.bgTextureId != -1)
                {
                    if (control.isHovered) {
                        r->DrawTexture(control.bgTextureHoverId, control.position, control.size, fc(MyColor(255, 255, 255, 255)), true);
                    }
                    else
                    {
                        r->DrawTexture(control.bgTextureId, control.position, control.size, fc(MyColor(128, 128, 128, 255)), true);
                    }
                }
                else
                {
                    // Draw the text area background using the control's color
                    MyColor areaColor = bgColor;
                    // The configuration bevel is a transparent vector surface;
                    // keeping it nearly opaque hides the animated backdrop that
                    // was already rendered correctly underneath it.
                    if (vectorWindow)
                        areaColor.a = 0;
                    r->DrawRectangle(control.position, control.size, fc(areaColor), true);

                }

                if (vectorWindow) {
                    // Vector windows never fall back to the renderer font for
                    // labels; use the shared stroke-glyph table instead.
                    // Clear UI text: a larger glyph than before, shrunk to the control's width when the label is long.
                    GuiUiText(*r, control.label,
                        control.position.x + 5.0f,
                        control.position.y + control.size.y * 0.5f,                 // DrawUiText's y is the text's vertical CENTRE: centre it in the label's own box (was a fixed offset from the top)
                        control.lblFontSize * 0.76f, fc(control.txtColor), false,
                        control.size.x - 8.0f);
                    break;
                }

                // Calculate offsets for text area.
                float textX = control.position.x + 5;
                float textY = control.position.y + 5;
                // Use the control's own size (not the window size) so text starts
                // at the control's left edge and is clipped to the control's width.
                Vector2 resize = control.size;
                Vector2 resizedPos = Vector2(textX, textY);
                resize.x -= 12.0f;
                resize.y -= 6.0f;
                // Optional drop-shadow (drawn 1px offset before main text)
                if (control.useShadowedText) {
                    r->DrawMyText(Translator::Get().Tr(control.label),
                        Vector2(resizedPos.x + 1.0f, resizedPos.y + 1.0f),
                        resize, fc(control.shadowedTxtColor), control.lblFontSize);
                }
                // Draw the text content with the specified text color
                r->DrawMyText(Translator::Get().Tr(control.label), resizedPos, resize, fc(control.txtColor), control.lblFontSize);

                break;
            }

            case GUIControlType::TitleBar: {
                if (control.useGradient) {
                    constexpr int NUM_BANDS = 15;
                    for (int bi = 0; bi < NUM_BANDS; ++bi) {
                        float frac = static_cast<float>(bi) / static_cast<float>(NUM_BANDS - 1);
                        MyColor band;
                        band.r = static_cast<uint8_t>(control.gradientTopColor.r + (control.gradientBottomColor.r - control.gradientTopColor.r) * frac);
                        band.g = static_cast<uint8_t>(control.gradientTopColor.g + (control.gradientBottomColor.g - control.gradientTopColor.g) * frac);
                        band.b = static_cast<uint8_t>(control.gradientTopColor.b + (control.gradientBottomColor.b - control.gradientTopColor.b) * frac);
                        band.a = 255;
                        float bandH = std::ceil(control.size.y / NUM_BANDS) + 1.0f;
                        float bandY = control.position.y + (control.size.y / NUM_BANDS) * bi;
                        r->DrawRectangle(Vector2(control.position.x, bandY),
                                         Vector2(control.size.x, bandH),
                                         fc(band), true);
                    }
                }
                else if (control.bgTextureId != -1)
                {
                    if (control.isHovered) {
                        r->DrawTexture(control.bgTextureHoverId, control.position, control.size, fc(MyColor(255, 255, 255, 255)), true);
                    }
                    else
                    {
                        r->DrawTexture(control.bgTextureId, control.position, control.size, fc(MyColor(200, 200, 200, 255)), true);
                    }
                }
                else
                {
                    r->DrawRectangle(control.position, control.size, fc(bgColor), true);
                }
                if (vectorWindow) {
                    if (!control.label.empty())
                        GuiUiText(*r, control.label,
                            control.position.x + control.size.x * 0.5f,
                            control.position.y + control.size.y * 0.5f,
                            control.lblFontSize * 0.78f, fc(control.txtColor), true,
                            control.size.x - 40.0f);                               // leave room for the close button
                    break;
                }
                // Caption vertical centring: startY = barTop + (barHeight - captionHeight) / 2
                if (!control.label.empty())
                {
                    const float captionH = control.lblFontSize * 1.25f;
                    const float captionY = control.position.y + (control.size.y - captionH) * 0.5f;

                    if (control.lblCenterH)
                    {
                        float captionW = 0.0f;
                        for (wchar_t ch : control.label)
                            captionW += r->GetCharacterWidth(ch, control.lblFontSize);

                        const float captionX = control.position.x +
                            (control.size.x - captionW) * 0.5f;
                        r->DrawMyText(Translator::Get().Tr(control.label),
                                      Vector2(captionX, captionY),
                                      fc(control.txtColor), control.lblFontSize);
                    }
                    else
                    {
                        r->DrawMyText(Translator::Get().Tr(control.label),
                                      Vector2(control.position.x + 6.0f, captionY),
                                      fc(control.txtColor), control.lblFontSize);
                    }
                }
                break;
            }
            case GUIControlType::Scrollbar: {
                if (vectorWindow) {
                    const float p = 0.5f + 0.5f * FastTrig::Sin(vectorTime * 2.1f + static_cast<float>(ci));
                    // The track is transparent; only the animated thumb and
                    // its light bands are painted over the moving backdrop.
                    r->DrawRectangle(control.position, control.size, fc(MyColor(5, 14, 28, 0)), true);
                    r->DrawRectangle(Vector2(control.position.x + 2.0f, control.position.y + 2.0f),
                        Vector2(control.size.x - 4.0f, control.size.y - 4.0f), fc(MyColor(12, 31, 54, 220)), true);
                    const float thumbH = (std::max)(18.0f, control.size.y * 0.22f);
                    const float thumbY = control.position.y + 3.0f + (control.size.y - thumbH - 6.0f) *
                        std::clamp(control.sliderValue, 0.0f, 1.0f);
                    r->DrawRectangle(Vector2(control.position.x + 2.0f, thumbY + 2.0f),
                        Vector2(control.size.x - 4.0f, thumbH), fc(MyColor(0, 0, 0, 150)), true);
                    r->DrawRectangle(Vector2(control.position.x + 3.0f, thumbY),
                        Vector2(control.size.x - 6.0f, thumbH), fc(MyColor(28, 125, 205, 235)), true);
                    r->DrawRectangle(Vector2(control.position.x + 4.0f, thumbY + 1.0f),
                        Vector2(control.size.x - 8.0f, std::max(1.0f, thumbH * 0.18f)),
                        fc(MyColor(155, 240, 255, static_cast<uint8_t>(110.0f + p * 100.0f))), true);
                    r->DrawLine(control.position.x + 4.0f, thumbY + thumbH - 2.0f,
                        control.position.x + control.size.x - 4.0f, thumbY + thumbH - 2.0f,
                        fc(MyColor(5, 34, 72, 220)), 1.0f, true);
                    break;
                }
                // Draw the scrollbar background
                r->DrawRectangle(control.position, control.size, fc(bgColor), true);
                break;
            }

            case GUIControlType::ToggleSlider: {
                const bool  on    = (control.sliderValue >= 0.5f);
                const float knobH = control.size.y - 6.0f;
                const float knobW = knobH;                              // Equal width = circular knob
                const float knobY = control.position.y + 3.0f;

                // Track — pill / capsule shape. Keep the track fully opaque so
                // antialiased cap pixels do not blend into visible circular bands.
                const MyColor trackBg = on
                    ? (control.isHovered ? MyColor(34, 172, 56, 255) : MyColor(24, 138, 42, 255))
                    : (control.isHovered ? MyColor(78, 80, 88, 255) : MyColor(54, 56, 64, 255));

                // Pill geometry: draw middle rect base first, then circles overdraw for clean rounded caps
                const float pillR  = control.size.y * 0.5f;
                const float pillCY = control.position.y + pillR;
                const float pillLX = control.position.x + pillR;       // left cap centre X
                const float pillRX = control.position.x + control.size.x - pillR; // right cap X
                // Base: middle fill rectangle drawn first so cap circles cleanly overdraw its corners
                r->DrawRectangle(Vector2(pillLX, control.position.y),
                    Vector2(pillRX - pillLX, control.size.y), fc(trackBg), true);
                // Left rounded cap — drawn on top to cover rect corner artifacts
                r->DrawCircle(Vector2(pillLX, pillCY), pillR, fc(trackBg), true);
                // Right rounded cap — drawn on top to cover rect corner artifacts
                r->DrawCircle(Vector2(pillRX, pillCY), pillR, fc(trackBg), true);

                // Knob x position (left = OFF, right = ON)
                float knobX = on
                    ? control.position.x + control.size.x - knobW - 2.0f
                    : control.position.x + 2.0f;

                // Circular knob — centre point for DrawCircle
                const float knobR  = knobW * 0.5f;
                const float knobCX = knobX + knobR;
                const float knobCY = knobY + knobR;

                // Knob drop-shadow circle
                r->DrawCircle(Vector2(knobCX + 1.5f, knobCY + 1.5f), knobR,
                    fc(MyColor(0, 0, 0, 110)), true);

                // Knob body — same beveled drawing for both states. The ON state
                // receives a warmer green-tinted gradient instead of a flat white disc.
                MyColor knobFill = on
                    ? MyColor(202, 230, 206, 255) : MyColor(182, 186, 200, 255);
                r->DrawCircle(Vector2(knobCX, knobCY), knobR, fc(knobFill), true);

                // Soft radial-style layering keeps the knob readable on both
                // green and grey tracks without allocating textures.
                r->DrawCircle(Vector2(knobCX - knobR * 0.12f, knobCY - knobR * 0.18f), knobR * 0.72f,
                    fc(on ? MyColor(238, 255, 240, 115) : MyColor(245, 247, 255, 92)), true);
                r->DrawCircle(Vector2(knobCX + knobR * 0.16f, knobCY + knobR * 0.18f), knobR * 0.56f,
                    fc(on ? MyColor(105, 160, 112, 52) : MyColor(92, 98, 118, 58)), true);

                // Outer ring bevel — lighter top-left, darker bottom-right
                {
                    MyColor ringHi = on ? MyColor(250, 255, 250, 170) : MyColor(218, 222, 234, 180);
                    // Top-left arc approximated with a slightly offset unfilled circle
                    r->DrawCircle(Vector2(knobCX, knobCY), knobR, fc(ringHi), false);
                }

                // Knob top glass shine (small bright circle near top)
                r->DrawCircle(Vector2(knobCX, knobCY - knobR * 0.3f), knobR * 0.28f,
                    fc(MyColor(255, 255, 255, on ? 110 : 85)), true);

                // Locked by a parent option: dim the whole toggle so it reads as unavailable
                if (control.isDisabled) {
                    r->DrawRectangle(Vector2(control.position.x, control.position.y),
                        control.size, fc(MyColor(18, 18, 24, 170)), true);
                }
                break;
            }

            case GUIControlType::HSlider: {
                if (control.drawAsPill) {
                    // Stat-bar pill gauge — slim 3-D green horizontal pill
                    const float trough_margin = 3.0f;
                    const float pillH = std::floor(control.size.y * 0.54f);
                    const float pillY = control.position.y + (control.size.y - pillH) * 0.5f;
                    const float pillTotalW = control.size.x - trough_margin * 2.0f;

                    float t = (control.sliderMax > control.sliderMin)
                        ? std::clamp((control.sliderValue - control.sliderMin)
                                     / (control.sliderMax - control.sliderMin), 0.0f, 1.0f)
                        : 0.0f;
                    float fillW = pillTotalW * t;

                    // Outer dark trough
                    r->DrawRectangle(control.position, control.size, fc(MyColor(10, 12, 10, 200)), true);
                    // Sunken trough inner
                    r->DrawRectangle(Vector2(control.position.x + trough_margin, pillY),
                        Vector2(pillTotalW, pillH), fc(MyColor(6, 8, 6, 255)), true);
                    r->DrawRectangle(Vector2(control.position.x + trough_margin, pillY),
                        Vector2(pillTotalW, 1.0f), fc(MyColor(3, 4, 3, 255)), true);
                    r->DrawRectangle(Vector2(control.position.x + trough_margin, pillY),
                        Vector2(1.0f, pillH), fc(MyColor(3, 4, 3, 255)), true);
                    r->DrawRectangle(Vector2(control.position.x + trough_margin, pillY + pillH - 1.0f),
                        Vector2(pillTotalW, 1.0f), fc(MyColor(50, 80, 50, 160)), true);

                    if (fillW > 1.5f) {
                        // Fine multi-band gradient from bright top to dark bottom (like titlebar)
                        constexpr int PILL_BANDS = 8;
                        MyColor topC(
                            static_cast<uint8_t>(std::min(255, (int)(control.pillFillColor.r * 1.55f))),
                            static_cast<uint8_t>(std::min(255, (int)(control.pillFillColor.g * 1.55f))),
                            static_cast<uint8_t>(std::min(255, (int)(control.pillFillColor.b * 1.55f))),
                            control.pillFillColor.a);
                        MyColor botC(
                            static_cast<uint8_t>(control.pillFillColor.r * 0.22f),
                            static_cast<uint8_t>(control.pillFillColor.g * 0.22f),
                            static_cast<uint8_t>(control.pillFillColor.b * 0.22f),
                            control.pillFillColor.a);
                        for (int bi = 0; bi < PILL_BANDS; ++bi) {
                            float frac = static_cast<float>(bi) / static_cast<float>(PILL_BANDS - 1);
                            MyColor band(
                                static_cast<uint8_t>(topC.r + (botC.r - topC.r) * frac),
                                static_cast<uint8_t>(topC.g + (botC.g - topC.g) * frac),
                                static_cast<uint8_t>(topC.b + (botC.b - topC.b) * frac),
                                control.pillFillColor.a);
                            float bandH = std::ceil(pillH / PILL_BANDS) + 1.0f;
                            float bandY = pillY + (pillH / PILL_BANDS) * bi;
                            r->DrawRectangle(
                                Vector2(control.position.x + trough_margin, bandY),
                                Vector2(fillW, bandH), fc(band), true);
                        }
                        // Top highlight streak
                        r->DrawRectangle(
                            Vector2(control.position.x + trough_margin, pillY),
                            Vector2(fillW, 1.0f),
                            fc(MyColor(210, 255, 210, 190)), true);
                        // Bottom shadow streak
                        r->DrawRectangle(
                            Vector2(control.position.x + trough_margin, pillY + pillH - 1.0f),
                            Vector2(fillW, 1.0f),
                            fc(MyColor(0, 50, 0, 220)), true);
                    }
                    break;
                }

                const float knobW  = HSLIDER_KNOB_WIDTH;
                const float trackH = 8.0f;

                // Outer area dark fill (backdrop for the whole slider)
                r->DrawRectangle(control.position, control.size,
                    fc(MyColor(8, 9, 16, 210)), true);

                // Track groove — 3D sunken bevel channel
                float trackY = control.position.y + (control.size.y - trackH) * 0.5f;
                float trackStartX = control.position.x + knobW * 0.5f;
                float trackUsableW = control.size.x - knobW;

                // Outer sunken bevel (top-left dark, bottom-right light)
                r->DrawRectangle(Vector2(trackStartX, trackY),
                    Vector2(trackUsableW, trackH), fc(MyColor(6, 7, 14, 255)), true);
                r->DrawRectangle(Vector2(trackStartX, trackY),
                    Vector2(trackUsableW, 1.0f), fc(MyColor(4, 5, 10, 255)), true);
                r->DrawRectangle(Vector2(trackStartX, trackY),
                    Vector2(1.0f, trackH), fc(MyColor(4, 5, 10, 255)), true);
                r->DrawRectangle(Vector2(trackStartX, trackY + trackH - 1.0f),
                    Vector2(trackUsableW, 1.0f), fc(MyColor(62, 70, 105, 200)), true);
                r->DrawRectangle(Vector2(trackStartX + trackUsableW - 1.0f, trackY),
                    Vector2(1.0f, trackH), fc(MyColor(62, 70, 105, 200)), true);
                // Inner trough (recessed channel)
                r->DrawRectangle(Vector2(trackStartX + 1.0f, trackY + 1.0f),
                    Vector2(trackUsableW - 2.0f, trackH - 2.0f),
                    fc(MyColor(12, 15, 28, 255)), true);

                // Progress fill — two-tone gradient (top lighter, bottom darker)
                float t = (control.sliderMax > control.sliderMin)
                    ? std::clamp((control.sliderValue - control.sliderMin)
                                 / (control.sliderMax - control.sliderMin), 0.0f, 1.0f)
                    : 0.0f;
                float knobCentreX = trackStartX + t * trackUsableW;
                float fillW = knobCentreX - trackStartX - 1.0f;
                if (fillW > 1.5f) {
                    float fillH2 = std::floor((trackH - 2.0f) * 0.45f);
                    r->DrawRectangle(Vector2(trackStartX + 1.0f, trackY + 1.0f),
                        Vector2(fillW, fillH2), fc(MyColor(82, 158, 255, 220)), true);
                    r->DrawRectangle(Vector2(trackStartX + 1.0f, trackY + 1.0f + fillH2),
                        Vector2(fillW, trackH - 2.0f - fillH2),
                        fc(MyColor(42, 108, 218, 220)), true);
                }

                // Knob colour — gold when active (dragging), blue-hue otherwise
                bool flashOn = (
                #if defined(PLATFORM_WINDOWS)
                    GetTickCount64()
                #else
                    static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())
                #endif
                / 500) % 2 == 0;
                MyColor knobTop, knobBot;
                if (control.isActive) {
                    knobTop = flashOn ? MyColor(255, 218, 82, 255) : MyColor(195, 162, 38, 255);
                    knobBot = flashOn ? MyColor(195, 148, 18, 255) : MyColor(138, 108, 12, 255);
                } else if (control.isHovered) {
                    knobTop = MyColor(160, 182, 248, 255);
                    knobBot = MyColor(88, 110, 205, 255);
                } else {
                    knobTop = MyColor(108, 118, 182, 255);
                    knobBot = MyColor(58, 65, 128, 255);
                }

                float knobX = knobCentreX - knobW * 0.5f;
                float ky    = control.position.y;
                float kh    = control.size.y;

                // Knob drop shadow
                r->DrawRectangle(Vector2(knobX + 2.0f, ky + 2.0f), Vector2(knobW, kh),
                    fc(MyColor(0, 0, 0, 115)), true);

                // Knob body — gradient: bright top half, dark bottom half
                float kHalf = std::floor(kh * 0.5f);
                r->DrawRectangle(Vector2(knobX, ky), Vector2(knobW, kHalf), fc(knobTop), true);
                r->DrawRectangle(Vector2(knobX, ky + kHalf), Vector2(knobW, kh - kHalf), fc(knobBot), true);

                // Knob outer raised bevel (3-D lifted edges)
                r->DrawRectangle(Vector2(knobX, ky), Vector2(knobW, 1.0f),
                    fc(MyColor(255, 255, 255, 92)), true);
                r->DrawRectangle(Vector2(knobX, ky), Vector2(1.0f, kh),
                    fc(MyColor(255, 255, 255, 82)), true);
                r->DrawRectangle(Vector2(knobX, ky + kh - 1.0f), Vector2(knobW, 1.0f),
                    fc(MyColor(0, 0, 0, 145)), true);
                r->DrawRectangle(Vector2(knobX + knobW - 1.0f, ky), Vector2(1.0f, kh),
                    fc(MyColor(0, 0, 0, 145)), true);

                // Inner bevel (second depth level)
                r->DrawRectangle(Vector2(knobX + 1.0f, ky + 1.0f), Vector2(knobW - 2.0f, 1.0f),
                    fc(MyColor(255, 255, 255, 50)), true);
                r->DrawRectangle(Vector2(knobX + 1.0f, ky + kh - 2.0f), Vector2(knobW - 2.0f, 1.0f),
                    fc(MyColor(0, 0, 0, 82)), true);

                // Centre grip lines (3 paired vertical notches — tactile indicator)
                {
                    float gx = knobCentreX - 5.0f;   // shifted 2px left per spec
                    float gy = ky + 3.0f;
                    float gh = kh - 6.0f;
                    for (int gi = 0; gi < 3; ++gi) {
                        r->DrawRectangle(Vector2(gx + gi * 3.0f, gy),
                            Vector2(1.0f, gh), fc(MyColor(0, 0, 0, 88)), true);
                        r->DrawRectangle(Vector2(gx + gi * 3.0f + 1.0f, gy),
                            Vector2(1.0f, gh), fc(MyColor(255, 255, 255, 38)), true);
                    }
                }

                // Locked by a parent option: dim the whole slider so it reads as unavailable
                if (control.isDisabled) {
                    r->DrawRectangle(control.position, control.size, fc(MyColor(18, 18, 24, 170)), true);
                }
                break;
            }

            // -----------------------------------------------------------------
            // Panel — 3D raised or sunken decorative panel
            // sliderValue >= 0.5 = raised;  < 0.5 = sunken
            // -----------------------------------------------------------------
            case GUIControlType::Panel: {
                bool raised = (control.sliderValue >= 0.5f);

                // Drop shadow (raised panels cast a shadow; sunken panels are inset)
                if (raised) {
                    r->DrawRectangle(
                        Vector2(control.position.x + 4.0f, control.position.y + 4.0f),
                        control.size,
                        fc(MyColor(0, 0, 0, 90)), true);
                }

                // Main panel background
                r->DrawRectangle(control.position, control.size, fc(control.bgColor), true);

                // Texture drawn on top of flat background (e.g. portrait images)
                if (control.bgTextureId != -1) {
                    int texId = (control.isHovered && control.bgTextureHoverId != -1)
                                ? control.bgTextureHoverId : control.bgTextureId;
                    // A ZoomInOut FX linked to this texture takes over the draw.
                    // RenderZoomedImage cannot apply window-fade alpha, so only
                    // while the window is fully opaque.
                    MyColor texTint = fc(MyColor(255, 255, 255, 255));
                    if (texTint.a == 255 && fxManager.IsImageZoomActive(texId)) {
                        fxManager.RenderZoomedImage(texId,
                            static_cast<int>(control.position.x), static_cast<int>(control.position.y),
                            static_cast<int>(control.size.x), static_cast<int>(control.size.y));
                    } else if (texTint.a == 255 && fxManager.IsScrollColoursActive(static_cast<BlitObj2DIndexType>(texId))) {
                        fxManager.RenderScrollColours(static_cast<BlitObj2DIndexType>(texId),
                            static_cast<int>(control.position.x), static_cast<int>(control.position.y),
                            static_cast<int>(control.size.x), static_cast<int>(control.size.y));
                    } else {
                        r->DrawTexture(texId, control.position, control.size, texTint, true);
                    }
                }

                // Outer bevel edges
                // Raised: top/left bright, bottom/right dark — "sticking out of the surface"
                // Sunken: top/left dark, bottom/right bright — "pushed into the surface"
                MyColor outerHigh = raised ? MyColor(88, 94, 118, 220) : MyColor(8, 10, 18, 230);
                MyColor outerShad = raised ? MyColor(8, 10, 18, 220)   : MyColor(88, 94, 118, 220);
                r->DrawRectangle(Vector2(control.position.x, control.position.y),
                    Vector2(control.size.x, 1.0f), fc(outerHigh), true); // top
                r->DrawRectangle(Vector2(control.position.x, control.position.y),
                    Vector2(1.0f, control.size.y), fc(outerHigh), true); // left
                r->DrawRectangle(Vector2(control.position.x, control.position.y + control.size.y - 1.0f),
                    Vector2(control.size.x, 1.0f), fc(outerShad), true); // bottom
                r->DrawRectangle(Vector2(control.position.x + control.size.x - 1.0f, control.position.y),
                    Vector2(1.0f, control.size.y), fc(outerShad), true); // right

                // Inner bevel (second level of depth)
                MyColor innerHigh = raised ? MyColor(60, 65, 84, 160) : MyColor(14, 16, 26, 180);
                MyColor innerShad = raised ? MyColor(14, 16, 26, 160) : MyColor(60, 65, 84, 180);
                r->DrawRectangle(Vector2(control.position.x + 1.0f, control.position.y + 1.0f),
                    Vector2(control.size.x - 2.0f, 1.0f), fc(innerHigh), true);
                r->DrawRectangle(Vector2(control.position.x + 1.0f, control.position.y + 1.0f),
                    Vector2(1.0f, control.size.y - 2.0f), fc(innerHigh), true);
                r->DrawRectangle(Vector2(control.position.x + 1.0f, control.position.y + control.size.y - 2.0f),
                    Vector2(control.size.x - 2.0f, 1.0f), fc(innerShad), true);
                r->DrawRectangle(Vector2(control.position.x + control.size.x - 2.0f, control.position.y + 1.0f),
                    Vector2(1.0f, control.size.y - 2.0f), fc(innerShad), true);

                // Render label text if present (left-aligned, vertically centred)
                if (!control.label.empty()) {
                    const float approxH = control.lblFontSize * 1.25f;
                    const float centredY = control.position.y + (control.size.y - approxH) * 0.5f;
                    r->DrawMyText(Translator::Get().Tr(control.label),
                        Vector2(control.position.x + 6.0f, centredY),
                        fc(control.txtColor), control.lblFontSize);
                }
                break;
            }

            // -----------------------------------------------------------------
            // TextInput — editable single-line text field
            // -----------------------------------------------------------------
            case GUIControlType::TextInput: {
                const float px = control.position.x;
                const float py = control.position.y;
                const float pw = control.size.x;
                const float ph = control.size.y;

                // Soft drop shadow behind the field
                r->DrawRectangle(Vector2(px + 2.0f, py + 2.0f), control.size,
                    fc(MyColor(0, 0, 0, 70)), true);

                // Outer sunken frame (dark perimeter — top/left darker = sunken look)
                r->DrawRectangle(control.position, control.size,
                    fc(MyColor(8, 10, 18, 255)), true);
                // Bottom/right counter-highlights (lighter = make it look like it goes in)
                r->DrawRectangle(Vector2(px, py + ph - 1.0f), Vector2(pw, 1.0f),
                    fc(MyColor(65, 70, 92, 220)), true);
                r->DrawRectangle(Vector2(px + pw - 1.0f, py), Vector2(1.0f, ph),
                    fc(MyColor(65, 70, 92, 220)), true);

                // Inner background
                MyColor innerBg = control.isFocused
                    ? MyColor(18, 22, 38, 255) : MyColor(12, 15, 24, 255);
                r->DrawRectangle(Vector2(px + 1.0f, py + 1.0f),
                    Vector2(pw - 2.0f, ph - 2.0f), fc(innerBg), true);

                // Focus ring — blue-glow outline when the field has keyboard focus
                if (control.isFocused) {
                    r->DrawRectangle(Vector2(px, py), Vector2(pw, 1.0f),
                        fc(MyColor(45, 105, 210, 200)), true);
                    r->DrawRectangle(Vector2(px, py), Vector2(1.0f, ph),
                        fc(MyColor(45, 105, 210, 200)), true);
                    r->DrawRectangle(Vector2(px, py + ph - 1.0f), Vector2(pw, 1.0f),
                        fc(MyColor(45, 105, 210, 200)), true);
                    r->DrawRectangle(Vector2(px + pw - 1.0f, py), Vector2(1.0f, ph),
                        fc(MyColor(45, 105, 210, 200)), true);
                }

                // Shine strip along the top inner edge (depth illusion)
                r->DrawRectangle(Vector2(px + 2.0f, py + 1.0f), Vector2(pw - 4.0f, 1.0f),
                    fc(MyColor(255, 255, 255, 10)), true);

                // --- Text + cursor ---
                const float fs    = control.lblFontSize > 0.0f ? control.lblFontSize : 12.0f;
                const float textX = px + 6.0f;
                // Vertically centre text within the field
                const float approxH = fs * 1.25f;
                const float textY   = py + (ph - approxH) * 0.5f;

                if (control.inputText.empty() && !control.placeholder.empty()) {
                    // Placeholder hint in muted grey (never bold)
                    r->DrawMyText(control.placeholder, Vector2(textX, textY),
                        fc(MyColor(80, 85, 108, 200)), fs);
                }
                else if (control.bold) {
                    TextRenderStyle style;
                    style.fontSize = fs;
                    style.bold     = true;
                    r->DrawMyTextStyled(control.inputText, Vector2(textX, textY),
                        fc(control.txtColor), style);
                }
                else {
                    r->DrawMyText(control.inputText, Vector2(textX, textY),
                        fc(control.txtColor), fs);
                }

                // Blinking cursor bar (fires at ~1 Hz)
                if (control.isFocused) {
                    bool showCursor = (
                    #if defined(PLATFORM_WINDOWS)
                        GetTickCount64()
                    #else
                        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())
                    #endif
                    / 530) % 2 == 0;
                    if (showCursor) {
                        // Sum character widths up to cursorPos for precise placement
                        float cursorOffX = 0.0f;
                        int limit = std::min(control.cursorPos, (int)control.inputText.size());
                        for (int ci = 0; ci < limit; ++ci)
                            cursorOffX += r->GetCharacterWidth(control.inputText[ci], fs, control.bold);
                        r->DrawRectangle(
                            Vector2(textX + cursorOffX, py + 3.0f),
                            Vector2(2.0f, ph - 6.0f),
                            fc(MyColor(190, 205, 235, 255)), true);
                    }
                }
                break;
            }

            // -----------------------------------------------------------------
            // ListBox — scrollable selectable list with embedded scrollbar
            // Scrollbar occupies the rightmost 12 px of the control.
            // isActive = true while the scrollbar thumb is being dragged.
            // -----------------------------------------------------------------
            case GUIControlType::ListBox: {
                const float lx  = control.position.x;
                const float ly  = control.position.y;
                const float lw  = control.size.x;
                const float lh  = control.size.y;
                const float sbW = 12.0f;                    // scrollbar track width
                const float iH  = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
                const int   visCount = static_cast<int>(lh / iH);
                const int   total    = static_cast<int>(control.items.size());

                // Drop shadow
                r->DrawRectangle(Vector2(lx + 3.0f, ly + 3.0f), control.size,
                    fc(MyColor(0, 0, 0, 85)), true);

                // Outer sunken frame
                r->DrawRectangle(control.position, control.size,
                    fc(MyColor(8, 10, 18, 255)), true);
                r->DrawRectangle(Vector2(lx, ly + lh - 1.0f), Vector2(lw, 1.0f),
                    fc(MyColor(70, 75, 96, 200)), true); // bottom highlight
                r->DrawRectangle(Vector2(lx + lw - 1.0f, ly), Vector2(1.0f, lh),
                    fc(MyColor(70, 75, 96, 200)), true); // right highlight

                // Item area background
                float itemAreaW = lw - sbW - 2.0f;
                r->DrawRectangle(Vector2(lx + 1.0f, ly + 1.0f),
                    Vector2(itemAreaW, lh - 2.0f), fc(MyColor(14, 17, 27, 255)), true);

                // Inner top shine (depth illusion)
                r->DrawRectangle(Vector2(lx + 2.0f, ly + 1.0f), Vector2(itemAreaW - 2.0f, 1.0f),
                    fc(MyColor(255, 255, 255, 8)), true);

                // --- Visible rows ---
                int start = std::max(0, control.listScrollOffset);
                for (int i = start; i < total && (i - start) < visCount; ++i) {
                    float rowY = ly + 1.0f + static_cast<float>(i - start) * iH;

                    // Row background — alternating shades + selected highlight
                    MyColor rowBg;
                    if (i == control.selectedIndex) {
                        // Selected: blue-tinted raised row
                        rowBg = control.isHovered ? MyColor(50, 98, 185, 220) : MyColor(38, 80, 160, 210);
                    } else {
                        rowBg = ((i % 2) == 0)
                            ? MyColor(14, 17, 27, 255)
                            : MyColor(18, 22, 34, 255);
                    }
                    r->DrawRectangle(Vector2(lx + 1.0f, rowY),
                        Vector2(itemAreaW, iH), fc(rowBg), true);

                    // Selected-row inner glow (top thin line)
                    if (i == control.selectedIndex) {
                        r->DrawRectangle(Vector2(lx + 1.0f, rowY),
                            Vector2(itemAreaW, 1.0f), fc(MyColor(80, 130, 220, 120)), true);
                    }

                    // Row text (4px left padding)
                    MyColor txtCol = (i == control.selectedIndex)
                        ? MyColor(240, 245, 255, 255) : MyColor(195, 200, 218, 255);
                    // Directories are tinted slightly gold
                    if (!control.items[i].empty() && control.items[i][0] == L'\u25BA')
                        txtCol = MyColor(235, 205, 120, 255);

                    const float fs = control.lblFontSize > 0.0f ? control.lblFontSize : 12.0f;
                    r->DrawMyText(Translator::Get().Tr(control.items[i]), Vector2(lx + 5.0f, rowY + 3.0f),
                        fc(txtCol), fs);
                }

                // --- Scrollbar track ---
                float sbX = lx + lw - sbW - 1.0f;
                r->DrawRectangle(Vector2(sbX, ly + 1.0f), Vector2(sbW, lh - 2.0f),
                    fc(MyColor(16, 19, 30, 255)), true);
                r->DrawRectangle(Vector2(sbX, ly + 1.0f), Vector2(1.0f, lh - 2.0f),
                    fc(MyColor(6, 8, 14, 200)), true); // left shadow of track

                // Scrollbar thumb
                if (total > visCount) {
                    float ratio    = static_cast<float>(visCount) / static_cast<float>(total);
                    float thumbH   = std::max(20.0f, (lh - 2.0f) * ratio);
                    float maxScr   = static_cast<float>(total - visCount);
                    float scrollT  = (maxScr > 0.0f) ? static_cast<float>(control.listScrollOffset) / maxScr : 0.0f;
                    float thumbY   = ly + 1.0f + scrollT * ((lh - 2.0f) - thumbH);

                    // Thumb shadow
                    r->DrawRectangle(Vector2(sbX + 1.0f, thumbY + 1.0f),
                        Vector2(sbW - 1.0f, thumbH), fc(MyColor(0, 0, 0, 80)), true);
                    // Thumb body
                    MyColor thumbCol = control.isActive
                        ? MyColor(80, 92, 130, 255) : MyColor(55, 62, 88, 255);
                    r->DrawRectangle(Vector2(sbX, thumbY),
                        Vector2(sbW, thumbH), fc(thumbCol), true);
                    // Thumb top highlight (3D raised)
                    r->DrawRectangle(Vector2(sbX, thumbY),
                        Vector2(sbW, 1.0f), fc(MyColor(95, 108, 150, 200)), true);
                    r->DrawRectangle(Vector2(sbX, thumbY),
                        Vector2(1.0f, thumbH), fc(MyColor(95, 108, 150, 180)), true);
                    // Thumb bottom shadow
                    r->DrawRectangle(Vector2(sbX, thumbY + thumbH - 1.0f),
                        Vector2(sbW, 1.0f), fc(MyColor(12, 14, 22, 200)), true);
                    // Grip lines (centre horizontal notches)
                    float midY = thumbY + thumbH * 0.5f;
                    for (int gi = -1; gi <= 1; ++gi) {
                        r->DrawRectangle(Vector2(sbX + 2.0f, midY + gi * 4.0f),
                            Vector2(sbW - 4.0f, 1.0f), fc(MyColor(30, 34, 50, 180)), true);
                        r->DrawRectangle(Vector2(sbX + 2.0f, midY + gi * 4.0f - 1.0f),
                            Vector2(sbW - 4.0f, 1.0f), fc(MyColor(90, 100, 140, 100)), true);
                    }
                }
                break;
            }

            // -----------------------------------------------------------------
            // ComboBox — closed: button + selected text; open: dropdown list
            // The dropdown panel is rendered in a second pass (after the main
            // loop) so it appears on top of all other controls.
            // -----------------------------------------------------------------
            case GUIControlType::ComboBox: {
                const float cx  = control.position.x;
                const float cy  = control.position.y;
                const float cw  = control.size.x;
                const float ch  = control.size.y;
                const float btnW = 22.0f;                // ▼ button width

                // Drop shadow
                r->DrawRectangle(Vector2(cx + 2.0f, cy + 2.0f), control.size,
                    fc(MyColor(0, 0, 0, 80)), true);

                // Outer raised frame
                r->DrawRectangle(control.position, control.size,
                    fc(MyColor(48, 52, 70, 255)), true);
                // Top/left highlight (raised edge)
                r->DrawRectangle(Vector2(cx, cy), Vector2(cw, 1.0f),
                    fc(MyColor(82, 88, 112, 220)), true);
                r->DrawRectangle(Vector2(cx, cy), Vector2(1.0f, ch),
                    fc(MyColor(82, 88, 112, 220)), true);
                // Bottom/right shadow (raised edge)
                r->DrawRectangle(Vector2(cx, cy + ch - 1.0f), Vector2(cw, 1.0f),
                    fc(MyColor(10, 12, 20, 220)), true);
                r->DrawRectangle(Vector2(cx + cw - 1.0f, cy), Vector2(1.0f, ch),
                    fc(MyColor(10, 12, 20, 220)), true);

                // Main inner background (text area, excluding ▼ button)
                float textAreaW = cw - btnW - 2.0f;
                r->DrawRectangle(Vector2(cx + 1.0f, cy + 1.0f),
                    Vector2(textAreaW, ch - 2.0f), fc(MyColor(14, 17, 27, 255)), true);

                // ▼ button face (raised pill on the right)
                bool btnHov = control.isHovered;
                MyColor btnFace = btnHov
                    ? MyColor(70, 80, 118, 255) : MyColor(40, 46, 66, 255);
                float btnX = cx + cw - btnW - 1.0f;
                r->DrawRectangle(Vector2(btnX, cy + 1.0f),
                    Vector2(btnW, ch - 2.0f), fc(btnFace), true);
                // Button top highlight
                r->DrawRectangle(Vector2(btnX, cy + 1.0f), Vector2(btnW, 1.0f),
                    fc(MyColor(90, 100, 140, 180)), true);
                r->DrawRectangle(Vector2(btnX, cy + 1.0f), Vector2(1.0f, ch - 2.0f),
                    fc(MyColor(85, 95, 132, 160)), true);
                // Button bottom shadow
                r->DrawRectangle(Vector2(btnX, cy + ch - 2.0f), Vector2(btnW, 1.0f),
                    fc(MyColor(8, 10, 18, 180)), true);
                // Divider line between text area and button
                r->DrawRectangle(Vector2(btnX - 1.0f, cy + 2.0f), Vector2(1.0f, ch - 4.0f),
                    fc(MyColor(28, 32, 48, 255)), true);

                // THE ARROW: a vector chevron centred in the button (not a font character), pointing down, and up while the list is open.
                // Two thick strokes as polygons, scaled to the control: a dark edge under a bright core, like the vector lettering.
                {
                    const float ax = btnX + btnW * 0.5f, ay = cy + ch * 0.5f;
                    const float hw = (std::min)(btnW, ch) * 0.24f, hh = hw * 0.55f * (control.isDropdownOpen ? -1.0f : 1.0f);
                    auto stroke = [&](float x0, float y0, float x1, float y1, float half, const MyColor& col)
                    {
                        const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
                        if (len < 0.01f) return;
                        const float ux = dx / len * half, uy = dy / len * half;              // half a width past each end closes the point
                        const Vector2 q[4] = { Vector2(x0 - ux - uy, y0 - uy + ux), Vector2(x1 + ux - uy, y1 + uy + ux), Vector2(x1 + ux + uy, y1 + uy - ux), Vector2(x0 - ux + uy, y0 - uy - ux) };
                        r->DrawFilledPolygon(q, 4, col);
                    };
                    const MyColor edge = fc(MyColor(0, 0, 0, 200)), core = fc(btnHov ? MyColor(120, 230, 255, 255) : MyColor(195, 205, 228, 255));
                    const float th = (std::max)(1.0f, ch * 0.06f);
                    stroke(ax - hw, ay - hh, ax, ay + hh, th + 1.0f, edge); stroke(ax, ay + hh, ax + hw, ay - hh, th + 1.0f, edge);
                    stroke(ax - hw, ay - hh, ax, ay + hh, th, core);        stroke(ax, ay + hh, ax + hw, ay - hh, th, core);
                }

                // Selected item text
                if (control.selectedIndex >= 0 &&
                    control.selectedIndex < (int)control.items.size()) {
                    const float fs = control.lblFontSize > 0.0f ? control.lblFontSize : 12.0f;
                    const float approxH = fs * 1.25f;
                    const float textY   = cy + (ch - approxH) * 0.5f;
                    r->DrawMyText(Translator::Get().Tr(control.items[control.selectedIndex]),
                        Vector2(cx + 6.0f, textY), fc(control.txtColor), fs);
                }

                // NOTE: The open dropdown is rendered in a SECOND PASS after
                // this main loop so it appears on top of every other control.
                break;
            }
        }
    }

    // Pop the content clip BEFORE the dropdown pass: an open dropdown is a floating
    // overlay and must never be scissored by the clip of the control that owns it.
    if (clipActive) {
        r->PopClipRect();
        clipActive = false;
    }

    // Ensure clip rect is popped before custom rendering (e.g. config scrollbar)
    // so that onCustomRender is never scissored.
    if (clipActive) {
        r->PopClipRect();
        clipActive = false;
    }

    // Custom rendering extension — drawn on top of all controls; used by windows
    // (e.g. ConsoleWindow) that require content beyond the generic GUIControl set.
    if (onCustomRender) {
        if (vectorWindow) r->PushClipRect(position.x, position.y, size.x, size.y);
        try { onCustomRender(r); }
        catch (...) {
            // Per-frame path: intentionally silent to avoid flooding the log; generic controls already drew.
        }
        if (vectorWindow) r->PopClipRect();
    }

    if (vectorWindow) {
        // Shared animated outer frame.  Segment phases create a colour wave
        // travelling clockwise around every vector window; alpha is faded per
        // segment so the frame glides rather than flashing as one solid line.
        constexpr int kFrameSegments = 20;
        r->PushClipRect(position.x, position.y, size.x, size.y);
        const float framePad = 2.0f;
        const float fx0 = position.x + framePad, fy0 = position.y + framePad;
        const float fx1 = position.x + size.x - framePad, fy1 = position.y + size.y - framePad;
        for (int seg = 0; seg < kFrameSegments; ++seg) {
            const float phase = vectorTime * 1.55f + static_cast<float>(seg) * 0.52f + (vectorSeed & 15u) * 0.08f;
            const float wave = 0.5f + 0.5f * FastTrig::Sin(phase);
            const float hue = 0.5f + 0.5f * FastTrig::Sin(phase + 2.1f);
            const MyColor glowEdge(
                static_cast<uint8_t>(vectorAccent.r * (0.35f + hue * 0.45f)),
                static_cast<uint8_t>(vectorAccent.g * (0.65f + wave * 0.35f)),
                vectorAccent.b,
                static_cast<uint8_t>(35.0f + wave * 70.0f * m_fadeAlpha));
            const MyColor edge(
                static_cast<uint8_t>(vectorAccent.r * (0.65f + hue * 0.35f)),
                static_cast<uint8_t>(vectorAccent.g * (0.78f + wave * 0.22f)),
                vectorAccent.b,
                static_cast<uint8_t>(125.0f + wave * 130.0f * m_fadeAlpha));
            const int side = seg / 5;
            const float t0 = (seg % 5) * 0.2f, t1 = (seg % 5 + 1) * 0.2f;
            if (side == 0) {
                r->DrawLine(fx0 + (fx1 - fx0) * t0, fy0, fx0 + (fx1 - fx0) * t1, fy0, glowEdge, 6.0f, true);
                r->DrawLine(fx0 + (fx1 - fx0) * t0, fy0, fx0 + (fx1 - fx0) * t1, fy0, edge, 3.0f, true);
            } else if (side == 1) {
                r->DrawLine(fx1, fy0 + (fy1 - fy0) * t0, fx1, fy0 + (fy1 - fy0) * t1, glowEdge, 6.0f, true);
                r->DrawLine(fx1, fy0 + (fy1 - fy0) * t0, fx1, fy0 + (fy1 - fy0) * t1, edge, 3.0f, true);
            } else if (side == 2) {
                r->DrawLine(fx1 - (fx1 - fx0) * t0, fy1, fx1 - (fx1 - fx0) * t1, fy1, glowEdge, 6.0f, true);
                r->DrawLine(fx1 - (fx1 - fx0) * t0, fy1, fx1 - (fx1 - fx0) * t1, fy1, edge, 3.0f, true);
            } else {
                r->DrawLine(fx0, fy1 - (fy1 - fy0) * t0, fx0, fy1 - (fy1 - fy0) * t1, glowEdge, 6.0f, true);
                r->DrawLine(fx0, fy1 - (fy1 - fy0) * t0, fx0, fy1 - (fy1 - fy0) * t1, edge, 3.0f, true);
            }
        }
        const float cornerPulse = 3.0f + 2.0f * (0.5f + 0.5f * FastTrig::Sin(vectorTime * 3.0f));
        const MyColor cornerCol(vectorAccent.r, vectorAccent.g, vectorAccent.b,
            static_cast<uint8_t>(170.0f + 80.0f * m_fadeAlpha));
        r->DrawCircle(Vector2(fx0, fy0), cornerPulse, cornerCol, true);
        r->DrawCircle(Vector2(fx1, fy0), cornerPulse, cornerCol, true);
        r->DrawCircle(Vector2(fx1, fy1), cornerPulse, cornerCol, true);
        r->DrawCircle(Vector2(fx0, fy1), cornerPulse, cornerCol, true);
        r->PopClipRect();
    }

    // --- Second pass: open ComboBox dropdowns (painted LAST: over every control AND the window frame) ---
    if (clipActive) { r->PopClipRect(); clipActive = false; }
    for (auto& control : controls) {
        if (bWindowDestroy) break;
        if (control.type != GUIControlType::ComboBox) continue;
        if (!control.isVisible || !control.isDropdownOpen) continue;

        const float cx   = control.position.x;
        const float cy   = control.position.y;
        const float cw   = control.size.x;
        const float ch   = control.size.y;
        const int   total    = static_cast<int>(control.items.size());
        const int   maxRows  = std::min(control.dropdownMaxRows, total);
        const float iH       = static_cast<float>(control.listItemHeight > 0 ? control.listItemHeight : 22);
        const float dropH    = static_cast<float>(maxRows) * iH + 4.0f;

        // Position dropdown: below the control normally;
        // flip above if not enough room (simplistic — assumes 600px screen min)
        float dropY = cy + ch;

        // Dropdown shadow
        r->DrawRectangle(Vector2(cx + 4.0f, dropY + 4.0f), Vector2(cw, dropH),
            fc(MyColor(0, 0, 0, 110)), true);

        // Dropdown outer panel (raised)
        r->DrawRectangle(Vector2(cx, dropY), Vector2(cw, dropH),
            fc(MyColor(32, 36, 52, 255)), true);
        // Outer bevel edges
        r->DrawRectangle(Vector2(cx, dropY), Vector2(cw, 1.0f),
            fc(MyColor(80, 88, 115, 220)), true);
        r->DrawRectangle(Vector2(cx, dropY), Vector2(1.0f, dropH),
            fc(MyColor(80, 88, 115, 220)), true);
        r->DrawRectangle(Vector2(cx, dropY + dropH - 1.0f), Vector2(cw, 1.0f),
            fc(MyColor(8, 10, 18, 220)), true);
        r->DrawRectangle(Vector2(cx + cw - 1.0f, dropY), Vector2(1.0f, dropH),
            fc(MyColor(8, 10, 18, 220)), true);
        // Inner bevel
        r->DrawRectangle(Vector2(cx + 1.0f, dropY + 1.0f), Vector2(cw - 2.0f, 1.0f),
            fc(MyColor(55, 62, 85, 160)), true);

        // Render visible items, starting at the dropdown's scroll offset
        const int first = std::clamp(control.listScrollOffset, 0, std::max(0, total - maxRows));
        for (int row = 0; row < maxRows; ++row) {
            const int i = first + row;
            if (i >= total) break;
            float rowY = dropY + 2.0f + static_cast<float>(row) * iH;
            const bool selected = (i == control.selectedIndex);
            const bool hovered  = (i == control.hoverIndex);
            MyColor rowBg;
            if (selected && hovered) {
                rowBg = MyColor(50, 95, 180, 220);
            } else if (selected) {
                rowBg = MyColor(42, 84, 168, 210);
            } else if (hovered) {
                rowBg = MyColor(48, 56, 82, 255);
            } else {
                rowBg = ((i % 2) == 0)
                    ? MyColor(32, 36, 52, 255)
                    : MyColor(26, 30, 44, 255);
            }
            r->DrawRectangle(Vector2(cx + 1.0f, rowY), Vector2(cw - 2.0f, iH), fc(rowBg), true);

            // Selected row glow line
            if (selected) {
                r->DrawRectangle(Vector2(cx + 1.0f, rowY), Vector2(cw - 2.0f, 1.0f),
                    fc(MyColor(70, 120, 215, 130)), true);
            }

            MyColor txtCol = (selected || hovered)
                ? MyColor(240, 245, 255, 255) : MyColor(190, 198, 218, 255);
            const float fs = control.lblFontSize > 0.0f ? control.lblFontSize : 12.0f;
            r->DrawMyText(Translator::Get().Tr(control.items[i]), Vector2(cx + 8.0f, rowY + 3.0f), fc(txtCol), fs);
        }

        // Scroll indicator — thin thumb on the right when there are more items than rows
        if (total > maxRows && maxRows > 0) {
            const float trackY = dropY + 2.0f;
            const float trackH = static_cast<float>(maxRows) * iH;
            const float thumbH = std::max(12.0f, trackH * static_cast<float>(maxRows) / static_cast<float>(total));
            const float t      = static_cast<float>(first) / static_cast<float>(total - maxRows);
            r->DrawRectangle(Vector2(cx + cw - 12.0f, trackY), Vector2(11.0f, trackH), fc(MyColor(16, 20, 32, 255)), true);
            r->DrawRectangle(Vector2(cx + cw - 11.0f, trackY + t * (trackH - thumbH)),
                Vector2(9.0f, thumbH), fc(MyColor(120, 190, 255, 255)), true);
        }
    }


    // Vector close choreography.  The style is stable for this window but
    // varies across windows, so closing several panels does not look cloned.
    if (vectorWindow && m_closeRequested) {
        const float out = MyMath::Clamp01(1.0f - m_fadeAlpha);
        const float cx = position.x + size.x * 0.5f;
        const float cy = position.y + size.y * 0.5f;
        const float closeAlpha = (80.0f + out * 150.0f) *
            (0.55f + 0.45f * m_fadeAlpha);
        const MyColor closeFx = MyColor(75, 220, 255,
            static_cast<uint8_t>(std::clamp(closeAlpha, 0.0f, 255.0f)));
        r->PushClipRect(position.x, position.y, size.x, size.y);
        switch (vectorSeed % 6u) {
        case 0: // horizontal shutter
            for (int band = 0; band < 9; ++band) {
                const float y = position.y + size.y * (static_cast<float>(band) / 9.0f);
                r->DrawRectangle(Vector2(position.x, y), Vector2(size.x * out, 2.0f), closeFx, true);
            }
            break;
        case 1: // collapsing frame
            r->DrawLine(position.x, position.y, cx - (cx - position.x) * out, cy, closeFx, 2.0f, true);
            r->DrawLine(position.x + size.x, position.y, cx + (cx - position.x) * out, cy, closeFx, 2.0f, true);
            r->DrawLine(position.x, position.y + size.y, cx - (cx - position.x) * out, cy, closeFx, 2.0f, true);
            r->DrawLine(position.x + size.x, position.y + size.y, cx + (cx - position.x) * out, cy, closeFx, 2.0f, true);
            break;
        case 2: // expanding reticle burst
            r->DrawCircle(Vector2(cx, cy), (size.x + size.y) * 0.08f + out * (size.x + size.y) * 0.36f, closeFx, false);
            for (int ray = 0; ray < 8; ++ray) {
                const float a = static_cast<float>(ray) * 0.78539816f;
                const float len = out * (size.x + size.y) * 0.24f;
                r->DrawLine(cx + FastTrig::Cos(a) * len, cy + FastTrig::Sin(a) * len,
                    cx + FastTrig::Cos(a) * (len + 14.0f), cy + FastTrig::Sin(a) * (len + 14.0f), closeFx, 1.5f, true);
            }
            break;
        case 3: // scanline disintegration
            for (int line = 0; line < 14; ++line) {
                const float y = position.y + size.y * (static_cast<float>(line) / 14.0f);
                const float phase = std::fmod(vectorTime * 90.0f + line * 31.0f, size.x);
                r->DrawLine(position.x + phase * out, y, position.x + phase * out + 22.0f, y, closeFx, 1.0f, true);
            }
            break;
        case 4: // corner shards fly inward
            for (int corner = 0; corner < 4; ++corner) {
                const float sx = (corner & 1) ? position.x + size.x : position.x;
                const float sy = (corner & 2) ? position.y + size.y : position.y;
                r->DrawLine(sx, sy, cx + (sx - cx) * (1.0f - out), cy + (sy - cy) * (1.0f - out), closeFx, 2.0f, true);
            }
            break;
        default: // rotating holographic ring
            r->DrawCircle(Vector2(cx, cy), (size.y * 0.18f) + out * size.y * 0.42f, closeFx, false);
            r->DrawLine(cx - size.x * 0.42f * out, cy, cx + size.x * 0.42f * out, cy, closeFx, 1.0f, true);
            r->DrawLine(cx, cy - size.y * 0.42f * out, cx, cy + size.y * 0.42f * out, closeFx, 1.0f, true);
            break;
        }
        r->PopClipRect();
    }
}

// ================================================================================================
//  VECTOR WINDOW KIT (see GUIManager.h)
// ================================================================================================
namespace {
    // A small integer hash giving 0..1: the animations' pseudo-random columns, sparkles and speeds (stable from frame to frame).
    float VwHash(int a, int b, int c)
    {
        uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u + static_cast<uint32_t>(c) * 2246822519u; h = (h ^ (h >> 13)) * 1274126177u; h ^= h >> 16;
        return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
    }
    MyColor VwA(const MyColor& c, int a) { return MyColor(c.r, c.g, c.b, static_cast<uint8_t>((std::max)(0, (std::min)(255, a)))); }
    void VwRect(Renderer& r, float x, float y, float w, float h, const MyColor& c) { if (w > 0.0f && h > 0.0f) r.DrawRectangle(Vector2(x, y), Vector2(w, h), c, true); }
    float VwFract(float v) { return v - std::floor(v); }
    float VwWave(float v) { return 0.5f + 0.5f * FastTrig::Sin(v); }                                       // 0..1 sine

    // A thick 2D line segment as one filled quad.
    void VwSeg(Renderer& r, float x0, float y0, float x1, float y1, float w, const MyColor& c)
    {
        const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) return;
        const float nx = -dy / len * w * 0.5f, ny = dx / len * w * 0.5f;
        const Vector2 q[4] = { Vector2(x0 + nx, y0 + ny), Vector2(x1 + nx, y1 + ny), Vector2(x1 - nx, y1 - ny), Vector2(x0 - nx, y0 - ny) };
        r.DrawFilledPolygon(q, 4, c);
    }

    // VectorWindowType::Flat.  The four edges run the full side (they overlap in the corners); a fully transparent body is skipped.
    void VwFlat(Renderer& r, float x, float y, float w, float h, const MyColor& fill, const MyColor& edge, float t)
    {
        if (fill.a > 0) VwRect(r, x, y, w, h, fill);
        if (t <= 0.0f) return;
        VwRect(r, x, y, w, t, edge); VwRect(r, x, y + h - t, w, t, edge);
        VwRect(r, x, y, t, h, edge); VwRect(r, x + w - t, y, t, h, edge);
    }

    // VectorWindowType::Hud.  About 90 small shapes, fixed layout.  "outer" is the edge against the screen border, "inner" the edge facing the play area (where the tab, ticks and lamps
    // sit); dir points from outer to inner, so one body draws both the top band and the mirrored bottom band.
    void VwHud(Renderer& r, const VectorWindowParams& p)
    {
        const float t = p.time, H = p.screenH; const bool m = p.mirrored; const MyColor& col = p.accent;
        const float x0 = p.x, x1 = p.x + p.w, y0 = p.y, y1 = p.y + p.h, pw = p.w, ph = p.h, cut = H * 0.030f, cx = (x0 + x1) * 0.5f;
        const float outer = m ? y1 : y0, inner = m ? y0 : y1, dir = m ? -1.0f : 1.0f;
        auto C = [&](float k, int a) { return MyColor(static_cast<uint8_t>((std::min)(255.0f, col.r * k)), static_cast<uint8_t>((std::min)(255.0f, col.g * k)), static_cast<uint8_t>((std::min)(255.0f, col.b * k)), static_cast<uint8_t>(a)); };
        // the glass pane: a centre block plus two inset side strips gives the stepped corners (the bottom band is denser: it usually carries more to read)
        const MyColor pane(static_cast<uint8_t>(6 + col.r / 40), static_cast<uint8_t>(14 + col.g / 40), static_cast<uint8_t>(28 + col.b / 30), static_cast<uint8_t>(m ? 96 : 62));
        r.DrawRectangle(Vector2(x0 + cut, y0), Vector2(pw - 2.0f * cut, ph), pane, true);
        r.DrawRectangle(Vector2(x0, y0 + cut * 0.7f), Vector2(cut, ph - 1.4f * cut), pane, true);
        r.DrawRectangle(Vector2(x1 - cut, y0 + cut * 0.7f), Vector2(cut, ph - 1.4f * cut), pane, true);
        // perspective grid: radial lines from a vanishing point beyond the outer edge, with a brighter wave running sideways across them and a slight hologram sway
        for (int k = -7; k <= 7; ++k)
        {
            const float fk = static_cast<float>(k);
            const float wave = (std::max)(0.0f, FastTrig::Sin(t * 1.7f - dir * fk * 0.5f)); const int al = (m ? 22 : 26) + static_cast<int>((m ? 36.0f : 40.0f) * wave * wave * wave * wave);
            VwSeg(r, cx + fk * pw * 0.012f, outer + dir * 2.0f, cx + fk * pw * 0.046f + FastTrig::Sin(t * 0.6f + dir * fk * 0.4f) * pw * 0.0025f, inner - dir * 2.0f, 1.0f, C(0.8f, al));
        }
        for (int k = 0; k < 5; ++k)                                                                  // rows roll toward the inner edge on a top band, toward the outer edge on a bottom band
        {
            const float u = MyMath::Repeat(static_cast<float>(k) * 0.2f + dir * t * 0.10f, 1.0f), y = outer + dir * ph * u * u, fade = FastTrig::Sin(u * 3.14159265f);
            r.DrawRectangle(Vector2(x0 + cut, y), Vector2(pw - 2.0f * cut, 1.0f), C(0.8f, static_cast<int>((m ? 8.0f : 10.0f) + (m ? 44.0f : 50.0f) * fade)), true);
        }
        // the outline (stepped octagon): a dark offset copy (the thickness), a wide glow and a bright edge
        const Vector2 P[9] = { Vector2(x0 + cut, outer), Vector2(x1 - cut, outer), Vector2(x1, outer + dir * cut * 0.7f), Vector2(x1, inner - dir * cut * 0.7f), Vector2(x1 - cut, inner),
                               Vector2(x0 + cut, inner), Vector2(x0, inner - dir * cut * 0.7f), Vector2(x0, outer + dir * cut * 0.7f), Vector2(x0 + cut, outer) };
        for (int pass = 0; pass < 3; ++pass)
            for (int k = 0; k < 8; ++k)
            {
                const float off = (pass == 0) ? dir * H * 0.005f : 0.0f;
                const MyColor c = (pass == 0) ? MyColor(0, 0, 0, 110) : ((pass == 1) ? C(0.9f, 55) : C(1.0f, 215));
                VwSeg(r, P[k].x, P[k].y + off, P[k + 1].x, P[k + 1].y + off, (pass == 1) ? 5.0f : 2.0f, c);
            }
        r.DrawRectangle(Vector2(x0 + cut * 1.2f, m ? outer - 6.0f : outer + 5.0f), Vector2(pw - 2.4f * cut, 1.0f), MyColor(235, 245, 255, 90), true);   // bevel highlight inside the outer edge
        {   // the scanner: a bright segment sweeping along the outer edge (left to right on a top band, right to left on a bottom band)
            const float f = t * 0.22f - std::floor(t * 0.22f), len = pw * 0.10f;
            const float sx = x0 + cut + (pw - 2.0f * cut) * (m ? 1.0f - f : f);
            const float from = m ? (std::max)(sx - len, x0 + cut) : sx, to = m ? sx : (std::min)(sx + len, x1 - cut);
            VwSeg(r, from, outer, to, outer, 4.0f, MyColor(235, 250, 255, 200));
        }
        const float bl = cut * 1.3f;                                                                 // corner brackets
        for (int sx = 0; sx < 2; ++sx)
            for (int sy = 0; sy < 2; ++sy)
            {
                const float px = sx ? x1 : x0, py = sy ? y1 : y0, dx = sx ? -1.0f : 1.0f, dy = sy ? -1.0f : 1.0f;
                VwSeg(r, px, py + dy * cut * 0.45f, px, py + dy * cut * 0.45f + dy * bl * 0.6f, 3.0f, C(1.0f, 255));
                VwSeg(r, px + dx * cut * 0.45f, py, px + dx * cut * 0.45f + dx * bl * 0.6f, py, 3.0f, C(1.0f, 255));
            }
        {   // the centre tab beyond the inner edge
            const float tw = pw * 0.16f, th = H * 0.014f, tip = inner + dir * th;
            r.DrawRectangle(Vector2(cx - tw, (std::min)(inner, tip)), Vector2(tw * 2.0f, th), pane, true);
            VwSeg(r, cx - tw, inner, cx - tw * 0.85f, tip, 2.0f, C(1.0f, 215));
            VwSeg(r, cx + tw, inner, cx + tw * 0.85f, tip, 2.0f, C(1.0f, 215));
            VwSeg(r, cx - tw * 0.85f, tip, cx + tw * 0.85f, tip, 2.0f, C(1.0f, 215));
        }
        for (int k = 0; k < 12; ++k)                                                                 // measuring ticks at the inner edge, either side of the centre
        {
            const float tx = pw * 0.012f * static_cast<float>(k), th = (k % 4 == 0) ? H * 0.010f : H * 0.005f, ty = m ? inner : inner - th;
            r.DrawRectangle(Vector2(x0 + cut * 1.6f + tx, ty), Vector2(1.0f, th), C(1.0f, 130), true);
            r.DrawRectangle(Vector2(x1 - cut * 1.6f - tx, ty), Vector2(1.0f, th), C(1.0f, 130), true);
        }
        for (int k = 0; k < 3 && !p.noLamps; ++k)                                                    // three pulsing status lamps by the inner left corner (a game may switch them off)
        {
            const float a = 0.5f + 0.5f * FastTrig::Sin(t * 3.0f + static_cast<float>(k) * 1.4f), s = H * 0.008f, ly = m ? inner + cut * 0.9f - s : inner - cut * 0.9f;
            r.DrawRectangle(Vector2(x0 + cut * 1.4f + static_cast<float>(k) * s * 2.2f, ly), Vector2(s, s), C(1.0f, static_cast<int>(70 + 185 * a)), true);
        }
    }

    // VectorWindowType::Instrument.
    void VwInstrument(Renderer& r, const VectorWindowParams& p)
    {
        const float x0 = p.x, y0 = p.y, x1 = p.x + p.w, y1 = p.y + p.h, hh = GUIManager::VectorInstrumentHeader(p.h), l = (std::min)(p.w, p.h) * 0.07f; const MyColor& c = p.accent;
        VwRect(r, x0, y0, p.w, hh, VwA(c, 40)); VwRect(r, x0, y0 + hh, p.w, 1.5f, VwA(c, 210));
        r.DrawCircle(Vector2(x1 - p.w * 0.05f, y0 + hh * 0.5f), hh * 0.17f, VwA(c, static_cast<int>(150 + 90 * FastTrig::Sin(p.time * 3.0f))), true);
        const MyColor tick = VwA(c, 220);
        r.DrawLine(x0, y1 - 1.0f, x0 + l, y1 - 1.0f, tick, 2.0f); r.DrawLine(x0, y1 - 1.0f, x0, y1 - 1.0f - l, tick, 2.0f);
        r.DrawLine(x1, y1 - 1.0f, x1 - l, y1 - 1.0f, tick, 2.0f); r.DrawLine(x1, y1 - 1.0f, x1, y1 - 1.0f - l, tick, 2.0f);
    }
}

void GUIManager::DrawVectorFlat(Renderer& r, float x, float y, float w, float h, const MyColor& fill, const MyColor& edge, float border)
{
    VwFlat(r, x, y, w, h, fill, edge, border);      // straight to the primitive: no parameter block to build for the commonest HUD box
}

float GUIManager::VectorEase(float k) { k = (std::max)(0.0f, (std::min)(1.0f, k)); return k * k * (3.0f - 2.0f * k); }

int GUIManager::VectorRoundRect(Vector2* pts, float x, float y, float w, float h, float rc)
{
    const float cxs[4] = { x + w - rc, x + w - rc, x + rc, x + rc }, cys[4] = { y + rc, y + h - rc, y + h - rc, y + rc }, a0[4] = { -1.5707963f, 0.0f, 1.5707963f, 3.1415927f }; int n = 0;
    for (int c = 0; c < 4; ++c) for (int k = 0; k <= 6; ++k) { const float a = a0[c] + 1.5707963f * static_cast<float>(k) / 6.0f; pts[n++] = Vector2(cxs[c] + FastTrig::Cos(a) * rc, cys[c] + FastTrig::Sin(a) * rc); }
    return n;
}

void GUIManager::DrawVectorWindow(Renderer& r, const VectorWindowParams& p)
{
    const float k = VectorEase(p.open); if (k <= 0.0f) return; const float t = p.time;
    // THE WINDOW / PANEL BOUNDARY: HUD panels leave here, before any window behaviour (panel hook, open sound, open animation).
    if (IsVectorPanel(p.type))
    {
        if (p.type == VectorWindowType::Flat) VwFlat(r, p.x, p.y, p.w, p.h, p.fill, p.accent, p.border);
        else if (p.type == VectorWindowType::Hud) VwHud(r, p);
        else VwInstrument(r, p);
        return;
    }
    if (s_panelDrawnHook) s_panelDrawnHook(p.x, p.y, p.w, p.h);
    // OPEN SOUND for the vector windows: a window that was not drawn during the last 0.4 s and appears while still opening (open < 0.6) has just opened.  A small table remembers the windows by
    // their size and place (8 px steps) and when each was last drawn; lite in-game HUD panels never trigger it, and windows that are already fully open when first drawn stay silent.
    if (s_windowOpenHook && !p.lite && !p.silent && p.open < 0.6f)
    {
        struct Seen { unsigned key; double at; };
        static Seen s_seen[12]; static int s_next = 0;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const unsigned key = (static_cast<unsigned>(p.w / 8.0f) * 73856093u) ^ (static_cast<unsigned>(p.h / 8.0f) * 19349663u) ^ (static_cast<unsigned>(std::fabs(p.x) / 8.0f) * 83492791u) ^ (static_cast<unsigned>(std::fabs(p.y) / 8.0f) * 2654435761u);
        int found = -1; for (int i = 0; i < 12; ++i) if (s_seen[i].key == key) { found = i; break; }
        const bool fresh = found < 0 || now - s_seen[found].at > 0.4;
        if (found < 0) { found = s_next; s_next = (s_next + 1) % 12; s_seen[found].key = key; }
        s_seen[found].at = now;
        if (fresh) s_windowOpenHook(-1);
    }
    const float inten = p.intensity >= 0.0f ? p.intensity : (p.type == VectorWindowType::Map ? 0.4f : (p.type == VectorWindowType::Dialog ? 0.7f : (p.type == VectorWindowType::Menu ? 0.85f : 1.0f)));
    const bool tab = p.showTab && p.type != VectorWindowType::Dialog; const MyColor& acc = p.accent;
    const float hh = p.h * (0.12f + 0.88f * k), yy = p.y + (p.h - hh) * 0.5f, ww = p.w * (0.55f + 0.45f * k), xx = p.x + (p.w - ww) * 0.5f;
    const float rc = p.cornerRadius >= 0.0f ? (std::min)(p.cornerRadius, (std::min)(ww, hh) * 0.4f) : (std::min)(ww, hh) * (p.type == VectorWindowType::Menu ? 0.06f : 0.045f) + 10.0f; const int A = static_cast<int>(255.0f * (0.45f + 0.55f * k) * (std::max)(0.0f, (std::min)(1.0f, p.bodyAlpha)));
    Vector2 body[32], tmp[32]; const int n = VectorRoundRect(body, xx, yy, ww, hh, rc);
    // depth: three soft shadows offset down-right, then the dark glass body with a lit top and a dark foot
    // (the lite variant skips the three soft drop shadows: each is a full rounded-rectangle polygon)
    if (!p.lite) for (int s = 3; s >= 1; --s) { const int m = VectorRoundRect(tmp, xx + 3.0f * static_cast<float>(s), yy + 5.0f * static_cast<float>(s), ww, hh, rc); r.DrawFilledPolygon(tmp, m, MyColor(0, 0, 0, static_cast<uint8_t>((52 - 14 * s) * (std::max)(0.0f, (std::min)(1.0f, p.bodyAlpha))))); }
    r.DrawFilledPolygon(body, n, MyColor(3, 7, 17, static_cast<uint8_t>(A)));
    // the lit-top / dark-foot gradient: eight + six strips normally, three + two in the lite variant (each strip twice as tall and a touch stronger, so the look is the same)
    { const float gx = xx + rc * 0.5f, gw = ww - rc; const int topN = p.lite ? 3 : 8, footN = p.lite ? 2 : 6; const float sk = p.lite ? 2.6f : 1.0f;
      for (int g = 0; g < topN; ++g) VwRect(r, gx, yy + rc * 0.5f + hh * 0.012f * sk * static_cast<float>(g), gw, hh * 0.012f * sk, VwA(acc, static_cast<int>((30 - 3 * g * sk) * (p.lite ? 0.8f : 1.0f))));
      for (int g = 0; g < footN; ++g) VwRect(r, gx, yy + hh - rc * 0.5f - hh * 0.015f * sk * static_cast<float>(g + 1), gw, hh * 0.015f * sk, MyColor(0, 0, 4, static_cast<uint8_t>(18 + 6 * g * sk))); }
    // the animated background, inside the straight part of the glass (clear of the curved corners)
    if (k > 0.55f)
    {
        const float bx = xx + rc * 0.6f, by = yy + rc * 0.6f, bw = ww - rc * 1.2f, bh = hh - rc * 1.2f, vpx = bx + bw * 0.5f, vpy = by + bh * 0.30f; auto al = [&](float v) { return static_cast<int>(v * inten); };
        // the lite variant: five grid lines (not ten), every second perspective line (not all nineteen)
        const int gridN = p.lite ? 5 : 10, jStep = p.lite ? 2 : 1;
        for (int i = 0; i < gridN; ++i) { const float u = VwFract(t * 0.45f + static_cast<float>(i) / static_cast<float>(gridN)), ly = vpy + (by + bh - vpy) * u * u; r.DrawLine(bx, ly, bx + bw, ly, VwA(acc, al(80.0f * u)), 1.0f); }                  // the grid rushes toward you
        for (int j = -9; j <= 9; j += jStep) { const float xb = vpx + static_cast<float>(j) * bw * 0.075f; if (xb < bx || xb > bx + bw) continue; r.DrawLine(vpx + static_cast<float>(j) * bw * 0.012f, vpy, xb, by + bh, VwA(acc, al(40.0f)), 1.0f); }
        { const float y1 = by + VwFract(t * 0.30f) * bh, y2 = by + (1.0f - VwFract(t * 0.21f)) * bh;                                                                                              // two scan bands
          VwRect(r, bx, (std::max)(by, y1 - bh * 0.05f), bw, (std::min)(bh * 0.05f, y1 - by), VwA(acc, al(34.0f))); r.DrawLine(bx, y1, bx + bw, y1, VwA(acc, al(120.0f)), 1.5f);
          VwRect(r, bx, y2, bw, (std::min)(bh * 0.04f, by + bh - y2), MyColor(180, 220, 255, static_cast<uint8_t>(al(20.0f)))); r.DrawLine(bx, y2, bx + bw, y2, MyColor(200, 230, 255, static_cast<uint8_t>(al(90.0f))), 1.0f); }
        for (int j = 0; j < (p.lite ? 8 : 24); ++j)                                                                                                                                               // data rain (eight streams in the lite variant)
        {
            const float xc = bx + bw * VwHash(j, 1, 9), sp = 0.25f + 0.6f * VwHash(j, 2, 9), head = VwFract(t * sp + VwHash(j, 3, 9)), len = bh * (0.06f + 0.14f * VwHash(j, 4, 9)), y1 = by + head * bh, y0 = (std::max)(by, y1 - len);
            r.DrawLine(xc, y0, xc, y1, VwA(acc, al(70.0f)), 1.0f); VwRect(r, xc - 1.0f, y1 - 3.0f, 2.0f, 4.0f, MyColor(230, 245, 255, static_cast<uint8_t>(al(190.0f))));
        }
        for (int i = 0; i < (p.lite ? 1 : 3); ++i) { const float u = VwFract(t * 0.35f + static_cast<float>(i) / 3.0f); r.DrawCircle(Vector2(bx + bw * 0.5f, by + bh * 0.5f), u * bh * 0.48f, VwA(acc, al(95.0f * (1.0f - u))), false); }   // pulse rings
        for (int i = 0; i < (p.lite ? 8 : 30); ++i) { const float tw = VwWave(t * (2.0f + 3.0f * VwHash(i, 5, 9)) + static_cast<float>(i)); VwRect(r, bx + bw * VwHash(i, 6, 9), by + bh * VwHash(i, 7, 9), 2.0f, 2.0f, MyColor(210, 235, 255, static_cast<uint8_t>(al(170.0f * tw)))); }   // sparkles
    }
    // the frame: a glow, the raised bevel (top / left edges lit, bottom / right dark), an inner rim, then the energy pulse and the tab
    const float ccx = xx + ww * 0.5f, ccy = yy + hh * 0.5f; float cum[33]; cum[0] = 0.0f;
    for (int i = 0; i < n; ++i) { const Vector2& a = body[i]; const Vector2& b = body[(i + 1) % n]; cum[i + 1] = cum[i] + std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)); }
    const MyColor lit(static_cast<uint8_t>(acc.r + (255 - acc.r) * 0.55f), static_cast<uint8_t>(acc.g + (255 - acc.g) * 0.55f), static_cast<uint8_t>(acc.b + (255 - acc.b) * 0.55f), 255), shade(static_cast<uint8_t>(acc.r * 0.3f), static_cast<uint8_t>(acc.g * 0.3f), static_cast<uint8_t>(acc.b * 0.3f), 255);
    for (int i = 0; i < n; ++i)
    {
        const Vector2& a = body[i]; const Vector2& b = body[(i + 1) % n]; if (!p.lite) { r.DrawLine(a.x, a.y, b.x, b.y, VwA(acc, 26), 8.0f); r.DrawLine(a.x, a.y, b.x, b.y, VwA(acc, 60), 4.5f); }
        const bool top = ((a.x + b.x) * 0.5f - ccx) + ((a.y + b.y) * 0.5f - ccy) < 0.0f; r.DrawLine(a.x, a.y, b.x, b.y, top ? lit : shade, 2.0f);
    }
    if (!p.lite) { Vector2 in[32]; const int m = VectorRoundRect(in, xx + 6.0f, yy + 6.0f, ww - 12.0f, hh - 12.0f, (std::max)(2.0f, rc - 5.0f)); for (int i = 0; i < m; ++i) { const Vector2& a = in[i]; const Vector2& b = in[(i + 1) % m]; r.DrawLine(a.x, a.y, b.x, b.y, VwA(acc, 70), 1.0f); } }
    if (k > 0.98f)
    {
        const float L = cum[n], head = VwFract(t * 0.22f) * L, tail = 0.12f * L;
        for (int i = 0; i < n; ++i)
        {
            const float s0 = cum[i], s1 = cum[i + 1];
            for (int pass = 0; pass < 2; ++pass)
            {
                const float off = pass ? L : 0.0f, lo = (std::max)(s0, head - tail - off), hi = (std::min)(s1, head - off); if (hi <= lo) continue;
                const Vector2& a = body[i]; const Vector2& b = body[(i + 1) % n]; const float seg = (std::max)(0.001f, s1 - s0), f0 = (lo - s0) / seg, f1 = (hi - s0) / seg, u = (hi - (head - off - tail)) / tail;
                r.DrawLine(a.x + (b.x - a.x) * f0, a.y + (b.y - a.y) * f0, a.x + (b.x - a.x) * f1, a.y + (b.y - a.y) * f1, MyColor(255, 255, 255, static_cast<uint8_t>(40.0f + 215.0f * (std::max)(0.0f, (std::min)(1.0f, u)))), 3.5f);
            }
        }
        if (tab)
        {
            const float tx = xx + rc * 1.3f, tw = ww * 0.20f; const Vector2 tb[4] = { Vector2(tx, yy - 7.0f), Vector2(tx + tw, yy - 7.0f), Vector2(tx + tw + 12.0f, yy + 3.0f), Vector2(tx - 12.0f, yy + 3.0f) }; r.DrawFilledPolygon(tb, 4, VwA(acc, 235));
            for (int i = 0; i < 5; ++i) { const float on = (std::max)(0.0f, (std::min)(1.0f, 1.0f - std::fabs(std::fmod(t * 4.0f, 7.0f) - static_cast<float>(i)) * 0.6f)); r.DrawCircle(Vector2(tx + tw * 0.62f + static_cast<float>(i) * 9.0f, yy - 2.0f), 2.2f, MyColor(255, 255, 255, static_cast<uint8_t>(60.0f + 195.0f * on)), true); }
        }
    }
}

void GUIManager::DrawVectorControl(Renderer& r, float x, float y, float w, float h, const MyColor& acc, bool hover, bool selected, float t)
{
    // body: a dark glass slab, lighter when hovered, accent-tinted when selected; a raised bevel (light top / left, dark bottom / right)
    const MyColor body = selected ? MyColor(static_cast<uint8_t>(20 + acc.r * 0.10f), static_cast<uint8_t>(44 + acc.g * 0.10f), static_cast<uint8_t>(62 + acc.b * 0.10f), 245) : (hover ? MyColor(20, 40, 60, 235) : MyColor(10, 20, 34, 215));
    VwRect(r, x, y, w, h, body); VwRect(r, x, y, w, h * 0.45f, MyColor(255, 255, 255, static_cast<uint8_t>(selected ? 16 : 8)));                    // a faint highlight over the top half
    const MyColor lit = selected ? MyColor(140, 235, 255, 255) : MyColor(90, 130, 165, 255), shade = MyColor(4, 10, 18, 255);
    VwRect(r, x, y, w, 1.5f, lit); VwRect(r, x, y, 1.5f, h, lit); VwRect(r, x, y + h - 1.5f, w, 1.5f, shade); VwRect(r, x + w - 1.5f, y, 1.5f, h, shade);
    if (hover && !selected) VwRect(r, x, y + h - 2.0f, w, 2.0f, VwA(acc, 140));
    if (selected)
    {
        VwRect(r, x, y, 4.0f + 3.0f * VwWave(t * 5.0f), h, MyColor(120, 255, 200, 255));                                                          // the pulsing selection bar
        const float sx = x + VwFract(t * 0.7f) * (w - 40.0f); VwRect(r, sx, y + 1.5f, 40.0f, h - 3.0f, MyColor(255, 255, 255, 20));                  // a shimmer travelling across the row
        VwRect(r, x + 4.0f, y + h - 3.0f, (w - 8.0f) * (0.35f + 0.65f * VwWave(t * 2.0f)), 1.5f, VwA(acc, 200));                                    // a breathing underline
    }
}

void GUIManager::VectorScrollThumb(float y, float h, float w, float visibleFrac, float pos01, float& thumbY, float& thumbH)
{
    // the thumb never gets shorter than two bar widths, so it stays easy to grab on very long pages
    thumbH = (std::min)(h, (std::max)(w * 2.0f, h * GUIAnim::Clamp01(visibleFrac)));
    thumbY = y + (h - thumbH) * GUIAnim::Clamp01(pos01);
}

void GUIManager::DrawVectorScrollbar(Renderer& r, float x, float y, float w, float h, float visibleFrac, float pos01, const MyColor& acc, bool hover, bool dragging, float t)
{
    VwRect(r, x, y, w, h, MyColor(4, 10, 22, 230));                                                                  // the track
    VwRect(r, x, y, 1.0f, h, VwA(acc, 90)); VwRect(r, x + w - 1.0f, y, 1.0f, h, VwA(acc, 90));
    for (int i = 0; i < 6; ++i) { const float u = VwFract(t * 0.25f + static_cast<float>(i) / 6.0f); VwRect(r, x + w * 0.3f, y + u * (h - 2.0f), w * 0.4f, 2.0f, VwA(acc, 60)); }   // ticks drifting down the track
    float ty = y, th = h; VectorScrollThumb(y, h, w, visibleFrac, pos01, ty, th);
    const int glow = dragging ? 90 : (hover ? 60 : static_cast<int>(20.0f + 25.0f * GUIAnim::Pulse(t, 2.5f)));
    VwRect(r, x - 3.0f, ty - 3.0f, w + 6.0f, th + 6.0f, VwA(acc, glow));
    VwRect(r, x + 1.0f, ty, w - 2.0f, th, dragging ? MyColor(255, 214, 90, 255) : VwA(acc, hover ? 255 : 215));
    VwRect(r, x + 2.0f, ty + 1.0f, (w - 4.0f) * 0.4f, th - 2.0f, MyColor(255, 255, 255, 70));                       // the lit side
    for (int i = -1; i <= 1; ++i) VwRect(r, x + 3.0f, ty + th * 0.5f + static_cast<float>(i) * 4.0f, w - 6.0f, 1.5f, MyColor(0, 0, 10, 160));   // grip lines
}

void GUIManager::DrawVectorSearchBar(Renderer& r, float x, float y, float w, float h, const std::wstring& text, const std::wstring& placeholder, float fontSize, const MyColor& acc, float t)
{
    VwRect(r, x, y, w, h, MyColor(3, 8, 20, 240));
    VwRect(r, x, y, w, 1.5f, VwA(acc, 200)); VwRect(r, x, y + h - 1.5f, w, 1.5f, VwA(acc, 200)); VwRect(r, x, y, 1.5f, h, VwA(acc, 200)); VwRect(r, x + w - 1.5f, y, 1.5f, h, VwA(acc, 200));
    const float sweep = VwFract(t * 0.35f); VwRect(r, x + sweep * (w - w * 0.18f), y + h - 3.0f, w * 0.18f, 3.0f, MyColor(255, 255, 255, 120));
    // the magnifier rocks gently while it waits for text
    const float mx = x + h * 0.62f + FastTrig::Sin(t * 2.0f) * h * 0.05f, my = y + h * 0.44f, mr = h * 0.20f;
    r.DrawCircle(Vector2(mx, my), mr, acc, false); r.DrawCircle(Vector2(mx, my), mr * 0.55f, VwA(acc, static_cast<int>(40.0f + 60.0f * GUIAnim::Pulse(t, 3.0f))), true);
    r.DrawLine(mx + mr * 0.7f, my + mr * 0.7f, mx + mr * 1.8f, my + mr * 1.8f, acc, 2.5f);
    const float tx = x + h * 1.35f, ty = y + (h - fontSize * 1.3f) * 0.5f;
    if (text.empty()) r.DrawMyText(placeholder, Vector2(tx + 8.0f, ty), MyColor(130, 150, 185, 220), fontSize);
    else r.DrawMyText(text, Vector2(tx, ty), MyColor(255, 255, 255, 255), fontSize);
    // THE CARET sits exactly after the typed text: the width is measured with the renderer's own font, not estimated.  It is measured again only when the text or size changes.
    static std::wstring s_measured; static float s_measuredSize = -1.0f, s_measuredWidth = 0.0f;
    if (s_measured != text || s_measuredSize != fontSize)
    {
        s_measured = text; s_measuredSize = fontSize; s_measuredWidth = 0.0f;
        if (!text.empty())
        {
            // The back ends answer in two ways: Direct3D returns the x that would CENTRE the text in the box, the others return the width itself.  A very wide box tells them apart.
            // static: the lambda below can then read it without a capture (MSVC rejects an uncaptured local constant here, error C3493)
            static constexpr float kBox = 4096.0f;
            auto widthOf = [&r, fontSize](const std::wstring& s) { const float v = r.CalculateTextWidth(s, fontSize, kBox); return (v > kBox * 0.25f) ? kBox - 2.0f * v : v; };
            // a closing mark is appended and then taken off again, because trailing spaces are otherwise not counted
            s_measuredWidth = (std::max)(0.0f, widthOf(text + L"|") - widthOf(L"|"));
        }
    }
    if (VwFract(t * 1.4f) < 0.6f) VwRect(r, tx + s_measuredWidth + 1.0f, y + h * 0.2f, 2.0f, h * 0.6f, MyColor(255, 230, 120, 255));
}
