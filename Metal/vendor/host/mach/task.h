/* CPGE host shim — NOT an Apple header.
 *
 * The real mach/task.h ships inside Xcode (macOS SDK; the open-source
 * form is the xnu project, whose mach/ umbrella pulls in dozens of
 * interdependent kernel headers and is not vendored here). Nothing in
 * the engine calls into it: ExceptionHandler.h includes it on the Apple
 * arm (PLATFORM_MACOS / PLATFORM_IOS) but ExceptionHandler.cpp uses no
 * task_* symbol at all — the include exists for parity with the macOS
 * exception-handling path. This file exists only so a host syntax check
 * can parse that include. The types a real task.h would provide
 * (task_id_token_t, mach_port_t, kern_return_t) already live in the
 * sibling mach.h shim, which this file includes. On a Mac, or under
 * osxcross with a packaged SDK, the real SDK header is used instead
 * and this file must NOT be on the include path
 * (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_MACH_TASK_H
#define CPGE_HOST_MACH_TASK_H

#include <mach/mach.h>

#endif /* CPGE_HOST_MACH_TASK_H */
