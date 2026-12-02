/* CPGE host shim — NOT an Apple header.
 *
 * The real simd/simd.h ships inside Xcode (macOS SDK). metal-cpp uses
 * exactly one type from it: simd::float4x4
 * (MTL4FXTemporalDenoisedScaler.hpp — world/view/clip matrices, passed
 * by value through NS::Object::sendMessage only, never dereferenced).
 * The definitions below match the real framework's public shape:
 * simd_float4 is a 4-float vector (Clang ext_vector_type, plain
 * struct on other compilers) and simd_float4x4 is four float4
 * columns (64 bytes). On a Mac, or under osxcross with a packaged
 * SDK, the real SDK header is used instead and this file must NOT be
 * on the include path (see Metal/vendor/README-CPGE.md).
 */
#ifndef CPGE_HOST_SIMD_SIMD_H
#define CPGE_HOST_SIMD_SIMD_H

#ifdef __clang__
typedef float simd_float4 __attribute__((ext_vector_type(4)));
#else
typedef struct { float x, y, z, w; } simd_float4;
#endif

typedef struct { simd_float4 columns[4]; } simd_float4x4;

#ifdef __cplusplus
namespace simd
{
using float4 = ::simd_float4;
using float4x4 = ::simd_float4x4;
} // namespace simd
#endif /* __cplusplus */

#endif /* CPGE_HOST_SIMD_SIMD_H */
