#pragma once

#define NOMINMAN

#include "Includes.h"
#include "ConsoleWindow.h"
#include "GUIManager.h"
#include "Renderer.h"
#include "Color.h"
#include "Vectors.h"
#include "Debug.h"
#include "ThreadManager.h"
#include "Lights.h"
#include "SystemInfo.h"

extern Debug         debug;
extern ThreadManager threadManager;
extern LightsManager lightsManager;
extern Vector2       myMouseCoords;

// Global instance — referenced as extern ConsoleWindow consoleWindow in consuming files.
ConsoleWindow consoleWindow;

namespace {

// Prefix used to name windows opened via "test <template> window" so
// "close test window" can find and remove exactly those windows.
const std::string TEST_WINDOW_NAME_PREFIX = "TestWindow_";

// Maps a lowercased template name (as typed in "test <name> window") to its
// GUIWindowTemplateType. Returns false when the name doesn't match any known template.
bool ParseGUIWindowTemplateName(const std::wstring& lowerName, GUIWindowTemplateType& outType)
{
    if (lowerName == L"none")          { outType = GUIWindowTemplateType::None;          return true; }
    if (lowerName == L"tech1")         { outType = GUIWindowTemplateType::Tech1;         return true; }
    if (lowerName == L"quitwindow")    { outType = GUIWindowTemplateType::QuitWindow;    return true; }
    if (lowerName == L"swarve1")       { outType = GUIWindowTemplateType::Swarve1;       return true; }
    if (lowerName == L"multisegment1") { outType = GUIWindowTemplateType::MultiSegment1; return true; }
    if (lowerName == L"basiccurved1")  { outType = GUIWindowTemplateType::BasicCurved1;  return true; }
    if (lowerName == L"news1")         { outType = GUIWindowTemplateType::News1;         return true; }
    if (lowerName == L"redgradient")   { outType = GUIWindowTemplateType::RedGradient;   return true; }
    if (lowerName == L"greengradient") { outType = GUIWindowTemplateType::GreenGradient; return true; }
    if (lowerName == L"greygradient")  { outType = GUIWindowTemplateType::GreyGradient;  return true; }
    if (lowerName == L"bluegradient")  { outType = GUIWindowTemplateType::BlueGradient;  return true; }
    if (lowerName == L"browngradient") { outType = GUIWindowTemplateType::BrownGradient; return true; }
    if (lowerName == L"yellowgradient"){ outType = GUIWindowTemplateType::YellowGradient;return true; }
    return false;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// CreateInGUIManager
// ---------------------------------------------------------------------------
// Creates the console as a proper GUIManager window and registers all rendering
// and input callbacks.  The window starts hidden (isVisible = false).
// Call once after GUIManager::Initialize(); Toggle() shows it thereafter.
void ConsoleWindow::CreateInGUIManager(GUIManager& gm)
{
    m_guiMgr         = &gm;
    m_lastCursorFlip = std::chrono::steady_clock::now();

    // Window uses an invisible background — RenderContent draws everything itself.
    gm.CreateMyWindow("ConsoleWindow",
                      GUIWindowType::Standard,
                      Vector2(CONSOLE_WIN_X, CONSOLE_WIN_Y),
                      Vector2(CONSOLE_WIN_W_MIN, 600.0f),   // placeholder; corrected first Render
                      MyColor(0, 0, 0, 0),
                      -1);

    auto win = gm.GetWindow("ConsoleWindow");
    if (!win) {
        debug.LogError("ConsoleWindow::CreateInGUIManager - GUIManager window creation failed.");
        return;
    }

    // Hide immediately; Toggle() makes it visible when needed.
    win->isVisible = false;
    m_guiWin = win;

    // --- Wire all callbacks ---

    win->onCustomRender = [this](Renderer* r) {
        RenderContent(r);
    };

    win->onCustomMouseInput = [this](float x, float y) {
        HandleScrollbarClick(x, y);
    };

    win->onCharInput = [this](wchar_t c) {
        OnCharInput(c);
    };

    win->onBackspace = [this]() {
        OnBackspace();
    };

    win->onEnter = [this]() {
        OnEnter();
    };

    win->onArrowLeft = [this]() {
        OnArrowLeft();
    };

    win->onArrowRight = [this]() {
        OnArrowRight();
    };

    win->onMouseWheel = [this](int delta) {
        OnMouseWheel(delta);
    };
}

// ---------------------------------------------------------------------------
// Toggle
// ---------------------------------------------------------------------------
void ConsoleWindow::Toggle()
{
    bIsVisible = !bIsVisible;

    if (m_guiMgr) {
        // When showing, immediately correct the GUIWindow bounds from the renderer
        // so hit-testing is accurate on the very first input frame after Toggle().
        // (RenderContent also updates bounds each render frame, but the first
        //  HandleAllInput call may arrive before the first render if the user
        //  clicks immediately after pressing F8.)
        if (bIsVisible) {
            // Reset cursor to visible so it is always on when the console opens.
            m_cursorVisible  = true;
            m_lastCursorFlip = std::chrono::steady_clock::now();

            if (auto win = m_guiWin.lock()) {
                if (win->myRenderer) {
                    Renderer* r = win->myRenderer;
                    win->position = Vector2(CONSOLE_WIN_X, CONSOLE_WIN_Y);
                    win->size.x   = std::clamp(static_cast<float>(r->iOrigWidth)  * CONSOLE_WIN_W_PCT,
                                               CONSOLE_WIN_W_MIN, CONSOLE_WIN_W_MAX);
                    win->size.y   = static_cast<float>(r->iOrigHeight) - CONSOLE_WIN_H_MARGIN;
                }
            }
        }

        m_guiMgr->SetWindowVisibility("ConsoleWindow", bIsVisible);
        if (bIsVisible)
            m_guiMgr->BringWindowToFront("ConsoleWindow");
    }
}

// ---------------------------------------------------------------------------
// AddLine  (thread-safe)
// ---------------------------------------------------------------------------
void ConsoleWindow::AddLine(const std::wstring& line, ConsoleLineColor type)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_buffer.push_back({line, type});
    while (static_cast<int>(m_buffer.size()) > CONSOLE_MAX_LINES)
        m_buffer.pop_front();
    m_scrollOffset = 0;
}

// ---------------------------------------------------------------------------
// Scroll
// ---------------------------------------------------------------------------
void ConsoleWindow::Scroll(int delta)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const int totalLines = static_cast<int>(m_buffer.size());
    const int maxOffset  = std::max(0, totalLines - m_visibleLines.load());
    m_scrollOffset = std::clamp(m_scrollOffset + delta, 0, maxOffset);
}

// ---------------------------------------------------------------------------
// Touch: pinch zoom and drag scrolling
// ---------------------------------------------------------------------------
void ConsoleWindow::PinchZoom(float ratio)
{
    if (!bIsVisible || !(ratio > 0.0f)) return;
    m_textZoom.store(std::clamp(m_textZoom.load() * ratio, 1.0f, 4.0f));
}

void ConsoleWindow::DragScroll(float dyPixels)
{
    if (!bIsVisible) return;
    // Whole lines are scrolled; the left-over fraction is carried to the next movement so a slow drag still moves.
    m_dragRemainder += dyPixels / std::max(1.0f, m_lineHeight.load());
    const int lines = static_cast<int>(m_dragRemainder);
    if (lines != 0) { m_dragRemainder -= static_cast<float>(lines); Scroll(lines); }
}

bool ConsoleWindow::ContainsTextPoint(float x, float y) const
{
    // The scroll bar track cached by RenderContent bounds the text on the right (with the same 8 px tolerance as its click test) and below.
    return bIsVisible && m_sbH > 0.0f && x >= CONSOLE_WIN_X && x < m_sbX - 8.0f
        && y >= CONSOLE_WIN_Y + CONSOLE_TITLEBAR_H && y < m_sbY + m_sbH;
}

// ---------------------------------------------------------------------------
// Clear
// ---------------------------------------------------------------------------
void ConsoleWindow::Clear()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_buffer.clear();
    m_scrollOffset = 0;
}

// ---------------------------------------------------------------------------
// SetCommandCallback
// ---------------------------------------------------------------------------
void ConsoleWindow::SetCommandCallback(std::function<void(const std::wstring&)> cb)
{
    m_commandCallback = std::move(cb);
}

// ---------------------------------------------------------------------------
// Private keyboard / wheel callbacks
// ---------------------------------------------------------------------------
// m_cmdLine / m_cursorPos are read by RenderContent on the render thread while these
// handlers mutate them on the input thread — all access goes through m_mutex (the same
// lock RenderContent already takes for m_buffer) to avoid a torn read mid-mutation.
void ConsoleWindow::OnCharInput(wchar_t c)
{
    if (!bIsVisible) return;
    if (c >= 32 && c != 127) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cursorPos = std::clamp(m_cursorPos, 0, static_cast<int>(m_cmdLine.size()));
        m_cmdLine.insert(m_cmdLine.begin() + m_cursorPos, c);
        ++m_cursorPos;
        // Keep cursor visible while the user is actively typing.
        m_cursorVisible  = true;
        m_lastCursorFlip = std::chrono::steady_clock::now();
    }
}

void ConsoleWindow::OnBackspace()
{
    if (!bIsVisible) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cmdLine.empty() || m_cursorPos <= 0) return;
    m_cmdLine.erase(m_cmdLine.begin() + m_cursorPos - 1);
    --m_cursorPos;
    // Keep cursor visible while the user is actively editing.
    m_cursorVisible  = true;
    m_lastCursorFlip = std::chrono::steady_clock::now();
}

void ConsoleWindow::OnEnter()
{
    // Snapshot-and-clear the command line before processing it: some commands (e.g.
    // "test <template> window") do real work — creating windows, adding controls — which
    // can take long enough for the render thread to read m_cmdLine/m_cursorPos mid-command
    // if they're left holding the just-submitted text. Clearing first closes that window.
    std::wstring submitted;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!bIsVisible || m_cmdLine.empty()) return;
        submitted = m_cmdLine;
        m_cmdLine.clear();
        m_cursorPos = 0;
    }
    AddLine(L"> " + submitted);
    ProcessCommand(submitted);
}

void ConsoleWindow::OnArrowLeft()
{
    if (!bIsVisible) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cursorPos <= 0) return;
    --m_cursorPos;
    m_cursorVisible  = true;
    m_lastCursorFlip = std::chrono::steady_clock::now();
}

void ConsoleWindow::OnArrowRight()
{
    if (!bIsVisible) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_cursorPos >= static_cast<int>(m_cmdLine.size())) return;
    ++m_cursorPos;
    m_cursorVisible  = true;
    m_lastCursorFlip = std::chrono::steady_clock::now();
}

void ConsoleWindow::OnMouseWheel(int delta)
{
    if (!bIsVisible) return;
    Scroll(delta > 0 ? 3 : -3);
}

// ---------------------------------------------------------------------------
// ProcessCommand
// ---------------------------------------------------------------------------
// Dispatches the submitted command line.  Built-in commands are handled first
// (case-insensitive, leading/trailing whitespace is stripped).  If the input
// does not match a built-in the external m_commandCallback receives it.  When
// no callback is registered and the command is unknown, an error line is
// printed to the buffer.
void ConsoleWindow::ProcessCommand(const std::wstring& raw)
{
    // Strip leading and trailing whitespace.
    const size_t first = raw.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return;                // blank / whitespace-only
    const size_t last    = raw.find_last_not_of(L" \t");
    const std::wstring trimmed = raw.substr(first, last - first + 1);

    // Lowercase copy for case-insensitive matching.
    std::wstring lower = trimmed;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);

    // --- Built-in: clear ---
    if (lower == L"clear") {
        Clear();
        return;
    }

    // --- Built-in: /about - one-off dump of the debug information (all build types) ---
    if (lower == L"/about" || lower == L"about") {
        m_aboutPending.store(true);
        return;
    }

    // --- Built-in: close — hide the console ---
    if (lower == L"close") {
        Toggle();
        return;
    }

    // --- Built-in: top — scroll to oldest (top) of buffer ---
    if (lower == L"top") {
        std::lock_guard<std::mutex> lock(m_mutex);
        const int totalLines = static_cast<int>(m_buffer.size());
        m_scrollOffset = std::max(0, totalLines - m_visibleLines.load());
        return;
    }

    // -----------------------------------------------------------------------
    // DEBUG-only built-in commands — stripped from Release builds entirely.
    // -----------------------------------------------------------------------
#if defined(_DEBUG)
    // --- Built-in (DEBUG): test load dialog ---
    // Creates a GUIWindows Load Dialog and verifies it can be opened and closed.
    if (lower == L"test load dialog") {
        if (!m_guiMgr) {
            AddLine(L"test load dialog: GUIManager is not available.", ConsoleLineColor::Warning);
            return;
        }
        m_guiMgr->CreateLoadDialog(
            L"Test Load Dialog",
            L"C:\\",
            { { L"All Files (*.*)", L"*.*" } },
            [this](const std::wstring& path) {
                AddLine(L"Load dialog confirmed: " + path);
            },
            [this]() {
                AddLine(L"Load dialog cancelled.");
            });
        return;
    }

    // --- Built-in (DEBUG): test save dialog ---
    // Creates a GUIWindows Save Dialog and verifies it can be opened and closed.
    if (lower == L"test save dialog") {
        if (!m_guiMgr) {
            AddLine(L"test save dialog: GUIManager is not available.", ConsoleLineColor::Warning);
            return;
        }
        m_guiMgr->CreateSaveDialog(
            L"Test Save Dialog",
            L"C:\\",
            L"untitled.txt",
            { { L"All Files (*.*)", L"*.*" } },
            [this](const std::wstring& path) {
                AddLine(L"Save dialog confirmed: " + path);
            },
            [this]() {
                AddLine(L"Save dialog cancelled.");
            });
        return;
    }

    // --- Built-in (DEBUG): test <template> window ---
    // Opens a GUIWindow using the named GUIWindowTemplateType so its chrome can be
    // eyeballed without wiring it into real game UI. Re-running with the same
    // template replaces the previously opened test window for that template.
    if (lower.rfind(L"test ", 0) == 0 && lower.size() > 5 + 7 &&
        lower.compare(lower.size() - 7, 7, L" window") == 0) {
        const std::wstring templateNameLower = lower.substr(5, lower.size() - 5 - 7);

        GUIWindowTemplateType templateType;
        if (!ParseGUIWindowTemplateName(templateNameLower, templateType)) {
            AddLine(L"test " + templateNameLower + L" window: unknown GUI template \"" + templateNameLower + L"\".",
                    ConsoleLineColor::Warning);
            return;
        }
        if (!m_guiMgr) {
            AddLine(L"test window: GUIManager is not available.", ConsoleLineColor::Warning);
            return;
        }

        const std::string windowName = TEST_WINDOW_NAME_PREFIX + std::string(templateNameLower.begin(), templateNameLower.end());
        if (m_guiMgr->GetWindow(windowName))
            m_guiMgr->RemoveWindow(windowName);

        m_guiMgr->CreateMyWindow(
            windowName,
            GUIWindowType::Dialog,
            Vector2(200.0f, 150.0f),
            Vector2(400.0f, 300.0f),
            MyColor(0, 0, 0, 0),
            -1,
            templateType,
            templateNameLower);

        // Close button, top-right — margin is larger than the codebase's usual 4px so it
        // clears rounded-corner templates (e.g. BasicCurved1) and any title-bar caption text.
        auto testWin = m_guiMgr->GetWindow(windowName);
        if (testWin) {
            constexpr float kCloseButtonMargin = 10.0f;

            // News1's right-side bar (NEWS1_BORDER_THICKNESS) sits inside the window's own
            // edge, unlike other templates' borders/title bars which the usual margin already
            // clears — add its thickness plus a small gap so the button doesn't overlap it.
            const float rightClearance = (templateType == GUIWindowTemplateType::News1)
                ? (kCloseButtonMargin + NEWS1_BORDER_THICKNESS + 4.0f)
                : kCloseButtonMargin;

            // QuitWindow and the *Gradient templates raised their caption 3px within the title
            // bar (see GUITemplates.cpp's GRADIENTWIN_CAPTION_Y_RAISE) — raise the close button
            // by the same amount so it stays aligned with the caption.
            const bool isGradientFamily =
                templateType == GUIWindowTemplateType::QuitWindow    ||
                templateType == GUIWindowTemplateType::RedGradient   ||
                templateType == GUIWindowTemplateType::GreenGradient ||
                templateType == GUIWindowTemplateType::GreyGradient  ||
                templateType == GUIWindowTemplateType::BlueGradient  ||
                templateType == GUIWindowTemplateType::BrownGradient ||
                templateType == GUIWindowTemplateType::YellowGradient;
            constexpr float kGradientCaptionRaise = 3.0f;
            const float topMargin = isGradientFamily ? (kCloseButtonMargin - kGradientCaptionRaise) : kCloseButtonMargin;

            // Plain drawn button — no texture/image, just a solid-colour box with an "X" label.
            // For the gradient family, colour-match it to the template's title-bar accent
            // rather than the fixed dark-red used by every other template.
            GUIControl btnClose;
            btnClose.type        = GUIControlType::Button;
            btnClose.position    = Vector2((testWin->position.x + testWin->size.x) - (CLOSEWINBUTTON_SIZE + rightClearance),
                                            testWin->position.y + topMargin);
            btnClose.size        = Vector2(CLOSEWINBUTTON_SIZE, CLOSEWINBUTTON_SIZE);
            if (isGradientFamily) {
                const MyColor accent = GetGUIWindowTemplateAccentColor(templateType);
                auto lighten = [](const MyColor& c, int amount) {
                    return MyColor(static_cast<uint8_t>(std::min(255, c.r + amount)),
                                    static_cast<uint8_t>(std::min(255, c.g + amount)),
                                    static_cast<uint8_t>(std::min(255, c.b + amount)),
                                    c.a);
                };
                btnClose.bgColor    = accent;
                btnClose.hoverColor = lighten(accent, 40);
                btnClose.txtColor   = (templateType == GUIWindowTemplateType::YellowGradient)
                                        ? MyColor(20, 20, 20, 255)
                                        : MyColor(240, 240, 240, 255);
            } else {
                btnClose.bgColor     = MyColor(120, 0, 0, 255);
                btnClose.hoverColor  = MyColor(180, 30, 30, 255);
                btnClose.txtColor    = MyColor(240, 240, 240, 255);
            }
            btnClose.label       = L"X";
            btnClose.lblFontSize = 10.0f;
            btnClose.bold        = true;
            btnClose.isVisible   = true;

            GUIManager* guiMgr = m_guiMgr;
            btnClose.onMouseBtnDown = [guiMgr, windowName]() {
                if (guiMgr) guiMgr->RemoveWindow(windowName);
            };
            testWin->AddControl(btnClose);
            testWin->isVisible = true;
        }

        AddLine(L"Opened test window for template \"" + templateNameLower + L"\".");
        return;
    }

    // --- Built-in (DEBUG): test window (no template name given) ---
    if (lower == L"test window") {
        AddLine(L"test window: usage is \"test <template> window\", e.g. \"test Tech1 window\".",
                ConsoleLineColor::Warning);
        return;
    }

    // --- Built-in (DEBUG): close test window ---
    // Closes every window previously opened via "test <template> window".
    if (lower == L"close test window") {
        if (!m_guiMgr) {
            AddLine(L"close test window: GUIManager is not available.", ConsoleLineColor::Warning);
            return;
        }

        std::vector<std::string> testWindowNames;
        for (const auto& kv : m_guiMgr->windows) {
            if (kv.first.rfind(TEST_WINDOW_NAME_PREFIX, 0) == 0)
                testWindowNames.push_back(kv.first);
        }
        for (const auto& name : testWindowNames)
            m_guiMgr->RemoveWindow(name);

        AddLine(testWindowNames.empty()
            ? L"close test window: no test windows were open."
            : L"Closed " + std::to_wstring(testWindowNames.size()) + L" test window(s).");
        return;
    }

    // --- Built-in (DEBUG): help ---
    // Loads help.dat, dumps its contents line-by-line to the console, then
    // explicitly releases the read buffer.
    if (lower == L"help") {
        FILE* fp = nullptr;
        #if defined(PLATFORM_WINDOWS)
            fopen_s(&fp, "help.dat", "rb");
        #else
            fp = fopen("help.dat", "rb");
        #endif
        if (!fp) {
            AddLine(L"help: could not open help.dat", ConsoleLineColor::Error);
            return;
        }

        fseek(fp, 0, SEEK_END);
        const long fileSize = ftell(fp);
        fseek(fp, 0, SEEK_SET);

        if (fileSize <= 0) {
            fclose(fp);
            AddLine(L"help: help.dat is empty.", ConsoleLineColor::Warning);
            return;
        }

        // Allocate raw buffer — must be explicitly released after use.
        char* buf = new char[static_cast<size_t>(fileSize) + 1];
        fread(buf, 1, static_cast<size_t>(fileSize), fp);
        fclose(fp);
        buf[fileSize] = '\0';

        // Walk the buffer and emit one console line per text line.
        const char* p   = buf;
        const char* end = buf + fileSize;
        while (p < end) {
            // Locate next newline or end of buffer.
            const char* nl = p;
            while (nl < end && *nl != '\n') ++nl;

            // Build the narrow line, strip any trailing carriage return.
            std::string narrow(p, nl);
            if (!narrow.empty() && narrow.back() == '\r')
                narrow.pop_back();

            // Narrow-to-wide: valid for ASCII / Latin-1 help text.
            AddLine(std::wstring(narrow.begin(), narrow.end()));

            p = (nl < end) ? nl + 1 : end;
        }

        // Explicitly release the read buffer.
        delete[] buf;
        buf = nullptr;

        return;
    }
#endif  // _DEBUG

    // --- External command handler ---
    if (m_commandCallback) {
        m_commandCallback(trimmed);
        return;
    }

    // Unknown command — no handler registered and not a built-in.
    AddLine(L"> Command [" + trimmed + L"] is unknown.", ConsoleLineColor::Warning);
}

// ---------------------------------------------------------------------------
// PrintAbout
// ---------------------------------------------------------------------------
// Same facts as the F2 overlay, one console line per text line.  Render thread only; must be
// called while m_mutex is NOT held, because AddLine() takes it.
void ConsoleWindow::PrintAbout(Renderer& r)
{
    // A back-end that never calls SysDebugFrame() leaves the size at zero: use the renderer's.
    if (g_sysClientW.load() <= 0 || g_sysClientH.load() <= 0) {
        g_sysClientW.store(r.iOrigWidth);
        g_sysClientH.store(r.iOrigHeight);
    }

    const auto coords = r.myCamera.GetPosition();
    const std::wstring text = SysDebugInfoTextW(myMouseCoords.x, myMouseCoords.y,
        coords.x, coords.y, coords.z,
        r.myCamera.m_yaw, r.myCamera.m_pitch, lightsManager.GetLightCount());

    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        AddLine(text.substr(start, end - start));
        start = end + 1;
    }
}

// ---------------------------------------------------------------------------
// HandleScrollbarClick  (onCustomMouseInput callback)
// ---------------------------------------------------------------------------
void ConsoleWindow::HandleScrollbarClick(float x, float y)
{
    if (!bIsVisible || m_sbH <= 0.0f || m_knobH <= 0.0f) return;

    // X: expand hit area by 8px on each side so the narrow scrollbar is easy to grab.
    constexpr float kXTolerance = 8.0f;
    if (x < m_sbX - kXTolerance || x > m_sbX + CONSOLE_SCROLLBAR_W + kXTolerance) return;

    // Y: accept only the knob (thumb) area so dragging behaves predictably.
    constexpr float kYTolerance = 4.0f;
    if (y < m_knobY - kYTolerance || y > m_knobY + m_knobH + kYTolerance) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    const int totalLines = static_cast<int>(m_buffer.size());
    const int maxOffset  = std::max(0, totalLines - m_visibleLines.load());
    if (maxOffset == 0) return;

    // Map the click position within the track to a scroll offset.
    // top of track = maxOffset (oldest lines); bottom = 0 (newest lines).
    const float t  = 1.0f - (y - m_sbY) / m_sbH;
    m_scrollOffset = std::clamp(static_cast<int>(t * static_cast<float>(maxOffset) + 0.5f), 0, maxOffset);
}

// ---------------------------------------------------------------------------
// RenderContent  (onCustomRender callback)
// ---------------------------------------------------------------------------
// Draws the full console overlay — border, title bar, text area, scrollbar,
// and command-line bar.  Also keeps the GUIWindow bounds up to date each
// frame so focus and hit-testing always match what is visually drawn.
void ConsoleWindow::RenderContent(Renderer* r)
{
    if (!bIsVisible || !r) return;
    if (!r->bIsInitialized.load()) return;
    if (threadManager.threadVars.bIsShuttingDown.load() ||
        threadManager.threadVars.bIsResizing.load()) return;

    // A pending "/about" is answered here, before m_mutex is taken for drawing.
    if (m_aboutPending.exchange(false)) PrintAbout(*r);

    // Cursor blink — flip visibility every 1 second.
    {
        auto now     = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastCursorFlip).count();
        if (elapsed >= 1000) {
            m_cursorVisible  = !m_cursorVisible;
            m_lastCursorFlip = now;
        }
    }

    // Font size scaled to screen height; ~10pt at 1080p, clamped to [8, 12].
    // OpenGL uses GDI which renders ~10% wider than DWrite; a slightly smaller
    // font (÷120 instead of ÷108) keeps lines from reaching the scrollbar.
    #if defined(__USE_OPENGL__)
        const float fontSize   = std::clamp(static_cast<float>(r->iOrigHeight) / 120.0f, 7.0f, 12.0f);
    #else
        const float fontSize   = std::clamp(static_cast<float>(r->iOrigHeight) / 108.0f, 8.0f, 14.0f);
    #endif
    // The log text is drawn at the pinch-zoom size; the title and command bars keep the base size (their heights are fixed).
    const float textSize   = fontSize * m_textZoom.load();
    const float lineHeight = textSize + 4.0f * m_textZoom.load();
    m_lineHeight.store(lineHeight);

    // Window geometry — computed from current screen size each frame.
    const float winW     = std::clamp(static_cast<float>(r->iOrigWidth)  * CONSOLE_WIN_W_PCT,
                                      CONSOLE_WIN_W_MIN, CONSOLE_WIN_W_MAX);
    const float winH     = static_cast<float>(r->iOrigHeight) - CONSOLE_WIN_H_MARGIN;
    const float winX     = CONSOLE_WIN_X;
    const float winY     = CONSOLE_WIN_Y;
    const float contentH  = winH - CONSOLE_TITLEBAR_H;
    const float textAreaH = contentH - CONSOLE_CMDBAR_H - 1.0f;
    const int   visibleLines = std::max(1, static_cast<int>((textAreaH - CONSOLE_PADDING * 2.0f) / lineHeight));
    m_visibleLines.store(visibleLines);

    // Keep the GUIWindow bounds in sync so hit-testing matches the visual draw.
    if (auto win = m_guiWin.lock()) {
        win->position = Vector2(winX, winY);
        win->size     = Vector2(winW, winH);
    }

    // -----------------------------------------------------------------------
    // 3D panel helpers — matching GUIManager Panel raised/sunken bevel style.
    // -----------------------------------------------------------------------
    // Raised: drop shadow behind, outer bevel top/left bright bottom/right dark,
    //         inner bevel same logic at half-alpha for double depth.
    // Sunken: no shadow, reversed bevel directions.
    auto DrawRaisedPanel = [&](float x, float y, float w, float h, MyColor bg) {
        r->DrawRectangle(Vector2(x + 3.0f, y + 3.0f), Vector2(w, h),
                         MyColor(0, 0, 0, 85), true);
        r->DrawRectangle(Vector2(x, y), Vector2(w, h), bg, true);
        const MyColor oH(88, 94, 118, 220), oS(8, 10, 18, 220);
        r->DrawRectangle(Vector2(x,       y),         Vector2(w, 1.0f), oH, true);
        r->DrawRectangle(Vector2(x,       y),         Vector2(1.0f, h), oH, true);
        r->DrawRectangle(Vector2(x,       y + h - 1.0f), Vector2(w, 1.0f), oS, true);
        r->DrawRectangle(Vector2(x + w - 1.0f, y),   Vector2(1.0f, h), oS, true);
        const MyColor iH(60, 65, 84, 160), iS(14, 16, 26, 160);
        r->DrawRectangle(Vector2(x + 1.0f, y + 1.0f),       Vector2(w - 2.0f, 1.0f), iH, true);
        r->DrawRectangle(Vector2(x + 1.0f, y + 1.0f),       Vector2(1.0f, h - 2.0f), iH, true);
        r->DrawRectangle(Vector2(x + 1.0f, y + h - 2.0f),   Vector2(w - 2.0f, 1.0f), iS, true);
        r->DrawRectangle(Vector2(x + w - 2.0f, y + 1.0f),   Vector2(1.0f, h - 2.0f), iS, true);
    };

    auto DrawSunkenPanel = [&](float x, float y, float w, float h, MyColor bg) {
        r->DrawRectangle(Vector2(x, y), Vector2(w, h), bg, true);
        const MyColor oH(8, 10, 18, 230), oS(88, 94, 118, 220);
        r->DrawRectangle(Vector2(x,       y),         Vector2(w, 1.0f), oH, true);
        r->DrawRectangle(Vector2(x,       y),         Vector2(1.0f, h), oH, true);
        r->DrawRectangle(Vector2(x,       y + h - 1.0f), Vector2(w, 1.0f), oS, true);
        r->DrawRectangle(Vector2(x + w - 1.0f, y),   Vector2(1.0f, h), oS, true);
        const MyColor iH(14, 16, 26, 180), iS(60, 65, 84, 180);
        r->DrawRectangle(Vector2(x + 1.0f, y + 1.0f),       Vector2(w - 2.0f, 1.0f), iH, true);
        r->DrawRectangle(Vector2(x + 1.0f, y + 1.0f),       Vector2(1.0f, h - 2.0f), iH, true);
        r->DrawRectangle(Vector2(x + 1.0f, y + h - 2.0f),   Vector2(w - 2.0f, 1.0f), iS, true);
        r->DrawRectangle(Vector2(x + w - 2.0f, y + 1.0f),   Vector2(1.0f, h - 2.0f), iS, true);
    };

    // --- Window drop shadow ---
    r->DrawRectangle(Vector2(winX + 4.0f, winY + 4.0f), Vector2(winW, winH),
                     MyColor(0, 0, 0, 90), true);

    // --- Window background + outer raised double-bevel ---
    r->DrawRectangle(Vector2(winX, winY), Vector2(winW, winH),
                     MyColor(22, 28, 48, 248), true);
    {
        const MyColor oH(88, 94, 118, 220), oS(8, 10, 18, 220);
        r->DrawRectangle(Vector2(winX,            winY),              Vector2(winW, 1.0f),  oH, true);
        r->DrawRectangle(Vector2(winX,            winY),              Vector2(1.0f, winH),  oH, true);
        r->DrawRectangle(Vector2(winX,            winY + winH - 1.0f), Vector2(winW, 1.0f), oS, true);
        r->DrawRectangle(Vector2(winX + winW - 1.0f, winY),          Vector2(1.0f, winH),  oS, true);
        const MyColor iH(60, 65, 84, 160), iS(14, 16, 26, 160);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + 1.0f),          Vector2(winW - 2.0f, 1.0f),  iH, true);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + 1.0f),          Vector2(1.0f, winH - 2.0f),  iH, true);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + winH - 2.0f),   Vector2(winW - 2.0f, 1.0f),  iS, true);
        r->DrawRectangle(Vector2(winX + winW - 2.0f, winY + 1.0f),   Vector2(1.0f, winH - 2.0f),  iS, true);
    }

    // --- Title bar — solid 3D raised (no images), three-zone shading ---
    // Zone 1: dark base fill (whole bar — establishes deepest colour)
    r->DrawRectangle(Vector2(winX, winY), Vector2(winW, CONSOLE_TITLEBAR_H),
                     MyColor(10, 38, 92, 255), true);
    // Zone 2: bottom shadow band (lower 35% — darkens the bottom for depth)
    r->DrawRectangle(Vector2(winX, winY + std::floor(CONSOLE_TITLEBAR_H * 0.65f)),
                     Vector2(winW, std::ceil(CONSOLE_TITLEBAR_H * 0.35f)),
                     MyColor(4, 14, 42, 200), true);
    // Zone 3: upper lighter band (top 52% — bright highlight pushes top forward)
    r->DrawRectangle(Vector2(winX, winY),
                     Vector2(winW, std::floor(CONSOLE_TITLEBAR_H * 0.52f)),
                     MyColor(44, 96, 182, 215), true);
    // Zone 4: top sheen strip — sharp bright line at very top (glass edge)
    r->DrawRectangle(Vector2(winX + 1.0f, winY + 1.0f), Vector2(winW - 2.0f, 2.0f),
                     MyColor(105, 165, 240, 110), true);
    // Outer raised bevel on title bar
    {
        const MyColor oH(88, 94, 118, 200), oS(6, 8, 18, 230);
        r->DrawRectangle(Vector2(winX,              winY),                              Vector2(winW, 1.0f),              oH, true);
        r->DrawRectangle(Vector2(winX,              winY),                              Vector2(1.0f, CONSOLE_TITLEBAR_H), oH, true);
        r->DrawRectangle(Vector2(winX,              winY + CONSOLE_TITLEBAR_H - 1.0f), Vector2(winW, 1.0f),              oS, true);
        r->DrawRectangle(Vector2(winX + winW - 1.0f, winY),                            Vector2(1.0f, CONSOLE_TITLEBAR_H), oS, true);
        const MyColor iH(60, 65, 84, 140), iS(14, 16, 26, 150);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + 1.0f),                            Vector2(winW - 2.0f, 1.0f),                   iH, true);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + 1.0f),                            Vector2(1.0f, CONSOLE_TITLEBAR_H - 2.0f),     iH, true);
        r->DrawRectangle(Vector2(winX + 1.0f, winY + CONSOLE_TITLEBAR_H - 2.0f),       Vector2(winW - 2.0f, 1.0f),                   iS, true);
        r->DrawRectangle(Vector2(winX + winW - 2.0f, winY + 1.0f),                     Vector2(1.0f, CONSOLE_TITLEBAR_H - 2.0f),     iS, true);
    }

    const float tbTextY = winY + (CONSOLE_TITLEBAR_H - fontSize) * 0.5f - 1.0f;
    r->DrawMyText(L"Console",
                  Vector2(winX + 8.0f, tbTextY),
                  MyColor(220, 235, 255, 255),
                  fontSize);

    // --- Content area background (~70% opacity so scene shows through) ---
    const float contentX = winX;
    const float contentY = winY + CONSOLE_TITLEBAR_H;
    r->DrawRectangle(Vector2(contentX, contentY), Vector2(winW, contentH),
                     MyColor(12, 18, 30, 178), true);

    // --- Scrollbar (sunken track) ---
    const float sbX = contentX + winW - CONSOLE_SCROLLBAR_W;
    // 1px separator between text area and scrollbar
    r->DrawRectangle(Vector2(sbX - 1.0f, contentY), Vector2(1.0f, textAreaH),
                     MyColor(8, 10, 18, 210), true);
    DrawSunkenPanel(sbX, contentY, CONSOLE_SCROLLBAR_W, textAreaH, MyColor(15, 24, 44, 255));

    const float trackX = sbX + 1.0f;
    const float trackY = contentY + 1.0f;
    const float trackW = CONSOLE_SCROLLBAR_W - 2.0f;
    const float trackH = textAreaH - 2.0f;

    m_sbX = trackX;
    m_sbY = trackY;
    m_sbH = trackH;

    // --- Text lines and scrollbar thumb (under buffer lock) ---
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        const int totalLines = static_cast<int>(m_buffer.size());
        const int maxOffset  = std::max(0, totalLines - visibleLines);
        m_scrollOffset       = std::clamp(m_scrollOffset, 0, maxOffset);

        // Scrollbar thumb — raised mini-panel for 3D look
        if (totalLines > 0) {
            const float fillRatio = std::min(1.0f,
                static_cast<float>(visibleLines) / static_cast<float>(totalLines));
            const float thumbH = std::max(8.0f, trackH * fillRatio);
            const float thumbT = (maxOffset > 0)
                ? (trackH - thumbH) * (1.0f - static_cast<float>(m_scrollOffset) /
                                                static_cast<float>(maxOffset))
                : trackH - thumbH;

            const float tx = trackX + 1.0f;
            const float ty = trackY + thumbT;
            const float tw = trackW - 2.0f;
            const float th = thumbH;

            // Thumb drop shadow
            r->DrawRectangle(Vector2(tx + 1.0f, ty + 1.0f), Vector2(tw, th),
                             MyColor(0, 0, 0, 65), true);
            // Thumb body
            r->DrawRectangle(Vector2(tx, ty), Vector2(tw, th),
                             MyColor(52, 110, 200, 255), true);
            // Top highlight
            r->DrawRectangle(Vector2(tx, ty), Vector2(tw, 1.0f),
                             MyColor(90, 155, 235, 220), true);
            // Bottom shadow
            r->DrawRectangle(Vector2(tx, ty + th - 1.0f), Vector2(tw, 1.0f),
                             MyColor(18, 52, 108, 220), true);
            // Left highlight
            r->DrawRectangle(Vector2(tx, ty), Vector2(1.0f, th),
                             MyColor(80, 140, 220, 180), true);
            // Right shadow
            r->DrawRectangle(Vector2(tx + tw - 1.0f, ty), Vector2(1.0f, th),
                             MyColor(18, 48, 100, 180), true);

            // Cache knob bounds for mouse hit-testing in HandleScrollbarClick.
            m_knobY = ty;
            m_knobH = th;
        } else {
            m_knobY = trackY;
            m_knobH = 0.0f;
        }

        // Determine which buffer lines are visible.
        int endIdx   = std::clamp(totalLines - m_scrollOffset, 0, totalLines);
        int startIdx = std::max(0, endIdx - visibleLines);

        const float textAreaW = winW - CONSOLE_SCROLLBAR_W - CONSOLE_PADDING;
        const int approxCPL = std::max(1, static_cast<int>(textAreaW / (textSize * 0.60f)));

        // Word-wrap buffer entries into flat display rows (no renderer text-measurement).
        struct DisplayRow { std::wstring text; MyColor color; };
        std::vector<DisplayRow> displayRows;
        displayRows.reserve(static_cast<size_t>(visibleLines) * 2);

        for (int i = startIdx; i < endIdx; ++i) {
            const ConsoleLine& cl = m_buffer[i];
            MyColor lineColor;
            switch (cl.type) {
            case ConsoleLineColor::Warning: lineColor = MyColor(255, 220,   0, 255); break;
            case ConsoleLineColor::Error:   lineColor = MyColor(255, 140,   0, 255); break;
            default:                        lineColor = MyColor(210, 210, 210, 255); break;
            }

            const std::wstring& src = cl.text;
            if (src.empty() || static_cast<int>(src.size()) <= approxCPL) {
                displayRows.push_back({src, lineColor});
            } else {
                std::wstring curRow;
                int curLen = 0;
                size_t pos = 0;
                while (pos < src.size()) {
                    size_t wEnd = src.find(L' ', pos);
                    const bool lastWord = (wEnd == std::wstring::npos);
                    if (lastWord) wEnd = src.size();
                    const int wLen   = static_cast<int>(wEnd - pos);
                    const int needed = wLen + (curLen > 0 ? 1 : 0);
                    if (curLen + needed > approxCPL && curLen > 0) {
                        displayRows.push_back({curRow, lineColor});
                        curRow.clear();
                        curLen = 0;
                    }
                    if (curLen > 0) { curRow += L' '; ++curLen; }
                    // A word longer than a whole row (a path, a hex dump) is cut into row-sized pieces, so zoomed text never runs off the window.
                    size_t from = pos; int left = wLen;
                    while (curLen + left > approxCPL) {
                        const int take = std::max(1, approxCPL - curLen);
                        curRow.append(src, from, static_cast<size_t>(take));
                        displayRows.push_back({curRow, lineColor});
                        curRow.clear(); curLen = 0;
                        from += static_cast<size_t>(take); left -= take;
                    }
                    curRow.append(src, from, static_cast<size_t>(left));
                    curLen += left;
                    if (lastWord) break;
                    pos = wEnd + 1;
                }
                if (!curRow.empty())
                    displayRows.push_back({curRow, lineColor});
            }
        }

        // Render display rows anchored to the bottom of the text area.
        const int totalDR   = static_cast<int>(displayRows.size());
        const int showStart = std::max(0, totalDR - visibleLines);
        const int showCount = totalDR - showStart;
        const float textStartY = contentY + CONSOLE_PADDING +
                                 static_cast<float>(visibleLines - showCount) * lineHeight;

        for (int i = 0; i < showCount; ++i) {
            const DisplayRow& dr = displayRows[static_cast<size_t>(showStart + i)];
            r->DrawMyText(dr.text,
                          Vector2(contentX + CONSOLE_PADDING, textStartY + static_cast<float>(i) * lineHeight),
                          Vector2(textAreaW, lineHeight),
                          dr.color,
                          textSize);
        }
    }

    // --- Command-line separator — ridge line (dark groove + light counter-edge) ---
    const float cmdSepY = contentY + textAreaH;
    r->DrawRectangle(Vector2(contentX, cmdSepY),        Vector2(winW, 1.0f),
                     MyColor(6, 8, 18, 240), true);
    r->DrawRectangle(Vector2(contentX, cmdSepY + 1.0f), Vector2(winW, 1.0f),
                     MyColor(55, 68, 100, 200), true);

    // --- Command-line bar (raised panel) ---
    const float cmdBarY = cmdSepY + 2.0f;
    const float cmdBarH = CONSOLE_CMDBAR_H - 1.0f;
    DrawRaisedPanel(contentX, cmdBarY, winW, cmdBarH, MyColor(16, 22, 42, 235));

    const float cmdTextY = cmdBarY + (cmdBarH - fontSize) * 0.5f - 1.0f;
    const float cmdTextX = contentX + CONSOLE_PADDING;

    // Snapshot under lock — OnCharInput/OnBackspace/OnEnter/etc. mutate m_cmdLine and
    // m_cursorPos from the input thread, so reading the live members piecemeal here risked
    // indexing a string that shrank between the size check and the character loop below.
    std::wstring cmdLineSnapshot;
    int cursorPosSnapshot = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        cmdLineSnapshot   = m_cmdLine;
        cursorPosSnapshot = m_cursorPos;
    }

    r->DrawMyText(L"> " + cmdLineSnapshot,
                  Vector2(cmdTextX, cmdTextY),
                  MyColor(160, 220, 160, 255),
                  fontSize);

    if (m_cursorVisible) {
        // Sum character widths up to the cursor (prefixed by "> ") for precise placement.
        float cursorOffX = r->GetCharacterWidth(L'>', fontSize) + r->GetCharacterWidth(L' ', fontSize);
        const int limit = std::clamp(cursorPosSnapshot, 0, static_cast<int>(cmdLineSnapshot.size()));
        for (int ci = 0; ci < limit; ++ci)
            cursorOffX += r->GetCharacterWidth(cmdLineSnapshot[ci], fontSize);
        r->DrawMyText(L"_", Vector2(cmdTextX + cursorOffX, cmdTextY),
                      MyColor(160, 220, 160, 255), fontSize);
    }
}
