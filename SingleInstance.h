// SingleInstance.h — only ONE CPGE game may run on a machine at a time.
//
// Every renderer build (DX11 / DX12 / OpenGL / Vulkan executables, and the
// Android activity) shares one system-wide lock. The lock is owned by the
// operating system object itself, so it is released automatically when the
// process ends or crashes: there is no lock file to go stale.
//
//   Windows : named mutex in the Global\ namespace (all user sessions).
//   Linux   : abstract-namespace UNIX socket (all users; no file on disk).
//   Android : the same socket; Android already keeps one process per package,
//             this also covers a second activity entry inside that process.
//
// The entry points call Acquire() first and, when it fails, ShowAlreadyRunning()
// and exit. Code that restarts the game must call Release() before it starts
// the new process.
#pragma once

namespace CpgeSingleInstance
{
    // True when this process now holds the lock. False when another instance
    // (or an earlier entry of this process) holds it. If the operating system
    // cannot create the lock at all, true is returned: a broken lock facility
    // must not stop the game from starting.
    bool Acquire();

    // Gives the lock up (also happens automatically at process exit).
    void Release();

    // Shows "CPGE Gaming System already Running!" in a native dialog and (on
    // Windows and Linux) returns when it is dismissed. Android: androidApp is
    // the android_app*; the dialog is shown on the UI thread, the activity is
    // finished when OK is pressed, and the caller keeps pumping events.
    void ShowAlreadyRunning(void* androidApp = nullptr);
}
