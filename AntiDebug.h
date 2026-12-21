// AntiDebug.h — Release-build debugger-attach check.
//
// This is a basic deterrent, not real protection: it raises the cost of casual
// attach-and-step debugging of shipped Release binaries, nothing more. It does
// not, and cannot, prevent disassembly, static analysis, or a determined
// attacker who patches the check out before it runs. Debug builds never call
// this (UseDebugLibraries / !NDEBUG), so normal development debugging is
// unaffected.
//
// On detection the caller exits the process normally through the engine's
// existing failure path (log + clean shutdown) — no corrupted state, no
// message aimed at the user running the check; it is indistinguishable from
// any other startup failure.
//
//   Windows : IsDebuggerPresent() + CheckRemoteDebuggerPresent() (kernel-mode
//             debuggers and most anti-anti-debug shims do not fool either).
//   Linux   : TracerPid in /proc/self/status (set by ptrace, which gdb/strace
//             use to attach).
//   Other platforms (Android, Apple): not implemented — returns false.
namespace CpgeAntiDebug
{
    // True if a debugger appears to be attached to this process right now.
    // Cheap (a couple of syscalls at most): safe to call once at startup.
    bool DebuggerAttached();
}
