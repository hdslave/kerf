// SPDX-License-Identifier: MIT
#include "canvas.h"
#include "panel_font.h"

#include <algorithm>
#include <cstdlib>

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

void Canvas::fill(const Rect& r, uint32_t c)
{
    const Rect a = r.intersect(clip_);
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
            std::fill_n(px_ + (start + unsigned(i) * stride_), a.w, c);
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

void Canvas::line(int x, int y, int x1, int y1, uint32_t c)
{
    // Two pixels wide, with fractional coverage on both edges. Advance on the longer axis.
    if (y == y1)
        return fill({std::min(x, x1), y - 1, std::abs(x1 - x) + 1, 2}, c);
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
    const int step = (y1 - y) * 16384 / std::max(1, x1 - x);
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

void Canvas::disc(int cx, int cy, int r, uint32_t c)
{
    // Only the outer pixel needs a fractional weight. Approximate its distance
    // from the edge by linearising the squared radius over that one pixel.
    const int inner = r * (r - 1), outer = r * (r + 1);
    const int scale = 128 / std::max(1, r);
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x)
        {
            const int d = x * x + y * y;
            if (d < outer)
                pixel(cx + x, cy + y, c, d <= inner ? 256 : (outer - d) * scale);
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
                out[col] = blend(out[col], c, a * 17 + (a >> 3));
            }
        }
        x += g.advance + (s[1] ? tracking : 0);
    }
    return x;
}

} // namespace kerf
