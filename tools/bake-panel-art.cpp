// SPDX-License-Identifier: MIT
// Optional maintainer tool. Generate the Kerf wordmark and optical-disc artwork.
// c++ -std=c++17 -O2 tools/bake-panel-art.cpp $(pkg-config --cflags --libs cairo-svg) -o bake-art
// ./bake-art [native.png [large.png [logo.svg]]] >src/panel_art.h
#include <cairo.h>
#include <cairo-svg.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

namespace
{
constexpr int width = 348, height = 56, scale = 4;
constexpr int compactW = 54, compactH = 38;
constexpr double pi = 3.141592653589793;

struct Color
{
    double r, g, b;
    void add(Color c, double intensity)
    {
        r += c.r * intensity;
        g += c.g * intensity;
        b += c.b * intensity;
    }
    uint32_t rgb() const
    {
        auto byte = [](double x) { return static_cast<uint32_t>(std::clamp(x, 0., 255.)); };
        return 0xff000000 | byte(r) << 16 | byte(g) << 8 | byte(b);
    }
};

constexpr Color ice{174, 240, 255}, azure{30, 140, 255}, ultraviolet{111, 55, 255};
double sq(double x) { return x * x; }
double glow(double x, double radius) { return 1. / (1. + sq(x / radius)); }

// Rotate into the plane of the record. The highlight fans split into colours
// across the groove field. The inner hub stays dark and polished.
Color disc(double r, double a)
{
    const double sweep = a + .028 * std::sin(.11 * r + 1.);
    const double beam = .5 * std::sin(2 * (sweep - .77));
    const double iris = sq(std::cos(sweep - .77));
    const double specular = glow(std::sin(sweep - .22), .052) + .83 * glow(std::sin(sweep + 1.03), .097);
    const double light = .22 + .78 * sq(std::cos(2 * sweep - .75));
    Color p{5, 10, 26};
    if (r > 18 && r < 52)
    {
        const double track = .78 + .16 * std::sin(r * 5.5) + .06 * std::sin(r * 1.9);
        p.add(azure, track * (.02 + .28 * light));
        p.add(ultraviolet, track * .58 * sq(std::sin(3 * sweep + .1)));
        p.add(ice, track * specular * 1.36);
        const double corona = track * (.14 + .86 * iris);
        p.add({240, 34, 155}, corona * .98 * glow(beam - .24, .085));
        p.add({255, 144, 17}, corona * 1.04 * glow(beam - .1, .062));
        p.add({24, 255, 141}, corona * .99 * glow(beam + .035, .076));
        p.add({33, 143, 255}, corona * glow(beam + .149, .09));
        p.add({75, 47, 232}, corona * glow(beam + .25, .09));
    }
    if (r < 18)
    {
        p.add(ice, specular * .65);
        p.add(azure, .16 * light);
    }
    for (double radius : {7., 12., 15., 17.5, 20., 45., 49., 52., 54.})
        p.add(ice, glow(r - radius, .35) * (.12 + .68 * light));
    if (r < 6.)
        return {3, 6, 15};
    return p;
}

Color artwork(double dx, double dy)
{
    const Color ground{8, 9, 19};
    Color p = ground;
    const double u = .88 * dx - .475 * dy, v = (.475 * dx + .88 * dy) / .62;
    const double r = std::hypot(u, v);
    p.add(ultraviolet, .16 * glow(r - 55, 13));
    p.add(azure, .18 * glow(r - 55, 4));
    if (r < 55)
        p = disc(r, std::atan2(v, u));
    else
    {
        // A cool edge catches the light across the thickness of the disc.
        const double lip = std::hypot(u + .94, v - 2.84);
        p.add(azure, .55 * glow(lip - 55, .65) * glow(dx - 34, 21));
    }

    // A second, shallower ellipse passes behind the disc and re-emerges at the near edge.
    const double m = dx * .95 + dy * .31, n = -dx * .31 + dy * .95;
    const double orbit = std::hypot(m / 3.92, n);
    if (n > 0 || r > 55)
    {
        p.add(azure, .68 * glow(orbit - 14., .81));
        p.add(ice, 1.12 * glow(orbit - 14., .29));
        p.add(ultraviolet, .7 * glow(orbit - 15.2, .25));
    }
    const double sx = dx + 44, sy = dy + 5.5;
    p.add(ice, 1.7 * glow(sx, 1.6) * glow(sy, 1.6) + glow(sx, 12.) * glow(sy, .32));
    // Fade out before the edge so the reduced disc joins the same dark ground.
    const double fade = std::clamp(std::min(63 - std::abs(dx), 45 - std::abs(dy)) / 5., 0., 1.);
    Color result{};
    result.add(ground, 1. - fade);
    result.add(p, fade);
    return result;
}

struct Point { double x, y; };

void polygon(cairo_t* c, std::initializer_list<Point> path)
{
    cairo_new_sub_path(c);
    for (auto p : path)
        cairo_line_to(c, p.x, p.y);
    cairo_close_path(c);
}

void emblem(cairo_t* c)
{
    cairo_save(c);
    cairo_arc(c, 31, 28, 21, 0, 2 * pi);
    cairo_clip(c);
    auto* g = cairo_pattern_create_linear(0, 7, 0, 49);
    cairo_pattern_add_color_stop_rgb(g, 0, 1., .69, .17);
    cairo_pattern_add_color_stop_rgb(g, 1, 1., .24, .04);
    cairo_set_source(c, g);
    cairo_paint(c);
    cairo_pattern_destroy(g);
    cairo_set_source_rgb(c, .02, .035, .08);
    polygon(c, {{30,3},{34,3},{20,53},{16,53}});
    polygon(c, {{24,29},{54,6},{54,12},{31,29},{48,47},{43,47}});
    polygon(c, {{36,27},{55,13},{55,16},{39,28},{53,43},{50,44}});
    cairo_fill(c);
    cairo_restore(c);
}

void wordmark(cairo_t* c)
{
    cairo_save(c);
    cairo_translate(c, 64, 9);
    // K. The diagonal is separated from the spine by the same cut as the disc.
    cairo_rectangle(c, 0, 0, 7, 25);
    polygon(c, {{9,11},{25,0},{36,0},{18,12},{37,25},{25,25},{9,14}});
    // E and F share an extended top and an inset middle blade.
    cairo_move_to(c, 76, 0);
    cairo_line_to(c, 73, 5.5);
    cairo_line_to(c, 50, 5.5);
    cairo_curve_to(c, 47, 5.5, 47, 6, 47, 9.75);
    cairo_line_to(c, 70, 9.75);
    cairo_line_to(c, 67, 15);
    cairo_line_to(c, 47, 15);
    cairo_curve_to(c, 47, 19, 47, 19.5, 50, 19.5);
    cairo_line_to(c, 76, 19.5);
    cairo_line_to(c, 73, 25);
    cairo_line_to(c, 50, 25);
    cairo_curve_to(c, 43, 25, 40, 22, 40, 16);
    cairo_line_to(c, 40, 9);
    cairo_curve_to(c, 40, 3, 43, 0, 50, 0);
    cairo_close_path(c);
    // R. A continuous shoulder and a diagonal leg aligned with the K.
    cairo_move_to(c, 80, 25);
    cairo_line_to(c, 80, 0);
    cairo_line_to(c, 106, 0);
    cairo_curve_to(c, 119, 0, 120, 16, 107, 16.5);
    cairo_line_to(c, 119, 25);
    cairo_line_to(c, 108, 25);
    cairo_line_to(c, 90, 12);
    cairo_line_to(c, 105, 12);
    cairo_curve_to(c, 110, 12, 110, 5.5, 105, 5.5);
    cairo_line_to(c, 87, 5.5);
    cairo_line_to(c, 87, 25);
    cairo_close_path(c);
    cairo_move_to(c, 122, 25);
    cairo_line_to(c, 122, 9);
    cairo_curve_to(c, 122, 3, 125, 0, 132, 0);
    cairo_line_to(c, 157, 0);
    cairo_line_to(c, 154, 5.5);
    cairo_line_to(c, 132, 5.5);
    cairo_curve_to(c, 129, 5.5, 129, 6, 129, 10.5);
    cairo_line_to(c, 151, 10.5);
    cairo_line_to(c, 148, 16);
    cairo_line_to(c, 129, 16);
    cairo_line_to(c, 129, 25);
    cairo_close_path(c);
    auto* g = cairo_pattern_create_linear(0, 0, 0, 25);
    cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1);
    cairo_pattern_add_color_stop_rgb(g, .54, .83, .90, 1);
    cairo_pattern_add_color_stop_rgb(g, .57, .66, .76, .90);
    cairo_pattern_add_color_stop_rgb(g, 1, .95, .99, 1);
    cairo_set_source(c, g);
    cairo_fill(c);
    cairo_pattern_destroy(g);
    cairo_restore(c);
}

// The engraved line below the logotype is drawn on the panel's pixel grid.
// Each letter is a single continuous tool path except for its cross stroke.
void caption(cairo_t* c)
{
    cairo_save(c);
    cairo_translate(c, 64.5, 41.5);
    cairo_set_line_width(c, 1.);
    cairo_set_line_cap(c, CAIRO_LINE_CAP_SQUARE);
    cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgb(c, .66, .81, 1.);
    auto line = [&](std::initializer_list<Point> points) {
        cairo_new_sub_path(c);
        for (auto p : points)
            cairo_line_to(c, p.x, p.y);
    };
    for (char ch : "MONO SYNTHESIZER")
    {
        switch (ch)
        {
        case 'M': line({{0,6},{0,0},{2.5,4},{5,0},{5,6}}); break;
        case 'O':
            cairo_new_sub_path(c);
            cairo_arc(c, 2, 2, 2, pi, 1.5 * pi);
            cairo_arc(c, 3, 2, 2, 1.5 * pi, 2 * pi);
            cairo_arc(c, 3, 4, 2, 0, .5 * pi);
            cairo_arc(c, 2, 4, 2, .5 * pi, pi);
            cairo_close_path(c);
            break;
        case 'N': line({{0,6},{0,0},{5,6},{5,0}}); break;
        case 'S':
            line({{4.5,0},{1.5,0}});
            cairo_curve_to(c, -.5, 0, -.5, 3, 1.5, 3);
            cairo_line_to(c, 3.5, 3);
            cairo_curve_to(c, 5.5, 3, 5.5, 6, 3.5, 6);
            cairo_line_to(c, .5, 6);
            break;
        case 'Y': line({{0,0},{2.5,3},{5,0}}); line({{2.5,3},{2.5,6}}); break;
        case 'T': line({{0,0},{4,0}}); line({{2,0},{2,6}}); break;
        case 'H': line({{0,0},{0,6}}); line({{0,3},{5,3}}); line({{5,0},{5,6}}); break;
        case 'E': line({{4,0},{0,0},{0,6},{4,6}}); line({{0,3},{3,3}}); break;
        case 'I': line({{2,0},{2,6}}); break;
        case 'Z': line({{0,0},{5,0},{0,6},{5,6}}); break;
        case 'R':
            line({{0,6},{0,0},{3.5,0}});
            cairo_curve_to(c, 5.5, 0, 5.5, 3, 3.5, 3);
            line({{0,3},{3.5,3}}); line({{2,3},{5,6}});
            break;
        }
        cairo_stroke(c);
        cairo_translate(c, 10, 0);
    }
    cairo_restore(c);
}

void logo(cairo_t* ctx)
{
    emblem(ctx);
    wordmark(ctx);
    caption(ctx);
}

template<int H, int W> void emit(const char* name, const uint32_t (&image)[H][W])
{
    std::printf("constexpr uint16_t %s[%d][%d] = {\n", name, H, W);
    for (auto& row : image)
    {
        std::puts("    {");
        int i = 0;
        for (auto p : row)
        {
            const unsigned rgb = ((p >> 8) & 0xf800) | ((p >> 5) & 0x7e0) | ((p >> 3) & 31);
            std::printf("%s%u,%s", i % 17 ? "" : "        ", rgb, i % 17 == 16 ? "\n" : "");
            ++i;
        }
        std::puts("\n    },");
    }
    std::puts("};");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 3)
    {
        auto* svg = cairo_svg_surface_create(argv[3], 231, height);
        auto* ctx = cairo_create(svg);
        logo(ctx);
        const auto status = cairo_status(ctx);
        cairo_destroy(ctx);
        cairo_surface_finish(svg);
        const auto written = cairo_surface_status(svg);
        cairo_surface_destroy(svg);
        if (status != CAIRO_STATUS_SUCCESS || written != CAIRO_STATUS_SUCCESS)
            return 1;
    }

    auto* art = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width * scale, height * scale);
    auto* pixels = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(art));
    if (!pixels)
        return 1;
    for (int y = 0; y < height * scale; ++y)
        for (int x = 0; x < width * scale; ++x)
            pixels[y * width * scale + x] = artwork((x + .5) / scale - 284, (y + .5) / scale - 28).rgb();
    cairo_surface_mark_dirty(art);
    auto* ctx = cairo_create(art);
    cairo_scale(ctx, scale, scale);
    logo(ctx);
    cairo_surface_flush(art);
    if (cairo_status(ctx) != CAIRO_STATUS_SUCCESS ||
        (argc > 2 && cairo_surface_write_to_png(art, argv[2]) != CAIRO_STATUS_SUCCESS))
        return 1;
    cairo_destroy(ctx);

    uint32_t native[height][width];
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            Color pixel{};
            for (int j = 0; j < scale; ++j)
                for (int i = 0; i < scale; ++i)
                {
                    const auto p = pixels[(y * scale + j) * width * scale + x * scale + i];
                    pixel.add({double(p >> 16 & 255), double(p >> 8 & 255), double(p & 255)}, 1. / (scale * scale));
                }
            native[y][x] = pixel.rgb();
        }
    cairo_surface_destroy(art);
    if (argc > 1)
    {
        auto* preview = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(native),
                                                          CAIRO_FORMAT_ARGB32, width, height, width * 4);
        if (cairo_surface_write_to_png(preview, argv[1]) != CAIRO_STATUS_SUCCESS)
            return 1;
        cairo_surface_destroy(preview);
    }
    // Shorter headers have room for the full type but only a small disc.
    // Pre-filter that disc separately so the plug-in can still use a straight blit.
    uint32_t small[compactH][compactW];
    for (int y = 0; y < compactH; ++y)
        for (int x = 0; x < compactW; ++x)
        {
            Color pixel{};
            for (int j = 0; j < scale; ++j)
                for (int i = 0; i < scale; ++i)
                    pixel.add(artwork((x + (i + .5) / scale - compactW / 2) * 2.38,
                                      (y + (j + .5) / scale - compactH / 2) * 2.38), 1. / (scale * scale));
            small[y][x] = pixel.rgb();
        }
    std::puts("// SPDX-License-Identifier: MIT\n// Generated by tools/bake-panel-art.cpp. RGB565.\n"
              "#pragma once\n#include <cstdint>\nnamespace kerf\n{");
    emit("masthead", native);
    emit("compactDisc", small);
    std::puts("} // namespace kerf");
}
