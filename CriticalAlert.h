// CriticalAlert.h -- the Amiga "Guru Meditation" style fatal-error alert, on every platform.
//
// It draws with the platform's own window system, never through the engine renderer, so it still works
// when the renderer is the thing that failed.  Rendering is halted first (g_cpgeRenderHalt), the screen is
// cleared to black and the alert box is shown across the top until the user confirms.
// RED border = fatal (the program shuts down).  YELLOW border = warning (recoverable: rendering resumes on confirm).
#pragma once

#include <atomic>
#include <string>

// Set while an alert is up (and left set after a fatal one: the program is shutting down).  Every RenderFrame() returns at once while it is true.
extern std::atomic<bool> g_cpgeRenderHalt;

// RED.  Blocks the calling thread until the user confirms.  Any thread.  Only the first fatal alert of a session is shown: errors
// raised by the shutdown that follows are logged but not shown again.  The caller does the shutting down.
void CpgeShowCriticalAlert(const wchar_t* kind, const std::wstring& details, unsigned level = 0);

// YELLOW.  For CRITICAL warnings only, called explicitly: ordinary LOG_WARNING messages never come here.  Any thread, never
// blocks: the warning is queued, and each distinct message is shown once per session.  Ignored before the main loop is running.
void CpgeQueueWarningAlert(const std::wstring& details);

// Main loop only, once per iteration: shows a queued warning (blocking until confirmed).  Costs one atomic read when idle.
void CpgeShowPendingWarning();
