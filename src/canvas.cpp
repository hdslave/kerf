// SPDX-License-Identifier: MIT
#include "canvas.h"
#include "panel_font.h"

#include <algorithm>
#include <cstdlib>
#if defined(__ARM_NEON)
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

// Most panel pixels are long opaque runs. Store a complete pair of
// 32-byte lines per iteration, even on surfaces with a padded stride.
static inline void span(uint32_t* out, int n, uint32_t color)
{
#if defined(__ARM_NEON)
    const auto block = vdupq_n_u32(color);
    for (; n >= 16; n -= 16, out += 16)
    {
        vst1q_u32(out, block);
        vst1q_u32(out + 4, block);
        vst1q_u32(out + 8, block);
        vst1q_u32(out + 12, block);
    }
    for (; n >= 4; n -= 4, out += 4)
        vst1q_u32(out, block);
    if (n & 2)
    {
        vst1_u32(out, vget_low_u32(block));
        out += 2;
    }
    if (n & 1)
        *out = color;
#else
    std::fill_n(out, n, color);
#endif
}

void Canvas::fill(const Rect& r, uint32_t c)
{
    const int x = std::max(r.x, clip_.x), y = std::max(r.y, clip_.y);
    const int w = std::min(r.x + r.w, clip_.x + clip_.w) - x;
    const int h = std::min(r.y + r.h, clip_.y + clip_.h) - y;
    if (w <= 0 || h <= 0)
        return;
    const Rect a{x, y, w, h};
    // Grids, traces and response bars are mostly one or two pixels wide.
    const unsigned start = unsigned(a.y) * stride_ + a.x;
    if (a.w <= 2)
    {
        for (int i = 0; i < a.h; ++i)
        {
            auto* row = px_ + (start + unsigned(i) * stride_);
            row[0] = c;
            if (a.w == 2)
                row[1] = c;
        }
    }
    else
        for (int i = 0; i < a.h; ++i)
            span(px_ + (start + unsigned(i) * stride_), a.w, c);
}

void Canvas::row(int x, int y, int end, uint32_t color)
{
    if (y < clip_.y || y >= clip_.y + clip_.h)
        return;
    x = std::max(x, clip_.x);
    end = std::min(end, clip_.x + clip_.w);
    if (end > x)
        span(px_ + unsigned(y) * stride_ + x, end - x, color);
}

static inline void vertical(uint32_t* base, int stride, int j, int end, uint32_t color)
{
    for (; j + 3 < end; j += 4)
    {
        auto* p = base + unsigned(j) * stride;
        p[0] = p[stride] = p[stride * 2] = p[stride * 3] = color;
    }
    for (; j < end; ++j)
        base[unsigned(j) * stride] = color;
}

void Canvas::column(int x, int y, int end, uint32_t color)
{
    if (x >= clip_.x && x < clip_.x + clip_.w)
        vertical(px_ + x, stride_, std::max(y, clip_.y), std::min(end, clip_.y + clip_.h), color);
}

// Adjacent bands under the response share one clipping test per column.
// The four heights are ordered from top to bottom, with bottom exclusive.
void Canvas::bands(int x, int top, int first, int second, int bottom, uint32_t a, uint32_t b, uint32_t c)
{
    if (x < clip_.x || x >= clip_.x + clip_.w)
        return;
    if (top < clip_.y || bottom > clip_.y + clip_.h)
    {
        column(x, top, first, a);
        column(x, first, second, b);
        column(x, second, bottom, c);
        return;
    }
    vertical(px_ + x, stride_, top, first, a);
    vertical(px_ + x, stride_, first, second, b);
    vertical(px_ + x, stride_, second, bottom, c);
}

void Canvas::blit565(int x, int y, const uint16_t* row, int width)
{
    const Rect r = Rect{x, y, width, 1}.intersect(clip_);
    if (r.empty())
        return;
    auto* out = px_ + unsigned(y) * stride_ + r.x;
    for (int i = 0; i < r.w; ++i)
    {
        const unsigned p = row[i + r.x - x];
        const unsigned rgb = ((p & 0xf800) << 8) | ((p & 0x7e0) << 5) | ((p & 31) << 3);
        out[i] = 0xff000000 | rgb | ((rgb >> 5) & 0x070007) | ((rgb >> 6) & 0x300);
    }
}

void Canvas::outline(const Rect& r, uint32_t c, int t)
{
    fill({r.x, r.y, r.w, t}, c);
    fill({r.x, r.y + r.h - t, r.w, t}, c);
    fill({r.x, r.y, t, r.h}, c);
    fill({r.x + r.w - t, r.y, t, r.h}, c);
}

// All panel colours are opaque. Blend two channels at once using 8-bit fixed-point coverage.
static uint32_t blend(uint32_t bg, uint32_t fg, unsigned a)
{
    auto mix = [&](unsigned mask) {
        return (((bg & mask) * (256 - a) + (fg & mask) * a) >> 8) & mask;
    };
    return 0xff000000 | mix(0xff00ff) | mix(0x00ff00);
}

void Canvas::pixel(int x, int y, uint32_t fg, unsigned a)
{
    if (!a || !clip_.contains(x, y))
        return;
    uint32_t& bg = px_[unsigned(y) * stride_ + x];
    if (a == 256)
    {
        bg = fg;
        return;
    }
    bg = blend(bg, fg, a);
}

// Thin background traces use a single opaque pixel. Keep antialiasing
// and the heavier stroke for the actual waveform and response.
void Canvas::wire(int x, int y, int x1, int y1, uint32_t color)
{
    if (y == y1)
        return row(std::min(x, x1), y, std::max(x, x1) + 1, color);
    const int dx = std::abs(x1 - x), sx = x < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y), sy = y < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;)
    {
        if (clip_.contains(x, y))
            px_[unsigned(y) * stride_ + x] = color;
        if (x == x1 && y == y1)
            break;
        const int e = error * 2;
        if (e >= dy)
        {
            error += dy;
            x += sx;
        }
        if (e <= dx)
        {
            error += dx;
            y += sy;
        }
    }
}

void Canvas::line(int x, int y, int x1, int y1, uint32_t c)
{
    // Two pixels wide, with fractional coverage on both edges. Advance on the longer axis.
    if (y == y1)
    {
        const int from = std::min(x, x1), to = std::max(x, x1) + 1;
        row(from, y - 1, to, c);
        row(from, y, to, c);
        return;
    }
    if (x == x1)
        return fill({x - 1, std::min(y, y1), 2, std::abs(y1 - y) + 1}, c);
    const bool steep = std::abs(y1 - y) > std::abs(x1 - x);
    if (steep)
    {
        std::swap(x, y);
        std::swap(x1, y1);
    }
    if (x1 < x)
    {
        std::swap(x, x1);
        std::swap(y, y1);
    }
    const int dx = x1 - x, dy = (y1 - y) * 16384;
    const int step = dx == 1 ? dy : dx == 4 ? dy / 4 : dy / dx;
    // Test the bounding strip once. Near a panel boundary the slower
    // pixel path still clips each fractional edge independently.
    const int along = steep ? stride_ : 1, across = steep ? 1 : stride_;
    const int lo = std::min(y, y1) - 1, hi = std::max(y, y1) + 1;
    if (clip_.contains(steep ? lo : x, steep ? x : lo) &&
        clip_.contains(steep ? hi : x1, steep ? x1 : hi))
    {
        int pos = y * 16384;
        for (; x <= x1; ++x, pos += step)
        {
            auto* mid = px_ + unsigned(x) * along + unsigned(pos >> 14) * across;
            const unsigned a = (pos >> 6) & 255;
            mid[-across] = blend(mid[-across], c, 256 - a);
            mid[0] = c;
            if (a)
                mid[across] = blend(mid[across], c, a);
        }
        return;
    }
    for (int pos = y * 16384; x <= x1; ++x, pos += step)
    {
        const int mid = pos >> 14;
        const unsigned frac = (pos >> 6) & 255;
        auto dot = [&](int n, unsigned a) { pixel(steep ? n : x, steep ? x : n, c, a); };
        dot(mid - 1, 256 - frac);
        dot(mid, 256);
        dot(mid + 1, frac);
    }
}

int Canvas::textWidth(const char* s, Face face, int tracking)
{
    int width = 0;
    for (; *s; ++s)
    {
        const unsigned ch = static_cast<unsigned char>(*s);
        if (ch <= 'Z')
            width += panel_font::glyphs[face][ch].advance + (s[1] ? tracking : 0);
    }
    return width;
}

int Canvas::text(int x, int y, const char* s, Face face, uint32_t c, int tracking)
{
    for (; *s; ++s)
    {
        const unsigned ch = static_cast<unsigned char>(*s);
        if (ch > 'Z')
            continue;
        const auto& g = panel_font::glyphs[face][ch];
        const int top = y + panel_font::capHeight[face] - g.y;
        const Rect box{x + g.x, top, g.w, g.h};
        const Rect visible = box.intersect(clip_);
        for (int row = visible.y; row < visible.y + visible.h; ++row)
        {
            auto* out = px_ + unsigned(row) * stride_ + visible.x;
            unsigned i = (row - top) * g.w + visible.x - box.x;
            for (int col = 0; col < visible.w; ++col, ++i)
            {
                const unsigned pair = panel_font::pixels[g.offset + i / 2];
                const unsigned a = (pair >> ((i & 1) * 4)) & 15;
                if (a)
                    out[col] = a == 15 ? c : blend(out[col], c, a * 17 + (a >> 3));
            }
        }
        x += g.advance + (s[1] ? tracking : 0);
    }
    return x;
}

} // namespace kerf
