// SPDX-License-Identifier: MIT
#include "canvas.h"
#include "panel_art.h"
#include "panel_font.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <type_traits>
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

// Adds light to each channel, up to full.
inline uint32_t raise(uint32_t c, uint32_t by)
{
    auto channel = [&](int shift) { return std::min((c >> shift & 255) + (by >> shift & 255), 255u) << shift; };
    return 0xff000000 | channel(16) | channel(8) | channel(0);
}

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

// The light of a contour on eight pixels, four bits each.
inline void lighten(uint32_t* out, uint32_t light)
{
#if KERF_NEON_PANEL
    const auto both = vreinterpret_u8_u32(vdup_n_u32(light));
    const auto by = vzip_u8(vand_u8(both, vdup_n_u8(15)), vshr_n_u8(both, 4)).val[0];
    auto pixel = vld4_u8(reinterpret_cast<const uint8_t*>(out));
    for (int i = 0; i < 3; ++i)
        pixel.val[i] = vqadd_u8(pixel.val[i], by);
    vst4_u8(reinterpret_cast<uint8_t*>(out), pixel);
#else
    for (int i = 0; i < 8; ++i)
        out[i] = raise(out[i], (light >> 4 * i & 15) * 0x010101);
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

// A liquid surface lies under the page, and its contours show in the cells. Every redraw starts with them, so their
// light is ready-made. A canvas that is larger than the art repeats it. The rows are of one line of tiles.
void Canvas::contour(const Rect& a)
{
    using namespace panel_art;
    const int line = (a.y >> 3) % tilesDown * tilesAcross, first = a.y & 7, last = first + a.h, step = stride_;
    const int begin = a.x, end = a.x + a.w;
    for (int left = begin & ~63; left < end; left += 64)
    {
        const uint16_t* piece = firstPiece + line + (left >> 6) % tilesAcross;
        const int stop = piece[1];
        auto* corner = at(left, a.y - first);
        if (begin <= left && left + 64 <= end && last - first == 8) // all of the tile
        {
            for (int k = piece[0]; k < stop; ++k)
                lighten(corner + (piecePlace[k] & 7) * step + (piecePlace[k] & 0x38), pieceLight[k]);
            continue;
        }
        for (int k = piece[0]; k < stop; ++k)
        {
            const int row = piecePlace[k] & 7, x = piecePlace[k] & 0x38, from = begin - left - x, to = end - left - x;
            if (row < first || row >= last || from >= 8 || to <= 0)
                continue;
            auto* out = corner + row * step + x;
            if (from <= 0 && to >= 8)
                lighten(out, pieceLight[k]);
            else // an edge cuts it
                for (int i = std::max(from, 0); i < std::min(to, 8); ++i)
                    out[i] = raise(out[i], (pieceLight[k] >> 4 * i & 15) * 0x010101);
        }
    }
}

void Canvas::cell(const Rect& r, int radius, uint32_t top, uint32_t bottom, bool contours)
{
    const Rect a = r.intersect(clip_);
    const int right = r.x + r.w, end = a.x + a.w, low = a.y + a.h;
    for (int y = a.y, next; y < low; y = next) // the rows that a line of tiles has, while they are still in the cache
    {
        next = std::min((y | 7) + 1, low);
        for (int j = y; j < next; ++j)
            if (top == bottom && ! contours)
                plainSpan(at(a.x, j), a.w, top); // just the colour that the host's boxes have
            else
                ditherSpan(at(a.x, j), a.x, j, a.w, between(top, bottom, j - r.y, r.h - 1));
        if (contours)
            contour({a.x, y, a.w, next - y});
    }
    for (int y = a.y; y < low; ++y)
    {
        const int j = std::min(y - r.y, r.y + r.h - 1 - y);
        if (j >= radius)
        {
            y = r.y + r.h - 1 - radius; // on to the corners at the bottom
            continue;
        }
        // The page shows around the corners.
        auto* row = at(0, y);
        const Arc arc(j, radius);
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
    // A slanted line crosses a row in a few columns. The light ends 1/256 pixel inside of `half`, and the rest of the
    // room is for the rounding.
    const float lean = level ? 0.f : vx / vy, wide = level ? 0.f : outer * std::sqrt(length) / std::fabs(vy);
    const float half = wide + .02f + 1e-6f * (wide + std::fabs(vx));
    const auto weight = [&](float d) { return d < reach ? (d <= core ? 256 : coverage(outer - std::sqrt(d))) * alpha >> 8 : 0; };
    // Between the ends of an upright line every row is alike, up to `slack`: what the rounding leaves of the distance
    // along the line is lost when it is added to the one across, or both together still lie in the core.
    constexpr int widest = 32;
    uint16_t same[widest];
#if KERF_NEON_PANEL
    uint32_t part[widest], whole[widest]; // a weight for each channel, and the channels of a full one
#endif
    float slack = -1.f;
    if (vx == 0.f && ! level && a.w <= widest)
    {
        slack = core * .25f;
        for (int i = 0; i < a.w; ++i)
        {
            const float px = a.x + i + .5f - x0, d = px * px;
            same[i] = uint16_t(weight(d));
#if KERF_NEON_PANEL
            part[i] = std::min<uint32_t>(same[i], 255) * 0x01010101;
            whole[i] = same[i] == 256 ? 0xffffff : 0;
#endif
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
            const float around = std::sqrt(rest), start = std::min(x0, x1), stop = std::max(x0, x1);
            from = std::max(from, below(start - around - .5f));
            to = std::min(to, above(stop + around + .5f));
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
                row += a.x;
                int i = 0;
#if KERF_NEON_PANEL
                const auto ink = vdupq_n_u32(color);
                for (; i + 4 <= a.w; i += 4)
                {
                    const auto weights = vreinterpretq_u8_u32(vld1q_u32(part + i));
                    const auto mixed = blendFour(vld1q_u32(row + i), vreinterpretq_u8_u32(ink), weights);
                    vst1q_u32(row + i, vbslq_u32(vld1q_u32(whole + i), ink, mixed));
                }
#endif
                for (; i < a.w; ++i)
                    if (same[i])
                        row[i] = blend(row[i], color, same[i]);
                continue;
            }
        }
        else
        {
            const auto column = [&](float v) { return int(std::min(float(a.x + a.w), std::max(float(a.x), v))); };
            const float middle = x0 + py * lean - .5f; // of the line, among the middles of the pixels
            from = column(middle - half);
            to = std::min(to, column(middle + half) + 1);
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

namespace
{
// A column of a line covers the way to its neighbours: half of it on a gentle slope, all of it on an edge. In 1/256
// pixel, as all heights here.
int wayOver(int step, bool fine)
{
    const int size = std::abs(step);
    return fine || size <= 256 ? step / 2 : size >= 1024 ? step : step * (128 + ((size - 256) * 43 >> 8)) >> 8;
}

#if KERF_NEON_PANEL
inline int32x4_t wayOver(int32x4_t step, bool fine)
{
    const auto half = vshrq_n_s32(vreinterpretq_s32_u32(vsraq_n_u32(vreinterpretq_u32_s32(step),
                                                                     vreinterpretq_u32_s32(step), 31)), 1);
    if (fine)
        return half;
    const auto size = vabsq_s32(step), over = vsubq_s32(size, vdupq_n_s32(256));
    // Without a sign, because the steps of an edge may overflow here. They are not used.
    const auto part = vaddq_u32(vshrq_n_u32(vmulq_n_u32(vreinterpretq_u32_s32(over), 43), 8), vdupq_n_u32(128));
    const auto some = vshrq_n_s32(vreinterpretq_s32_u32(vmulq_u32(vreinterpretq_u32_s32(step), part)), 8);
    const auto steep = vbslq_s32(vcgeq_s32(size, vdupq_n_s32(1024)), step, some);
    return vbslq_s32(vcleq_s32(size, vdupq_n_s32(256)), half, steep);
}
inline int32x4_t heightOf(const float* y) { return vcvtq_s32_f32(vmulq_n_f32(vld1q_f32(y), 256.f)); }

// Eight columns of a line, each from `low` to `high` below the first row. Every row takes what a column covers of it.
void lightRows(uint32_t* out, int stride, int rows, int16x8_t low, int16x8_t high, uint32_t color, unsigned alpha)
{
    const auto channel = [&](int shift) { return vdup_n_u8(uint8_t(color >> shift)); };
    const uint8x8_t ink[] = {channel(0), channel(8), channel(16)};
    const auto pixel = vdupq_n_s16(256), none = vdupq_n_s16(0);
    const auto most = vdup_n_u16(uint16_t(alpha));
    const auto row = [&](auto solid) {
        const auto covered = vqsubq_s16(vminq_s16(high, pixel), vmaxq_s16(low, none));
        const auto in = vreinterpretq_u16_s16(vmaxq_s16(covered, none));
        const auto weight = solid ? vqmovn_u16(in) : vshrn_n_u16(vmulq_lane_u16(in, most, 0), 8);
        const auto rest = vmvn_u8(weight);
        auto bg = vld4_u8(reinterpret_cast<const uint8_t*>(out));
        const auto full = vmovn_u16(vceqq_u16(in, vreinterpretq_u16_s16(pixel)));
        for (int c = 0; c < 3; ++c)
        {
            // blend()
            const auto mixed = vshrn_n_u16(vaddw_u8(vmlal_u8(vmull_u8(bg.val[c], rest), ink[c], weight), bg.val[c]), 8);
            bg.val[c] = solid ? vbsl_u8(full, ink[c], mixed) : mixed;
        }
        vst4_u8(reinterpret_cast<uint8_t*>(out), bg);
        low = vqsubq_s16(low, pixel);
        high = vqsubq_s16(high, pixel);
        out += stride;
    };
    if (alpha == 256)
        for (; rows > 0; --rows)
            row(std::true_type{});
    else
        for (; rows > 0; --rows)
            row(std::false_type{});
}
#endif
} // namespace

void Canvas::curve(int x, const float* y, int n, float half, uint32_t color, unsigned alpha, int16_t* horizon)
{
    const int first = clip_.y, last = clip_.y + clip_.h - 1, left = clip_.x, right = clip_.x + clip_.w;
    const int thick = int(half * 256.f);
    const bool fine = half < .7f;
    const auto height = [&](int i) { return int(y[i] * 256.f); };
    const auto over = [&](int i) { return i >= 0 && i + 1 < n ? wayOver(height(i + 1) - height(i), fine) : 0; };
    int i = 0;
#if KERF_NEON_PANEL
    int steep = 0;               // columns up to here go one by one
    bool eight = false;          // the last eight columns went at once
    int32x4_t before = vdupq_n_s32(0);
#endif
    while (i < n)
    {
#if KERF_NEON_PANEL
        if (i >= steep && i + 8 < n && x + i >= left && x + i + 8 <= right)
        {
            if (! eight)
                before = vdupq_n_s32(over(i - 1));
            const auto here0 = heightOf(y + i), here1 = heightOf(y + i + 4);
            const auto after0 = wayOver(vsubq_s32(heightOf(y + i + 1), here0), fine);
            const auto after1 = wayOver(vsubq_s32(heightOf(y + i + 5), here1), fine);
            const auto back0 = vnegq_s32(vextq_s32(before, after0, 3)), back1 = vnegq_s32(vextq_s32(after0, after1, 3));
            const auto none = vdupq_n_s32(0), thin = vdupq_n_s32(thick);
            const auto low0 = vaddq_s32(vsubq_s32(here0, thin), vminq_s32(vminq_s32(after0, back0), none));
            const auto low1 = vaddq_s32(vsubq_s32(here1, thin), vminq_s32(vminq_s32(after1, back1), none));
            auto high0 = vaddq_s32(vaddq_s32(here0, thin), vmaxq_s32(vmaxq_s32(after0, back0), none));
            auto high1 = vaddq_s32(vaddq_s32(here1, thin), vmaxq_s32(vmaxq_s32(after1, back1), none));
            if (horizon)
            {
                const auto limit = vld1q_s16(horizon + i);
                high0 = vminq_s32(high0, vshll_n_s16(vget_low_s16(limit), 8));
                high1 = vminq_s32(high1, vshll_n_s16(vget_high_s16(limit), 8));
            }
            // The rows that the eight reach, and the height of all of them together.
            const auto top4 = vminq_s32(low0, low1), end4 = vmaxq_s32(high0, high1);
            const auto tall4 = vaddq_s32(vsubq_s32(high0, low0), vsubq_s32(high1, low1));
            const auto top = vpmin_s32(vget_low_s32(top4), vget_high_s32(top4));
            const auto end = vpmax_s32(vget_low_s32(end4), vget_high_s32(end4));
            const auto tall = vpadd_s32(vget_low_s32(tall4), vget_high_s32(tall4));
            const int from = std::max(vget_lane_s32(vpmin_s32(top, top), 0) >> 8, first);
            const int to = std::min((vget_lane_s32(vpmax_s32(end, end), 0) - 1) >> 8, last);
            // On an edge most of those rows are empty in most of the columns.
            if (to - from < 100 && (to - from) * 3 <= (vget_lane_s32(vpadd_s32(tall, tall), 0) >> 8) + 28)
            {
                if (horizon)
                    vst1q_s16(horizon + i, vminq_s16(vld1q_s16(horizon + i),
                                                     vcombine_s16(vshrn_n_s32(low0, 8), vshrn_n_s32(low1, 8))));
                if (from <= to)
                {
                    const auto start = vdupq_n_s32(from * 256);
                    const auto down = [&](int32x4_t v) { return vqmovn_s32(vsubq_s32(v, start)); };
                    lightRows(at(x + i, from), stride_, to - from + 1, vcombine_s16(down(low0), down(low1)),
                              vcombine_s16(down(high0), down(high1)), color, alpha);
                }
                before = after1;
                eight = true;
                i += 8;
                continue;
            }
            steep = i + 8;
        }
        eight = false;
        const int stop = i < steep ? steep : i + 1;
#else
        const int stop = n;
#endif
        int here = height(i), back = over(i - 1);
        for (; i < stop; ++i)
        {
            const int next = i + 1 < n ? height(i + 1) : here, after = wayOver(next - here, fine);
            const int low = here - thick + std::min(std::min(after, -back), 0);
            const int high = here + thick + std::max(std::max(after, -back), 0);
            here = next;
            back = after;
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
    const int low = a.y + a.h;
    for (int j = std::max(a.y, highest), next; j < low; j = next)
    {
        // Eight rows at a time. The light fades out towards the floor.
        next = std::min(j + 8, low);
        unsigned level[8];
        for (int k = j; k < next; ++k)
            level[k - j] = quotient(alpha * unsigned(bottom - k), unsigned(bottom - top));
        int i = begin;
#if KERF_NEON_PANEL
        for (; level[0] < 256 && i + 8 <= end; i += 8)
        {
            const int upper = std::max(j, int(first[(i - begin) >> 3]));
            if (upper >= next)
                continue;
            const auto from = vld1q_s16(start + i);
            const auto fg = vld4_u8(reinterpret_cast<const uint8_t*>(tint + i));
            auto* out = reinterpret_cast<uint8_t*>(at(x + i, upper));
            for (int k = upper; k < next; ++k, out += stride_ * 4)
            {
                // blend() for eight pixels.
                const auto lit = vmovn_u16(vcgeq_s16(vdupq_n_s16(int16_t(k)), from));
                const auto in = vand_u8(vdup_n_u8(uint8_t(level[k - j])), lit);
                const auto rest = vmvn_u8(in);
                auto bg = vld4_u8(out);
                for (int c = 0; c < 3; ++c)
                    bg.val[c] = vshrn_n_u16(vaddw_u8(vmlal_u8(vmull_u8(bg.val[c], rest), fg.val[c], in), bg.val[c]), 8);
                vst4_u8(out, bg);
            }
        }
#endif
        for (; i < end; ++i)
            for (int k = std::max(j, int(start[i])); k < next; ++k)
            {
                auto& pixel = *at(x + i, k);
                pixel = blend(pixel, tint[i], level[k - j]);
            }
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
