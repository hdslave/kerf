// SPDX-License-Identifier: MIT
// Optional maintainer tool. Generate the Kerf wordmark and the liquid surface whose contours the cells show.
// c++ -std=c++17 -O2 tools/bake-panel-art.cpp $(pkg-config --cflags --libs cairo-svg) -o bake-art
// ./bake-art [large.png [logo.svg]] >src/panel_art.h
#include <cairo.h>
#include <cairo-svg.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <utility>
#include <vector>

namespace
{
constexpr int logoW = 148, logoH = 46; // the drawing
// The panel's copy: what is left of it without the margins, smaller.
constexpr int panelW = 82, panelH = 18;
constexpr double panelScale = .744, panelX = 9.6, panelY = 11;

struct Rgb
{
    double r = 0, g = 0, b = 0;
    Rgb operator+(Rgb o) const { return {r + o.r, g + o.g, b + o.b}; }
    Rgb operator*(double k) const { return {r * k, g * k, b * k}; }
};
Rgb hex(unsigned v) { return {(v >> 16) / 255., (v >> 8 & 255) / 255., (v & 255) / 255.}; }
Rgb mix(Rgb a, Rgb b, double t) { return a * (1 - t) + b * t; }
double smooth(double a, double b, double x)
{
    x = std::clamp((x - a) / (b - a), 0., 1.);
    return x * x * (3 - 2 * x);
}

// Wide plain capitals in one weight. The slit between the stem and the arms of the K is the cut the synth is named after.
void wordmark(cairo_t* c)
{
    constexpr double top = 12.5, height = 21, low = top + height, middle = top + height / 2, bar = 4.4;
    double x = 11;
    auto box = [&](double a, double b, double w, double h) { cairo_rectangle(c, x + a, b, w, h); cairo_fill(c); };
    auto shape = [&](std::initializer_list<std::pair<double, double>> points) {
        for (auto& p : points)
            cairo_line_to(c, x + p.first, p.second);
        cairo_close_path(c);
        cairo_fill(c);
    };
    // K
    box(0, top, bar, height);
    shape({{17, top}, {23.2, top}, {12.7, middle}, {23.2, low}, {17, low}, {6.5, middle}});
    // E
    x += 31;
    box(0, top, bar, height);
    box(0, top, 19.5, bar);
    box(0, middle - bar / 2, 17.5, bar);
    box(0, low - bar, 19.5, bar);
    // R
    x += 27.5;
    box(0, top, bar, height);
    constexpr double bowl = 13.2, outer = 6.6, inner = outer - bar, quarter = 1.5707963267948966;
    cairo_set_fill_rule(c, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_move_to(c, x, top);
    cairo_arc(c, x + 21 - outer, top + outer, outer, -quarter, quarter);
    cairo_line_to(c, x, top + bowl);
    cairo_close_path(c);
    cairo_move_to(c, x + bar, top + bar);
    cairo_arc(c, x + 21 - outer, top + outer, inner, -quarter, quarter);
    cairo_line_to(c, x + bar, top + bowl - bar);
    cairo_close_path(c);
    cairo_fill(c);
    cairo_set_fill_rule(c, CAIRO_FILL_RULE_WINDING);
    shape({{9.4, top + bowl - 1}, {15.2, top + bowl - 1}, {22.4, low}, {16.6, low}});
    // F
    x += 30;
    box(0, top, bar, height);
    box(0, top, 19, bar);
    box(0, middle - bar / 2 + .6, 16.5, bar);
}

// Coverage of the wordmark, `scale` samples a pixel.
std::vector<uint8_t> mask(int scale)
{
    const int w = logoW * scale, h = logoH * scale;
    auto* s = cairo_image_surface_create(CAIRO_FORMAT_A8, w, h);
    auto* c = cairo_create(s);
    cairo_scale(c, scale, scale);
    wordmark(c);
    cairo_surface_flush(s);
    std::vector<uint8_t> out(w * h);
    for (int y = 0; y < h; ++y)
        std::copy_n(cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s), w, &out[y * w]);
    cairo_destroy(c);
    cairo_surface_destroy(s);
    return out;
}

// The letters fall from white to silver.
Rgb silver(double y) { return mix(hex(0xffffff), hex(0xaeb7c6), smooth(12., 34., y)); }

struct Pixel { Rgb c; double a; };

// One pixel of the drawing averaged over a square of `size`, from `m` with `scale` samples a unit.
Pixel sample(const std::vector<uint8_t>& m, int scale, double x, double y, double size)
{
    constexpr int step = 8;
    double cover = 0;
    for (int j = 0; j < step; ++j)
        for (int i = 0; i < step; ++i)
        {
            const int a = int((x + (i + .5) / step * size) * scale), b = int((y + (j + .5) / step * size) * scale);
            if (a >= 0 && a < logoW * scale && b >= 0 && b < logoH * scale)
                cover += m[b * logoW * scale + a] / 255.;
        }
    return {silver(y + size / 2), cover / (step * step)};
}

// The height of a liquid surface, one sample every 8 pixels. The cells show it as contour lines.
constexpr int liquidW = 100, liquidH = 38;
double liquid(double x, double y)
{
    const double u = x / 100., v = y / 100.;
    const double a = u + .55 * std::sin(1.7 * v + .9 * u) + .25 * std::sin(2.9 * u - 1.1 * v);
    const double b = v + .50 * std::sin(1.3 * u + .4) + .22 * std::cos(2.3 * a);
    return 2.1 * std::sin(1.15 * a + .7) + 1.9 * std::cos(1.45 * b - .5 * a) + .8 * std::sin(2.2 * a + 1.7 * b);
}

unsigned rgb565(uint32_t p) { return ((p >> 8) & 0xf800) | ((p >> 5) & 0x7e0) | ((p >> 3) & 31); }

template<class F> void table(const char* type, const char* name, const char* dims, int count, int wrap, F value)
{
    std::printf("constexpr %s %s%s = {\n", type, name, dims);
    for (int i = 0; i < count; ++i)
        std::printf("%s%d,%s", i % wrap ? "" : "    ", int(value(i)), i % wrap == wrap - 1 || i == count - 1 ? "\n" : "");
    std::puts("};");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 1)
    {
        constexpr int out = 8, scale = out * 8;
        const auto m = mask(scale);
        std::vector<Pixel> big;
        for (int i = 0; i < logoW * out * logoH * out; ++i)
            big.push_back(sample(m, scale, i % (logoW * out) / double(out), i / (logoW * out) / double(out), 1. / out));
        auto* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, logoW * out, logoH * out);
        auto* px = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(s));
        for (int i = 0; i < logoW * out * logoH * out; ++i)
        {
            const Rgb v = big[i].c * big[i].a + hex(0x0b0d12) * (1 - big[i].a);
            auto q = [](double c) { return unsigned(std::clamp(c, 0., 1.) * 255 + .5); };
            px[i] = q(v.r) << 16 | q(v.g) << 8 | q(v.b);
        }
        cairo_surface_mark_dirty(s);
        const auto status = cairo_surface_write_to_png(s, argv[1]);
        cairo_surface_destroy(s);
        if (status != CAIRO_STATUS_SUCCESS)
            return 1;
    }
    if (argc > 2)
    {
        auto* svg = cairo_svg_surface_create(argv[2], logoW, logoH);
        auto* c = cairo_create(svg);
        auto* fill = cairo_pattern_create_linear(0, 12, 0, 34);
        const struct { double at; unsigned c; } stops[] = {{0, 0xffffff}, {1, 0xaeb7c6}};
        for (auto& s : stops)
        {
            const Rgb v = hex(s.c);
            cairo_pattern_add_color_stop_rgb(fill, s.at, v.r, v.g, v.b);
        }
        cairo_set_source(c, fill);
        wordmark(c);
        const auto status = cairo_status(c);
        cairo_pattern_destroy(fill);
        cairo_destroy(c);
        cairo_surface_finish(svg);
        const auto written = cairo_surface_status(svg);
        cairo_surface_destroy(svg);
        if (status != CAIRO_STATUS_SUCCESS || written != CAIRO_STATUS_SUCCESS)
            return 1;
    }

    constexpr int scale = 16;
    const auto m = mask(scale);
    std::vector<Pixel> image;
    for (int i = 0; i < panelW * panelH; ++i)
        image.push_back(sample(m, scale, panelX + i % panelW / panelScale, panelY + i / panelW / panelScale, 1 / panelScale));
    auto q = [](double c) { return unsigned(std::clamp(c, 0., 1.) * 255 + .5); };
    std::puts("// SPDX-License-Identifier: MIT\n// Generated by tools/bake-panel-art.cpp. Colours are RGB565 unless noted.\n"
              "#pragma once\n#include <cstdint>\nnamespace kerf::panel_art\n{");
    std::printf("constexpr int logoWidth = %d, logoHeight = %d;\n", panelW, panelH);
    std::printf("constexpr int liquidWidth = %d, liquidHeight = %d; // 8 pixels a cell, 1/4096 of a contour\n", liquidW, liquidH);
    table("uint16_t", "logo", "[logoHeight * logoWidth]", panelW * panelH, 20, [&](int i) {
        const auto& c = image[i].c;
        return rgb565(q(c.r) << 16 | q(c.g) << 8 | q(c.b));
    });
    table("uint8_t", "logoCover", "[logoHeight * logoWidth / 2]", panelW * panelH / 2, 30, [&](int i) {
        auto a = [&](int n) { return unsigned(std::clamp(image[n].a, 0., 1.) * 15 + .5); };
        return a(2 * i) | a(2 * i + 1) << 4;
    });
    table("int16_t", "liquid", "[liquidHeight * liquidWidth]", liquidW * liquidH, 20, [&](int i) {
        return std::lround(liquid(i % liquidW * 8., i / liquidW * 8.) * 4096 * .9);
    });
    std::puts("} // namespace kerf::panel_art");
}
