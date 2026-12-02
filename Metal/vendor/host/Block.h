/* CPGE host shim — NOT an Apple header.
 *
 * The real Block.h ships with the Blocks runtime: inside Xcode on
 * Apple platforms, and as part of compiler-rt / libblocksruntime on
 * Linux. It is only included when the compiler defines __BLOCKS__
 * (Clang -fblocks); CFBase.h includes it at its line 86 for the
 * block-based CF APIs. The declarations below are the real Block
 * runtime's public API (libblocksruntime Block.h): _Block_copy /
 * _Block_release plus the Block_copy / Block_release macros.
 * metal-cpp uses no block-copying symbol directly — the header exists
 * so the #include resolves on a host. On a Mac, or under osxcross
 * with a packaged SDK, the real runtime header is used instead and
 * this file must NOT be on the include path
 * (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_BLOCK_H
#define CPGE_HOST_BLOCK_H

#ifdef __cplusplus
extern "C" {
#endif

void *_Block_copy(const void *aBlock);
void _Block_release(const void *aBlock);

#ifdef __cplusplus
}
#endif

#define Block_copy(...) ((__typeof__(__VA_ARGS__))_Block_copy((const void *)(__VA_ARGS__)))
#define Block_release(...) _Block_release((const void *)(__VA_ARGS__))

#endif /* CPGE_HOST_BLOCK_H */
