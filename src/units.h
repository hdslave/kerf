// SPDX-License-Identifier: MIT
//
// How the template's parameters turn the value the host stores into what you hear and read. A parameter that is not a
// level or a choice stores 0..1 and maps it through a curve, so each encoder step changes it evenly by ear: the host
// steps the stored value in a straight line (SPEC 6, Parameters and the encoders).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace kerf::units
{

// Cutoff: 0..1 -> 20 Hz .. 20 kHz, ten octaves evenly.
inline double hz(double v)
{
    return 20.0 * std::pow(1000.0, v);
}
inline double hzToValue(double f)
{
    return std::log(f / 20.0) / std::log(1000.0);
}
// Envelope times: 0..1 -> 1 ms .. 5 s, fine steps for short times.
inline double seconds(double v)
{
    return 0.001 + 4.999 * v * v * v;
}
inline double secondsToValue(double s)
{
    return std::cbrt((s - 0.001) / 4.999);
}
// Cutoff and gain ultimately store binary32. On ARM the general pow call costs
// thousands of instructions per change. Reduce to |r| <= ln(2)/2 and compute
// exp(r) in binary64. The [5/5] Padé form shares the even and odd terms.
// Near any float boundary or halfway point use the original library conversion.
// Only normal positive results in the two parameter ranges reach this path.
inline bool controlExp(double x, double scale, float& result)
{
    if (!(x >= -6.0 && x <= 7.0))
        return false;
    const int n = static_cast<int>(x * 1.4426950408889634 + (x < 0 ? -0.5 : 0.5));
    const double r = x - n * 0.6931471805599453;
    const double r2 = r * r;
    const double even = 1.0 + r2 * (1.0 / 9.0 + r2 * (1.0 / 1008.0));
    const double odd = r * (0.5 + r2 * (1.0 / 72.0 + r2 * (1.0 / 30240.0)));
    const double p = (even + odd) / (even - odd);
    const double y = (scale / 1024.0) * static_cast<double>(1u << (n + 10)) * p;
    uint64_t bits;
    std::memcpy(&bits, &y, sizeof bits);
    // A float discards 29 fraction bits. Reserve 4096 double ULPs on either
    // side of each half-ULP boundary, far more than range reduction and rounding.
    if (((static_cast<uint32_t>(bits) + 4096u) & 0x0fffffffu) <= 8192u)
        return false;
    result = static_cast<float>(y);
    return true;
}

inline float cutoffHz(float v)
{
    if (v == 0.f || v == 1.f)
        return v == 0.f ? 20.f : 20000.f;
    float result;
    return controlExp(v * 6.907755278982137, 20., result) ? result : static_cast<float>(hz(v));
}
inline float gain(double db)
{
    if (db == 0)
        return 1.f;
    float result;
    return controlExp(db * 0.11512925464970229, 1., result) ? result
                                                          : static_cast<float>(std::pow(10.0, db / 20.0));
}

inline void hzText(double v, char* out, uint32_t size)
{
    const double f = hz(v);
    if (f >= 1000)
        std::snprintf(out, size, "%.2f kHz", f / 1000);
    else
        std::snprintf(out, size, "%.0f Hz", f);
}
inline void timeText(double v, char* out, uint32_t size)
{
    const double s = seconds(v);
    if (s < 1)
        std::snprintf(out, size, "%.0f ms", s * 1000);
    else
        std::snprintf(out, size, "%.2f s", s);
}
inline void percentText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.0f %%", v * 100);
}
inline void dbText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%.1f dB", v);
}

// Text typed by the user: a number, then an optional unit.
inline const char* skipSpaces(const char* s)
{
    while (*s == ' ')
        ++s;
    return s;
}
inline bool number(const char* text, double& value, const char*& rest)
{
    char* end = nullptr;
    value = std::strtod(text, &end);
    rest = skipSpaces(end);
    return end != text && std::isfinite(value);
}
inline bool hzFromText(const char* text, double* out)
{
    double f;
    const char* unit;
    if (! number(text, f, unit))
        return false;
    if (*unit == 'k' || *unit == 'K')
        f *= 1000;
    *out = hzToValue(f < 20 ? 20 : f);
    return true;
}
inline bool timeFromText(const char* text, double* out)
{
    double t;
    const char* unit;
    if (! number(text, t, unit))
        return false;
    const bool inSeconds = (unit[0] == 's' || unit[0] == 'S');
    const double s = inSeconds ? t : t / 1000; // a bare number is milliseconds
    *out = secondsToValue(s < 0.001 ? 0.001 : s);
    return true;
}
inline bool percentFromText(const char* text, double* out)
{
    double p;
    const char* unit;
    if (! number(text, p, unit))
        return false;
    *out = p / 100;
    return true;
}

} // namespace kerf::units
