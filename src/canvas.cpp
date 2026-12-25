// SPDX-License-Identifier: MIT
#include "canvas.h"
#include "panel_art.h"
#include "panel_font.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#if defined(__ARM_NEON) && ! defined(KERF_SCALAR_PANEL)
#define KERF_NEON_PANEL 1
#include <arm_neon.h>
#endif

namespace kerf
{

Rect Rect::intersect(const Rect& o) const
{
    const int x0 = std::max(x, o.x), y0 = std::max(y, o.y);
    const int x1 = std::min(x + w, o.x + o.w), y1 = std::min(y + h, o.y + o.h);
    return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
}

Rect Rect::unite(const Rect& o) const
{
    if (empty())
        return o;
    if (o.empty())
        return *this;
    const int x0 = std::min(x, o.x), y0 = std::min(y, o.y);
    const int x1 = std::max(x + w, o.x + o.w), y1 = std::max(y + h, o.y + o.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

Canvas::Canvas(uint32_t* pixels, int width, int height, int stride)
    : px_(pixels), w_(width), h_(height), stride_(stride), clip_{0, 0, width, height}
{
}

namespace
{
// Blend two channels at once using 8-bit fixed-point coverage. The pixel stays as solid as it was: only a cell decides
// where the host's page shows.
inline uint32_t blend(uint32_t bg, uint32_t fg, unsigned a)
{
    auto mix = [&](unsigned mask) { return (((bg & mask) * (256 - a) + (fg & mask) * a) >> 8) & mask; };
    return (bg & 0xff000000) | mix(0xff00ff) | mix(0x00ff00);
}

// Bayer thresholds, 0 to 7, for the three bits of red and blue that 5:6:5 drops. Green drops two.
constexpr uint8_t bayer[4][4] = {{0, 4, 1, 5}, {6, 2, 7, 3}, {1, 5, 0, 4}, {7, 3, 6, 2}};

inline uint32_t dither(uint32_t c, unsigned d)
{
    auto lift = [&](int shift, unsigned by) { return std::min((c >> shift & 255) + by, 255u) << shift; };
    return 0xff000000 | lift(16, d) | lift(8, d >> 1) | lift(0, d);
}

// One row of a single colour. The pattern repeats every four pixels.
void ditherSpan(uint32_t* out, int x, int y, int n, uint32_t color)
{
    if (n <= 0)
        return;
    uint32_t p[4];
    for (int i = 0; i < 4; ++i)
        p[i] = dither(color, bayer[y & 3][(x + i) & 3]);
#if KERF_NEON_PANEL
    const auto block = vld1q_u32(p);
    for (; n >= 16; n -= 16, out += 16)
    {
        vst1q_u32(out, block);
        vst1q_u32(out + 4, block);
        vst1q_u32(out + 8, block);
        vst1q_u32(out + 12, block);
    }
    for (; n >= 4; n -= 4, out += 4)
        vst1q_u32(out, block);
#else
    for (; n >= 4; n -= 4, out += 4)
        std::copy_n(p, 4, out);
#endif
    for (int i = 0; i < n; ++i)
        out[i] = p[i];
}

unsigned coverage(float v)
{
    return v <= 0.f ? 0 : v >= 1.f ? 256 : unsigned(v * 256.f);
}

// The unit's C library makes a call of these.
int below(float v)
{
    const int i = int(v);
    return i - (float(i) > v);
}
int above(float v) { return -below(-v); }

#if KERF_NEON_PANEL
// blend() for four pixels. The weights a and 255 - a are bytes.
inline uint32x4_t blendFour(uint32x4_t bg, uint8x16_t fg, uint8x16_t a)
{
    const auto b = vreinterpretq_u8_u32(bg);
    const auto rest = vmvnq_u8(a);
    auto low = vmlal_u8(vmull_u8(vget_low_u8(b), vget_low_u8(rest)), vget_low_u8(fg), vget_low_u8(a));
    auto high = vmlal_u8(vmull_u8(vget_high_u8(b), vget_high_u8(rest)), vget_high_u8(fg), vget_high_u8(a));
    const auto mixed = vcombine_u8(vshrn_n_u16(vaddw_u8(low, vget_low_u8(b)), 8),
                                   vshrn_n_u16(vaddw_u8(high, vget_high_u8(b)), 8));
    return vbslq_u32(vdupq_n_u32(0xff000000), bg, vreinterpretq_u32_u8(mixed));
}
#endif

void blendSpan(uint32_t* out, int n, uint32_t color, unsigned a)
{
#if KERF_NEON_PANEL
    if (a < 256)
    {
        const auto fg = vreinterpretq_u8_u32(vdupq_n_u32(color));
        const auto weight = vdupq_n_u8(uint8_t(a));
        for (; n >= 4; n -= 4, out += 4)
            vst1q_u32(out, blendFour(vld1q_u32(out), fg, weight));
    }
#endif
    for (int i = 0; i < n; ++i)
        out[i] = blend(out[i], color, a);
}

// One row of a rounded corner, j pixels in from the edge. Columns before `from` are outside, those from `to` on are
// inside, and those between lie on the arc.
struct Arc
{
    int from = 0, to = 0;
    float dy = 0.f, radius = 0.f;
    Arc(int j, int r) : radius(float(r))
    {
        if (j >= r)
            return;
        dy = r - j - .5f;
        const float hole = (radius - .5f) * (radius - .5f) - dy * dy;
        from = std::max(0, below(radius - std::sqrt((radius + .5f) * (radius + .5f) - dy * dy) - .5f));
        to = hole > 0.f ? std::min(r, above(radius - std::sqrt(hole) - .5f)) : r;
    }
    unsigned at(int i) const
    {
        const float dx = radius - i - .5f;
        return coverage(radius + .5f - std::sqrt(dx * dx + dy * dy));
    }
};

// The ground of a cell is worked out eight pixels at a time, through one stretch of a row after another.
constexpr int stretch = 256;

// What one row of a stretch interpolates between: the height of a liquid surface, every eight pixels. A contour runs
// wherever the surface crosses a whole number: thin on a slope, swelling where the surface lies flat.
struct Slice
{
    static constexpr int cells = stretch / 8;
    // 2^16 to a contour, so that the height wraps from one to the next. `half` a contour's width and one part in
    // `scale` of its slope give the coverage.
    alignas(8) int16_t height[cells], across[cells], half[cells], scale[cells];
};

// x and n are multiples of eight.
void gather(Slice& out, int x, int n, int y)
{
    using namespace panel_art;
    const int line = std::min(y >> 3, liquidHeight - 2), ly = std::min(y - line * 8, 8);
    const int cells = n >> 3, from = x >> 3, room = liquidWidth - 1 - from;
    const int16_t *near = liquid + line * liquidWidth + from, *far = near + liquidWidth;
    int16_t slope[Slice::cells];
    int i = 0;
#if KERF_NEON_PANEL
    for (; i + 8 <= std::min(cells, room); i += 8)
    {
        const auto n0 = vld1q_s16(near + i), n1 = vld1q_s16(near + i + 1), f0 = vld1q_s16(far + i), f1 = vld1q_s16(far + i + 1);
        const auto h = vmlaq_n_u16(vmulq_n_u16(vreinterpretq_u16_s16(n0), uint16_t(8 - ly)), vreinterpretq_u16_s16(f0),
                                   uint16_t(ly)); // the height wraps, which only unsigned numbers may
        const auto a = vshrq_n_s16(vmlaq_n_s16(vmulq_n_s16(vsubq_s16(n1, n0), int16_t(8 - ly)), vsubq_s16(f1, f0), int16_t(ly)), 2);
        const auto s = vmaxq_s16(vmaxq_s16(vabsq_s16(a), vshlq_n_s16(vabdq_s16(f0, n0), 1)), vdupq_n_s16(256));
        vst1q_s16(out.height + i, vreinterpretq_s16_u16(vsubq_u16(vshlq_n_u16(h, 1), vdupq_n_u16(0x8000))));
        vst1q_s16(out.across + i, a);
        vst1q_s16(out.half + i, vaddq_s16(vshrq_n_s16(s, 1), vdupq_n_s16(2048)));
        vst1q_s16(slope + i, s);
    }
#endif
    for (; i < cells; ++i)
    {
        const int c = std::min(i, room), next = std::min(i + 1, room); // the art ends before a very wide canvas does
        out.height[i] = int16_t(uint16_t((near[c] * (8 - ly) + far[c] * ly) * 2 - 0x8000));
        out.across[i] = int16_t(((near[next] - near[c]) * (8 - ly) + (far[next] - far[c]) * ly) >> 2);
        slope[i] = int16_t(std::max(std::max(std::abs(int(out.across[i])), std::abs(far[c] - near[c]) * 2), 256));
        out.half[i] = int16_t((slope[i] >> 1) + 2048);
    }
    for (i = 0; i < cells; ++i)
        out.scale[i] = int16_t(255 * 32768.f / float(slope[i]));
}

// One colour with the contours in light over it.
void shade(uint32_t* out, const Slice& in, int n, int y, uint32_t tint, int contours)
{
    const uint8_t* threshold = bayer[y & 3];
#if KERF_NEON_PANEL
    alignas(8) constexpr uint16_t ramps[] = {0, 1, 2, 3, 4, 5, 6, 7};
    const auto steps = vld1q_u16(ramps);
    uint8_t d[8];
    for (int i = 0; i < 8; ++i)
        d[i] = threshold[i & 3];
    const auto coarse = vld1_u8(d), fine = vshr_n_u8(coarse, 1), ink = vdup_n_u8(uint8_t(contours));
    const auto red = vqadd_u8(vdup_n_u8(uint8_t(tint >> 16)), coarse), green = vqadd_u8(vdup_n_u8(uint8_t(tint >> 8)), fine),
               blue = vqadd_u8(vdup_n_u8(uint8_t(tint)), coarse);
    uint8x8x4_t pixel;
    pixel.val[3] = vdup_n_u8(255);
    for (int cell = 0; cell < n >> 3; ++cell)
    {
        const auto h = vreinterpretq_s16_u16(vmlaq_u16(vreinterpretq_u16_s16(vld1q_dup_s16(in.height + cell)), steps,
                                                       vreinterpretq_u16_s16(vld1q_dup_s16(in.across + cell))));
        const auto covered = vqmovun_s16(vqdmulhq_s16(vqsubq_s16(vld1q_dup_s16(in.half + cell), vqabsq_s16(h)),
                                                      vld1q_dup_s16(in.scale + cell)));
        const auto line = vshrn_n_u16(vmull_u8(covered, ink), 8);
        pixel.val[2] = vqadd_u8(red, line);
        pixel.val[1] = vqadd_u8(green, line);
        pixel.val[0] = vqadd_u8(blue, line);
        vst4_u8(reinterpret_cast<uint8_t*>(out + cell * 8), pixel);
    }
#else
    for (int i = 0; i < n; ++i)
    {
        const int cell = i >> 3, h = int16_t(uint16_t(in.height[cell] + in.across[cell] * (i & 7)));
        const int covered = (in.half[cell] - std::min(std::abs(h), 32767)) * in.scale[cell] >> 15;
        const uint32_t line = std::min(std::max(covered, 0), 255) * contours >> 8, lit = dither(tint, threshold[i & 3]);
        auto lift = [&](int shift) { return std::min((lit >> shift & 255) + line, 255u) << shift; };
        out[i] = 0xff000000 | lift(16) | lift(8) | lift(0);
    }
#endif
}

uint32_t between(uint32_t a, uint32_t b, int at, int of)
{
    return blend(a, b, of > 0 ? unsigned(at) * 256 / unsigned(of) : 0);
}
} // namespace

void Canvas::fill(const Rect& r, uint32_t c, unsigned alpha)
{
    const Rect a = r.intersect(clip_);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        auto* out = at(a.x, y);
        if (alpha >= 256)
            std::fill_n(out, a.w, c);
        else
            blendSpan(out, a.w, c, alpha);
    }
}

void Canvas::cell(const Rect& r, int radius, uint32_t top, uint32_t bottom, int contours)
{
    const Rect a = r.intersect(clip_);
    const int right = r.x + r.w, end = a.x + a.w;
    Slice slice;
    uint32_t ground[stretch];
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        const uint32_t color = between(top, bottom, y - r.y, r.h - 1);
        auto* row = at(0, y);
        if (contours)
            for (int left = a.x & ~7; left < end; left += stretch)
            {
                const int from = std::max(a.x, left), to = std::min(end, left + stretch), n = (to - left + 7) & ~7;
                gather(slice, left, n, y);
                shade(ground, slice, n, y, color, contours);
                std::memcpy(row + from, ground + (from - left), (to - from) * sizeof *ground);
            }
        else if (top == bottom)
            std::fill_n(row + a.x, a.w, top); // just the colour that the host's boxes have
        else
            ditherSpan(row + a.x, a.x, y, a.w, color);
        // The page shows around the corners.
        const Arc arc(std::min(y - r.y, r.y + r.h - 1 - y), radius);
        for (int i = 0; i < arc.to; ++i)
        {
            const uint32_t solid = i < arc.from ? 0 : std::min(arc.at(i), 255u);
            for (int x : {r.x + i, right - 1 - i})
                if (x >= a.x && x < end)
                    row[x] = solid ? (row[x] & 0xffffff) | solid << 24 : 0;
        }
    }
}

void Canvas::round(const Rect& r, int radius, uint32_t top, uint32_t bottom, unsigned alpha)
{
    radius = std::min(radius, std::min(r.w, r.h) / 2);
    const Rect a = r.intersect(clip_);
    const int right = r.x + r.w, end = a.x + a.w;
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        const uint32_t color = top == bottom ? top : between(top, bottom, y - r.y, r.h - 1);
        const Arc arc(std::min(y - r.y, r.y + r.h - 1 - y), radius);
        auto* row = at(0, y);
        for (int i = arc.from; i < arc.to; ++i)
        {
            const unsigned in = arc.at(i) * alpha >> 8;
            for (int x : {r.x + i, right - 1 - i})
                if (x >= a.x && x < end)
                    row[x] = blend(row[x], color, in);
        }
        const int from = std::max(a.x, r.x + arc.to), to = std::min(end, right - arc.to);
        if (alpha >= 256)
            ditherSpan(row + from, from, y, to - from, color);
        else
            blendSpan(row + from, to - from, color, alpha);
    }
}

void Canvas::rim(const Rect& r, int radius, uint32_t color)
{
    radius = std::min(radius, std::min(r.w, r.h) / 2);
    const Rect a = r.intersect(clip_);
    const int right = r.x + r.w - 1, low = r.y + r.h - 1, end = a.x + a.w;
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        auto* row = at(0, y);
        auto light = [&](int x, unsigned in) {
            if (x >= a.x && x < end)
                row[x] = blend(row[x], color, row[x] >> 24 == 255 ? in : 256);
        };
        const int j = std::min(y - r.y, low - y);
        if (j >= radius)
        {
            light(r.x, 256);
            light(right, 256);
            continue;
        }
        // The arc crosses this row in the corners. A pixel that a cell covers in part takes the whole colour.
        const float dy = radius - j - .5f;
        for (int i = 0; i < radius; ++i)
        {
            const float dx = radius - i - .5f, d = std::sqrt(dx * dx + dy * dy);
            if (const unsigned in = coverage(std::min(1.5f + d - radius, .5f + radius - d)))
            {
                light(r.x + i, in);
                light(right - i, in);
            }
        }
        if (j == 0)
        {
            const int from = std::max(a.x, r.x + radius), to = std::min(end, right + 1 - radius);
            blendSpan(row + from, to - from, color, 256);
        }
    }
}

void Canvas::stroke(float x0, float y0, float x1, float y1, float radius, uint32_t color, unsigned alpha)
{
    const float outer = radius + .5f, reach = outer * outer, inner = std::max(0.f, radius - .5f), core = inner * inner;
    const int left = below(std::min(x0, x1) - outer), top = below(std::min(y0, y1) - outer);
    const Rect a = Rect{left, top, above(std::max(x0, x1) + outer) - left + 1,
                        above(std::max(y0, y1) + outer) - top + 1}.intersect(clip_);
    const float vx = x1 - x0, vy = y1 - y0, length = vx * vx + vy * vy, inverse = length > 0.f ? 1.f / length : 0.f;
    const bool level = vy == 0.f; // a dot or a horizontal line: every row is the same distance away between its ends
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        auto* row = at(0, y);
        const float py = y + .5f - y0;
        int from = a.x, to = a.x + a.w, flat = to, resume = to;
        if (level)
        {
            const float rest = reach - py * py;
            if (rest <= 0.f)
                continue;
            const float wide = std::sqrt(rest), start = std::min(x0, x1), stop = std::max(x0, x1);
            from = std::max(from, below(start - wide - .5f));
            to = std::min(to, above(stop + wide + .5f));
            // Where the whole of a pixel is inside, or where the line runs straight.
            const float full = std::max(0.f, core - py * py), solid = full > 0.f ? std::sqrt(full) : 0.f;
            flat = std::max(from, above(start - solid - .5f));
            resume = std::min(to, below(stop + solid - .5f) + 1);
        }
        for (int x = from; x < to; ++x)
        {
            if (x == flat && resume > flat)
            {
                blendSpan(row + flat, resume - flat, color, coverage(outer - std::fabs(py)) * alpha >> 8);
                x = resume - 1;
                continue;
            }
            const float px = x + .5f - x0;
            const float t = std::min(1.f, std::max(0.f, (px * vx + py * vy) * inverse));
            const float dx = px - t * vx, dy = py - t * vy, d = dx * dx + dy * dy;
            if (d < reach)
                row[x] = blend(row[x], color, (d <= core ? 256 : coverage(outer - std::sqrt(d))) * alpha >> 8);
        }
    }
}

void Canvas::curve(int x, const float* y, int n, float half, uint32_t color, unsigned alpha, int16_t* horizon)
{
    // Heights in 1/256 pixel.
    const int first = clip_.y, last = clip_.y + clip_.h - 1, left = clip_.x, right = clip_.x + clip_.w;
    const int thick = int(half * 256.f);
    const bool fine = half < .7f;
    int here = n > 0 ? int(y[0] * 256.f) : 0, before = 0;
    for (int i = 0; i < n; ++i)
    {
        // A column covers the way to its neighbours: half of it on a gentle slope, all of it on an edge.
        const int next = i + 1 < n ? int(y[i + 1] * 256.f) : here, step = next - here, size = std::abs(step);
        const int after = fine || size <= 256 ? step / 2 : size >= 1024 ? step : step * (128 + ((size - 256) * 43 >> 8)) >> 8;
        const int low = here - thick + std::min(std::min(after, -before), 0);
        const int high = here + thick + std::max(std::max(after, -before), 0);
        here = next;
        before = after;
        const int ceiling = low >> 8;
        int bottom = (high - 1) >> 8;
        if (horizon)
        {
            const int limit = horizon[i];
            if (ceiling < limit)
                horizon[i] = int16_t(ceiling);
            bottom = std::min(bottom, limit - 1);
        }
        if (x + i < left || x + i >= right)
            continue;
        const int from = std::max(ceiling, first), to = std::min(bottom, last);
        auto* p = at(x + i, from);
        for (int j = from; j <= to; ++j, p += stride_)
        {
            const int in = std::min(high, (j + 1) * 256) - std::max(low, j * 256);
            *p = blend(*p, color, unsigned(in) * alpha >> 8);
        }
    }
}

void Canvas::under(int x, const float* y, int n, int top, int bottom, uint32_t left, uint32_t right, unsigned alpha)
{
    const Rect a = Rect{x, top, n, bottom - top}.intersect(clip_);
    if (a.empty())
        return;
    int16_t start[kMaxTrace];
    uint32_t tint[kMaxTrace];
    n = std::min(n, kMaxTrace);
    int highest = bottom;
    for (int i = 0; i < n; ++i)
    {
        start[i] = int16_t(above(y[i]));
        highest = std::min(highest, int(start[i]));
        tint[i] = left == right ? left : blend(left, right, unsigned(i) * 256 / unsigned(n));
    }
    for (int j = std::max(a.y, highest); j < a.y + a.h; ++j)
    {
        // Fades out towards the floor.
        const unsigned level = alpha * unsigned(bottom - j) / unsigned(bottom - top);
        auto* row = at(0, j);
        const int end = std::min(n, a.x - x + a.w);
        int i = a.x - x;
#if KERF_NEON_PANEL
        const auto weight = vdupq_n_u8(uint8_t(std::min(level, 255u)));
        const auto here = vdup_n_s16(int16_t(j));
        for (; i + 4 <= end; i += 4)
        {
            const auto lit = vreinterpretq_u8_s32(vmovl_s16(vreinterpret_s16_u16(vcge_s16(here, vld1_s16(start + i)))));
            vst1q_u32(row + x + i, blendFour(vld1q_u32(row + x + i), vld1q_u8(reinterpret_cast<uint8_t*>(tint + i)),
                                             vandq_u8(weight, lit)));
        }
#endif
        for (; i < end; ++i)
            if (j >= start[i])
                row[x + i] = blend(row[x + i], tint[i], level);
    }
}

namespace
{
inline uint32_t expand(unsigned p)
{
    const unsigned rgb = ((p & 0xf800) << 8) | ((p & 0x7e0) << 5) | ((p & 31) << 3);
    return 0xff000000 | rgb | ((rgb >> 5) & 0x070007) | ((rgb >> 6) & 0x300);
}

} // namespace

void Canvas::image(int x, int y, const uint16_t* rgb, const uint8_t* cover, int width, int height)
{
    const Rect a = Rect{x, y, width, height}.intersect(clip_);
    for (int j = a.y; j < a.y + a.h; ++j)
    {
        auto* row = at(0, j);
        for (int i = a.x; i < a.x + a.w; ++i)
        {
            const int n = (j - y) * width + i - x;
            if (const unsigned in = cover[n / 2] >> ((n & 1) * 4) & 15)
                row[i] = in == 15 ? expand(rgb[n]) : blend(row[i], expand(rgb[n]), in * 17 + (in >> 3));
        }
    }
}

Canvas::Ink Canvas::ink(const char* s, Face face)
{
    Ink ink{0, 0};
    bool any = false;
    for (int x = 0; *s; ++s)
        if (const unsigned ch = static_cast<unsigned char>(*s); ch <= 'z')
        {
            const auto& g = panel_font::glyphs[face][ch];
            if (g.w)
            {
                ink = {any ? ink.from : x + g.x, x + g.x + g.w};
                any = true;
            }
            x += g.advance;
        }
    return ink;
}

int Canvas::text(int x, int y, const char* s, Face face, uint32_t c)
{
    for (; *s; ++s)
    {
        const unsigned ch = static_cast<unsigned char>(*s);
        if (ch > 'z')
            continue;
        const auto& g = panel_font::glyphs[face][ch];
        const int top = y + panel_font::capHeight[face] - g.y;
        const Rect box{x + g.x, top, g.w, g.h};
        const Rect visible = box.intersect(clip_);
        for (int row = visible.y; row < visible.y + visible.h; ++row)
        {
            auto* out = at(visible.x, row);
            unsigned i = (row - top) * g.w + visible.x - box.x;
            for (int col = 0; col < visible.w; ++col, ++i)
            {
                const unsigned pair = panel_font::pixels[g.offset + i / 2];
                const unsigned a = (pair >> ((i & 1) * 4)) & 15;
                if (a)
                    out[col] = a == 15 ? c : blend(out[col], c, a * 17 + (a >> 3));
            }
        }
        x += g.advance;
    }
    return x;
}

} // namespace kerf
