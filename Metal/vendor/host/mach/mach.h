/* CPGE host shim — NOT an Apple header.
 *
 * The real mach/mach.h ships inside Xcode (macOS SDK; the open-source
 * form is the xnu project, whose mach/ umbrella pulls in dozens of
 * interdependent kernel headers and is not vendored here). metal-cpp
 * uses exactly two types from it (MTLResource.hpp: setOwner):
 * kern_return_t and task_id_token_t. Their definitions below match the
 * real SDK's public types (xnu osfmk/mach/kern_return.h:
 * `typedef int kern_return_t`; osfmk/mach/task.h:
 * `typedef mach_port_t task_id_token_t`, with mach_port_t an unsigned
 * int). On a Mac, or under osxcross with a packaged SDK, the real SDK
 * header is used instead and this file must NOT be on the include path
 * (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_MACH_MACH_H
#define CPGE_HOST_MACH_MACH_H

typedef int kern_return_t;
typedef unsigned int mach_port_t;
typedef mach_port_t task_id_token_t;

#define KERN_SUCCESS 0

#endif /* CPGE_HOST_MACH_MACH_H */
