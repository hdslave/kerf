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

// Those thresholds as pixels. Four in a row from any of the first four are a pattern that repeats.
struct Lifts
{
    uint32_t row[4][8];
    constexpr Lifts() : row()
    {
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 8; ++x)
                row[y][x] = 0x010001u * bayer[y][x & 3] | uint32_t(bayer[y][x & 3] >> 1) << 8;
    }
};
constexpr Lifts lifts;

#if ! KERF_NEON_PANEL
// Adds light to each channel, up to full.
inline uint32_t raise(uint32_t c, uint32_t by)
{
    auto channel = [&](int shift) { return std::min((c >> shift & 255) + (by >> shift & 255), 255u) << shift; };
    return 0xff000000 | channel(16) | channel(8) | channel(0);
}
#endif

// Four pixels over and over.
void repeat(uint32_t* out, int n, const uint32_t* p)
{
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

void plainSpan(uint32_t* out, int n, uint32_t color)
{
    const uint32_t p[4] = {color, color, color, color};
    repeat(out, n, p);
}

// One row of a single colour.
void ditherSpan(uint32_t* out, int x, int y, int n, uint32_t color)
{
    uint32_t p[4];
    const uint32_t* lift = lifts.row[y & 3] + (x & 3);
#if KERF_NEON_PANEL
    vst1q_u32(p, vreinterpretq_u32_u8(vqaddq_u8(vreinterpretq_u8_u32(vdupq_n_u32(color | 0xff000000)),
                                                vreinterpretq_u8_u32(vld1q_u32(lift)))));
#else
    for (int i = 0; i < 4; ++i)
        p[i] = raise(color, lift[i]);
#endif
    repeat(out, n, p);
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

// A liquid surface lies under the page. Its height is known every eight pixels, and a contour runs wherever it crosses
// a whole number: thin on a slope, swelling where the surface lies flat. The contours are worked out for eight rows of
// eight pieces at a time, and a piece is a straight stretch of eight pixels.
struct Tile
{
    // 2^16 to a contour, so that the height wraps from one to the next. `half` a contour's width and the slope give
    // the coverage.
    alignas(8) int16_t height[8][8], across[8][8], half[8][8], slope[8][8];
    // The lowest bit of a byte for each piece with a contour in it. Most lie between two.
    uint64_t lit[8];
};

// `column` counts pieces. The rows `from` to `to` are of the eight from `line` * 8 on.
void survey(Tile& out, int column, int line, int from, int to)
{
    using namespace panel_art;
    const int room = liquidWidth - 1 - column, last = liquidHeight - 2;
    const int16_t *near = liquid + std::min(line, last) * liquidWidth + column, *far = near + liquidWidth;
#if KERF_NEON_PANEL
    if (room >= 8 && line <= last)
    {
        const auto n0 = vld1q_s16(near), n1 = vld1q_s16(near + 1), f0 = vld1q_s16(far), f1 = vld1q_s16(far + 1);
        const auto down = vsubq_s16(f0, n0), near8 = vsubq_s16(n1, n0), turn = vsubq_s16(vsubq_s16(f1, f0), near8);
        const auto fall = vmaxq_s16(vshlq_n_s16(vabsq_s16(down), 1), vdupq_n_s16(256)), start = vshlq_n_s16(n0, 4);
        const auto step = vreinterpretq_u16_s16(vshlq_n_s16(down, 1)); // the height wraps, so its sums have no sign
        auto h = vmlaq_n_u16(vaddq_u16(vreinterpretq_u16_s16(start), vdupq_n_u16(0x8000)), step, uint16_t(from));
        auto along = vmlaq_n_s16(vshlq_n_s16(near8, 3), turn, int16_t(from));
        for (int j = from; j < to; ++j, h = vaddq_u16(h, step), along = vaddq_s16(along, turn))
        {
            const auto height = vreinterpretq_s16_u16(h);
            const auto a = vshrq_n_s16(along, 2), size = vabsq_s16(a), s = vmaxq_s16(size, fall);
            const auto half = vsraq_n_s16(vdupq_n_s16(2048), s, 1);
            vst1q_s16(out.height[j], height);
            vst1q_s16(out.across[j], a);
            vst1q_s16(out.half[j], half);
            vst1q_s16(out.slope[j], s);
            // From the middle of a piece the surface runs this far to its ends.
            const auto reach = vsraq_n_s16(vmlaq_n_s16(vaddq_s16(half, vdupq_n_s16(1)), size, 3), size, 1);
            const auto middle = vsraq_n_s16(vmlaq_n_s16(height, a, 3), a, 1);
            vst1_u8(reinterpret_cast<uint8_t*>(out.lit + j), vshr_n_u8(vmovn_u16(vcltq_s16(vqabsq_s16(middle), reach)), 7));
        }
        return;
    }
#endif
    for (int j = from; j < to; ++j)
    {
        out.lit[j] = 0;
        for (int i = 0; i < 8; ++i)
        {
            // The art ends before a very big canvas does.
            const int ly = line > last ? 8 : j, c = std::min(i, room), next = std::min(i + 1, room);
            const int a = ((near[next] - near[c]) * (8 - ly) + (far[next] - far[c]) * ly) >> 2, size = std::abs(a);
            const int s = std::max(std::max(size, std::abs(far[c] - near[c]) * 2), 256), half = (s >> 1) + 2048;
            const int h = int16_t(uint16_t((near[c] * (8 - ly) + far[c] * ly) * 2 - 0x8000));
            out.height[j][i] = int16_t(h);
            out.across[j][i] = int16_t(a);
            out.half[j][i] = int16_t(half);
            out.slope[j][i] = int16_t(s);
            const int middle = std::abs(int(int16_t(uint16_t(h + 3 * a + (a >> 1)))));
            out.lit[j] |= uint64_t(middle < half + 1 + 3 * size + (size >> 1)) << 8 * i;
        }
    }
}

int firstLit(uint64_t lit)
{
    const auto near = uint32_t(lit); // the unit counts the zeros of 32 bits
    return (near ? __builtin_ctz(near) : 32 + __builtin_ctz(uint32_t(lit >> 32))) >> 3;
}

// Adds the light of a contour, `ink` at the most, to one piece.
void lighten(uint32_t* out, int height, int across, int half, int slope, int ink)
{
    const int scale = int(255 * 32768.f / float(slope)); // of 2^15, to 255 where the line is full
#if KERF_NEON_PANEL
    alignas(8) constexpr int16_t ramp[] = {0, 1, 2, 3, 4, 5, 6, 7};
    const auto h = vmlaq_n_s16(vdupq_n_s16(int16_t(height)), vld1q_s16(ramp), int16_t(across));
    const auto covered = vqmovun_s16(vqdmulhq_n_s16(vqsubq_s16(vdupq_n_s16(int16_t(half)), vqabsq_s16(h)), int16_t(scale)));
    const auto line = vshrn_n_u16(vmull_u8(covered, vdup_n_u8(uint8_t(ink))), 8);
    auto pixel = vld4_u8(reinterpret_cast<uint8_t*>(out));
    for (int i = 0; i < 3; ++i)
        pixel.val[i] = vqadd_u8(pixel.val[i], line);
    vst4_u8(reinterpret_cast<uint8_t*>(out), pixel);
#else
    for (int i = 0; i < 8; ++i)
    {
        const int h = int16_t(uint16_t(height + across * i));
        const int covered = (half - std::min(std::abs(h), 32767)) * scale >> 15;
        out[i] = raise(out[i], uint32_t(std::min(std::max(covered, 0), 255) * ink >> 8) * 0x010101);
    }
#endif
}

// The unit has no division of whole numbers. Below 2^24 a float gives the same, because the quotient is never as close
// under a whole number as the rounding reaches.
unsigned quotient(unsigned a, unsigned b) { return unsigned(float(a) / float(b)); }

uint32_t between(uint32_t a, uint32_t b, int at, int of) { return blend(a, b, of > 0 ? quotient(at * 256, of) : 0); }
} // namespace

void Canvas::fill(const Rect& r, uint32_t c, unsigned alpha)
{
    const Rect a = r.intersect(clip_);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        auto* out = at(a.x, y);
        if (alpha >= 256 && a.w == 1) // the lines of a grid
            *out = c;
        else if (alpha >= 256)
            plainSpan(out, a.w, c);
        else
            blendSpan(out, a.w, c, alpha);
    }
}

void Canvas::contour(const Rect& a, int ink)
{
    Tile tile;
    const int end = a.x + a.w, low = a.y + a.h;
    for (int line = a.y >> 3; line * 8 < low; ++line)
        for (int left = a.x & ~7; left < end; left += 64)
        {
            const int from = std::max(a.y - line * 8, 0), to = std::min(low - line * 8, 8), pieces = (end - left + 7) >> 3;
            const uint64_t inside = pieces < 8 ? (uint64_t(1) << 8 * pieces) - 1 : ~uint64_t(0);
            survey(tile, left >> 3, line, from, to);
            for (int j = from; j < to; ++j)
                for (uint64_t lit = tile.lit[j] & inside; lit; lit &= lit - 1)
                {
                    const int i = firstLit(lit), x = left + i * 8, first = std::max(a.x - x, 0), last = std::min(end - x, 8);
                    auto* out = at(x, line * 8 + j);
                    uint32_t part[8]; // a piece that the edge cuts
                    const bool cut = last - first < 8;
                    if (cut)
                        std::copy(out + first, out + last, part + first);
                    lighten(cut ? part : out, tile.height[j][i], tile.across[j][i], tile.half[j][i], tile.slope[j][i], ink);
                    if (cut)
                        std::copy(part + first, part + last, out + first);
                }
        }
}

void Canvas::cell(const Rect& r, int radius, uint32_t top, uint32_t bottom, int contours)
{
    const Rect a = r.intersect(clip_);
    const int right = r.x + r.w, end = a.x + a.w;
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        const uint32_t color = between(top, bottom, y - r.y, r.h - 1);
        auto* row = at(0, y);
        if (top == bottom && ! contours)
            plainSpan(row + a.x, a.w, top); // just the colour that the host's boxes have
        else
            ditherSpan(row + a.x, a.x, y, a.w, color);
    }
    if (contours)
        contour(a, contours);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        auto* row = at(0, y);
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
    for (int x : {r.x, right}) // the straight sides
        if (x >= a.x && x < end)
            for (int y = std::max(a.y, r.y + radius); y < std::min(a.y + a.h, low - radius + 1); ++y)
                *at(x, y) = (*at(x, y) & 0xff000000) | (color & 0xffffff);
    for (int y = a.y; y < a.y + a.h; ++y)
    {
        const int j = std::min(y - r.y, low - y);
        if (j >= radius)
        {
            y = low - radius; // on to the corners at the bottom
            continue;
        }
        auto* row = at(0, y);
        auto light = [&](int x, unsigned in) {
            if (x >= a.x && x < end)
                row[x] = blend(row[x], color, row[x] >> 24 == 255 ? in : 256);
        };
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
    // A slanted line crosses a row in a few columns. The two more leave room for the rounding.
    const float lean = level ? 0.f : vx / vy, half = level ? 0.f : outer * std::sqrt(length) / std::fabs(vy) + 2.f;
    const auto weight = [&](float d) { return d < reach ? (d <= core ? 256 : coverage(outer - std::sqrt(d))) * alpha >> 8 : 0; };
    // Between the ends of an upright line every row is alike, up to `slack`: what the rounding leaves of the distance
    // along the line is lost when it is added to the one across, or both together still lie in the core.
    constexpr int widest = 32;
    uint16_t same[widest];
    float slack = -1.f;
    if (vx == 0.f && ! level && a.w <= widest)
    {
        slack = core * .25f;
        for (int i = 0; i < a.w; ++i)
        {
            const float px = a.x + i + .5f - x0, d = px * px;
            same[i] = uint16_t(weight(d));
            if (d > core * .5f)
                slack = std::min(slack, d * 0x1p-25f);
        }
    }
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
        else if (vx == 0.f)
        {
            const float off = py - std::min(1.f, std::max(0.f, py * vy * inverse)) * vy;
            if (off * off < slack)
            {
                for (int i = 0; i < a.w; ++i)
                    if (same[i])
                        row[a.x + i] = blend(row[a.x + i], color, same[i]);
                continue;
            }
        }
        else
        {
            const auto column = [&](float v) { return int(std::min(float(a.x + a.w), std::max(float(a.x), v))); };
            from = column(x0 + py * lean - half);
            to = std::min(to, column(x0 + py * lean + half) + 1);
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
            if (const unsigned in = weight(d))
                row[x] = blend(row[x], color, in);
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
        if (from > to)
            continue;
        auto* p = at(x + i, from);
        const auto end = [&](int j) {
            const int in = std::min(high, (j + 1) * 256) - std::max(low, j * 256);
            *p = blend(*p, color, unsigned(in) * alpha >> 8);
        };
        end(from);
        if (from == to)
            continue;
        // The line covers the whole of every pixel between its ends.
        p += stride_;
        if (alpha == 256)
            for (int j = from + 1; j < to; ++j, p += stride_)
                *p = (*p & 0xff000000) | (color & 0xffffff);
        else
            for (int j = from + 1; j < to; ++j, p += stride_)
                *p = blend(*p, color, alpha);
        end(to);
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
    const int begin = a.x - x, end = std::min(n, begin + a.w);
    int highest = bottom;
    for (int i = begin; i < end; ++i)
    {
        start[i] = int16_t(above(y[i]));
        highest = std::min(highest, int(start[i]));
        tint[i] = left == right ? left : between(left, right, i, n);
    }
#if KERF_NEON_PANEL
    int16_t first[kMaxTrace / 8]; // the highest of eight columns
    for (int i = begin; i + 8 <= end; i += 8)
        first[(i - begin) >> 3] = *std::min_element(start + i, start + i + 8);
#endif
    for (int j = std::max(a.y, highest); j < a.y + a.h; ++j)
    {
        // Fades out towards the floor.
        const unsigned level = quotient(alpha * unsigned(bottom - j), unsigned(bottom - top));
        auto* row = at(x, j);
        int i = begin;
#if KERF_NEON_PANEL
        // blend() for eight pixels.
        const auto weight = vdup_n_u8(uint8_t(std::min(level, 255u)));
        const auto here = vdupq_n_s16(int16_t(j));
        for (; i + 8 <= end; i += 8)
        {
            if (j < first[(i - begin) >> 3])
                continue;
            const auto in = vand_u8(weight, vmovn_u16(vcgeq_s16(here, vld1q_s16(start + i)))), rest = vmvn_u8(in);
            const auto fg = vld4_u8(reinterpret_cast<const uint8_t*>(tint + i));
            auto bg = vld4_u8(reinterpret_cast<const uint8_t*>(row + i));
            for (int c = 0; c < 3; ++c)
                bg.val[c] = vshrn_n_u16(vaddw_u8(vmlal_u8(vmull_u8(bg.val[c], rest), fg.val[c], in), bg.val[c]), 8);
            vst4_u8(reinterpret_cast<uint8_t*>(row + i), bg);
        }
#endif
        for (; i < end; ++i)
            if (j >= start[i])
                row[i] = blend(row[i], tint[i], level);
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
