// AntiDebug.cpp — see AntiDebug.h.
//
// Deliberately self-contained (like SingleInstance.cpp): no Includes.h, so
// this has no dependency on engine globals and can be called at the very top
// of RunEngine() before anything else is initialized.
#include "AntiDebug.h"

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
    #include <cstdio>
    #include <cstring>
    #include <cstdlib>
#endif

namespace CpgeAntiDebug
{
    bool DebuggerAttached()
    {
#if defined(_WIN32)
        if (IsDebuggerPresent())
            return true;
        // Catches a debugger attached from a different session (e.g. a kernel
        // debugger bridge or remote tool) that IsDebuggerPresent() alone misses.
        BOOL remote = FALSE;
        if (CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote) && remote)
            return true;
        return false;
#elif defined(__linux__) && !defined(__ANDROID__)
        // /proc/self/status carries "TracerPid: <pid>" — non-zero once ptrace
        // (gdb, strace, lldb-server, ...) has attached to this process.
        FILE* status = std::fopen("/proc/self/status", "r");
        if (!status)
            return false;
        char line[256];
        bool traced = false;
        while (std::fgets(line, sizeof(line), status))
        {
            if (std::strncmp(line, "TracerPid:", 10) == 0)
            {
                traced = (std::strtol(line + 10, nullptr, 10) != 0);
                break;
            }
        }
        std::fclose(status);
        return traced;
#else
        return false;       // Android / Apple: not implemented.
#endif
    }
}
