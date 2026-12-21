# Guru Meditation alerts (`CriticalAlert.h`)

An Amiga style alert that replaces the error message boxes. Rendering pauses, the screen clears to black and a flashing box appears at the top. Left click, tap, Enter, Space or Escape confirms (ignored for the first 0.6 s).

| Border | Raised by | After confirming |
|---|---|---|
| Red | `LOG_ERROR`, `LOG_CRITICAL`, `LOG_TERMINATION`, fatal start-up failures | the program shuts down |
| Yellow | critical warnings only: `CpgeQueueWarningAlert(...)` | rendering resumes |

```cpp
debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Device lost");   // red
CpgeQueueWarningAlert(L"Save storage is full");                 // yellow (critical warning)
debug.logLevelMessage(LogLevel::LOG_WARNING, L"Sample missing"); // mild: log only, never an alert
```

- Yellow alerts are queued and shown by the main loop, once per distinct message per session. Calls made before the main loop runs are ignored.
- Drawing is native (GDI, X11, AppKit/UIKit, `CpgeCriticalAlert.java`), so it does not depend on the renderer. Every `RenderFrame()` returns early while `g_cpgeRenderHalt` is set.
- On Linux and Android, an error raised before the main loop runs does not shut the program down, so it shows no alert (`LOG_TERMINATION` always does).
