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
inline float gain(double db)
{
    return static_cast<float>(std::pow(10.0, db / 20.0));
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
