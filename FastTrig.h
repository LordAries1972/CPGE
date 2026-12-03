#pragma once

//-------------------------------------------------------------------------------------------------
// FastTrig.h - the INLINE sine / cosine of the MathPrecalculation system.
//
// One shared 4096-entry sine table (16 KB, fits the L1 cache) with linear interpolation: the error
// is below 5e-7, and a call is a multiply, a truncation, two loads and a blend - no function call,
// no singleton lookup, no atomics.  The table is built once at start-up; no trigonometry is computed
// for float angles during play.
//
// Sin() / Cos() mirror the standard overload set so they can replace std::sin / std::cos anywhere
// without changing an expression's type:
//     float          -> table, returns float
//     double / int   -> standard library, returns double (precision-sensitive code keeps it)
// SinF() / CosF() are the float-only forms (replacements for sinf / cosf and FAST_SIN / FAST_COS).
//-------------------------------------------------------------------------------------------------

#include <cmath>
#include <cstdint>
#include <type_traits>

namespace FastTrig
{
    constexpr int   kSize  = 4096;                              // entries per full turn (a power of two)
    constexpr int   kMask  = kSize - 1;
    constexpr float kScale = static_cast<float>(kSize) / 6.283185307179586f;    // radians -> table units

    struct Table
    {
        float v[kSize + 1];                                     // one extra entry: interpolation never wraps
        Table()
        {
            for (int i = 0; i <= kSize; ++i) v[i] = static_cast<float>(std::sin(static_cast<double>(i) * (6.283185307179586 / kSize)));
        }
    };
    inline const Table kTable;

    // `quarter` shifts the lookup by whole table entries (kSize / 4 turns a sine into a cosine).
    inline float Lookup(float radians, int quarter)
    {
        const float x = radians * kScale;
        long long i = static_cast<long long>(x);                // truncates toward zero ...
        if (x < static_cast<float>(i)) --i;                     // ... so step down for negative angles (floor)
        const float f = x - static_cast<float>(i);
        const int k = static_cast<int>((i + quarter) & kMask);
        return kTable.v[k] + (kTable.v[k + 1] - kTable.v[k]) * f;
    }

    inline float SinF(float radians) { return Lookup(radians, 0); }
    inline float CosF(float radians) { return Lookup(radians, kSize / 4); }

    inline float  Sin(float radians)  { return SinF(radians); }
    inline float  Cos(float radians)  { return CosF(radians); }
    inline double Sin(double radians) { return std::sin(radians); }
    inline double Cos(double radians) { return std::cos(radians); }
    template <class T, std::enable_if_t<std::is_integral_v<T>, int> = 0> inline double Sin(T radians) { return std::sin(static_cast<double>(radians)); }
    template <class T, std::enable_if_t<std::is_integral_v<T>, int> = 0> inline double Cos(T radians) { return std::cos(static_cast<double>(radians)); }
}
