// SPDX-License-Identifier: MIT
// Optional maintainer tool. Generate the Kerf wordmark, ribbon and dial artwork.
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
constexpr double pi = 3.141592653589793;
struct Point { double x, y; };

// The engraved line below the logotype is drawn on the panel's pixel grid.
// Each letter is a single continuous tool path except for its cross stroke.
void caption(cairo_t* c)
{
    cairo_save(c);
    cairo_translate(c, 64.5, 41.5);
    cairo_set_line_width(c, 1.);
    cairo_set_line_cap(c, CAIRO_LINE_CAP_SQUARE);
    cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgb(c, .64, .81, .85);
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


void polygon(cairo_t* ctx, uint32_t rgb, std::initializer_list<Point> points)
{
    cairo_set_source_rgb(ctx, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255.);
    for (auto p : points)
        cairo_line_to(ctx, p.x, p.y);
    cairo_close_path(ctx);
    cairo_fill_preserve(ctx);
    cairo_set_line_width(ctx, .26);
    cairo_stroke(ctx);
}

void logo(cairo_t* c)
{
    // The spine folds inwards, with a triangular cut between the two arms.
    polygon(c, 0x48ffcf, {{10,15},{30,3},{51,14},{31,25}});
    polygon(c, 0xbaffed, {{10,15},{30,3},{32,12}});
    polygon(c, 0x04b69d, {{10,15},{32,12},{31,25}});
    polygon(c, 0x0c796f, {{10,17},{29,27},{29,52},{10,41}});
    polygon(c, 0x32e1af, {{10,17},{29,27},{10,41}});
    polygon(c, 0x85ffe3, {{10,17},{20,22},{10,41}});
    polygon(c, 0xffbc68, {{32,27},{52,16},{52,24},{32,38}});
    polygon(c, 0xff713c, {{32,27},{52,24},{32,38}});
    polygon(c, 0xffdb93, {{32,41},{41,35},{52,41},{32,52}});
    polygon(c, 0xff903f, {{32,41},{52,41},{32,52}});

    // Custom stencil. Keep the diagonals on the same pitch as the mark.
    constexpr unsigned white = 0xf5fafc;
    polygon(c, white, {{64,9},{71,9},{71,35},{64,35}});
    polygon(c, white, {{71,22},{87,9},{98,9},{82,22},{98,35},{87,35}});
    polygon(c, 0xb9d0d4, {{71,22},{82,22},{87,35}});
    polygon(c, white, {{102,9},{135,9},{130,15},{109,15},{109,29},{135,29},{130,35},{102,35}});
    polygon(c, white, {{112,19},{131,19},{126,25},{112,25}});
    polygon(c, white, {{140,35},{140,9},{170,9},{176,15},{176,21},{170,27},{177,35},
                       {167,35},{152,21},{168,21},{168,15},{147,15},{147,35}});
    polygon(c, 0xbbd2d8, {{152,21},{168,21},{170,27}});
    polygon(c, white, {{183,35},{183,9},{217,9},{212,15},{190,15},{190,35}});
    polygon(c, white, {{193,19},{212,19},{207,25},{193,25}});
    caption(c);
}

// A folded signal ribbon sits behind the header. A narrow canvas crops
// just the tail of the ribbon, leaving the full wordmark intact.
void ribbon(cairo_t* c)
{
    polygon(c, 0x11242b, {{219,46},{231,18},{263,34},{283,-4},{329,30},{348,6},{340,52}});
    polygon(c, 0x1a4c50, {{214,33},{247,23},{233,45}});
    polygon(c, 0x196067, {{225,9},{247,23},{232,29}});
    polygon(c, 0x0e3238, {{225,9},{237,14},{247,23}});
    polygon(c, 0x0c7977, {{233,45},{247,23},{258,57}});
    polygon(c, 0x0e434d, {{225,54},{233,45},{258,57}});
    polygon(c, 0x12b29a, {{247,23},{276,34},{258,57}});
    polygon(c, 0x5bfbd7, {{247,23},{268,11},{276,34}});
    polygon(c, 0xc1fcef, {{247,23},{263,7},{268,11}});
    polygon(c, 0x2adab6, {{263,7},{285,-3},{268,11}});
    polygon(c, 0x0d7876, {{268,11},{285,-3},{276,34}});
    polygon(c, 0x17434e, {{285,-3},{298,16},{276,34}});
    polygon(c, 0x196874, {{276,34},{283,55},{258,57}});
    polygon(c, 0x0d3941, {{276,34},{304,42},{283,55}});
    polygon(c, 0xffc680, {{276,34},{298,16},{291,38}});
    polygon(c, 0xf47a42, {{291,38},{298,16},{304,42}});
    polygon(c, 0xf9aa54, {{298,16},{310,2},{320,27}});
    polygon(c, 0xce532f, {{298,16},{320,27},{304,42}});
    polygon(c, 0x7d3d30, {{304,42},{320,27},{330,51}});
    polygon(c, 0x432930, {{304,42},{330,51},{319,56}});
    polygon(c, 0x9b4933, {{310,2},{337,13},{320,27}});
    polygon(c, 0x422828, {{337,13},{344,38},{320,27}});
    polygon(c, 0x281f25, {{320,27},{344,38},{330,51}});
    polygon(c, 0x4f3332, {{337,13},{346,3},{343,22}});
    polygon(c, 0x1f565b, {{235,6},{250,4},{242,14}});
    polygon(c, 0x129187, {{217,22},{222,18},{224,25}});
}

// Twelve machined bevels. Bake the lighting once, draw only the indicator
// and the scale when an encoder moves.
void cap(cairo_t* c)
{
    constexpr unsigned bevel[] = {0xaebdc1,0x68757c,0x424e57,0x273039,0x212b32,0x3a444c,
                                  0x627079,0x45535a,0x34434c,0x64727e,0xa5b8c0,0xd9e7eb};
    constexpr unsigned face[] = {0x43515c,0x3b4953,0x35414b,0x293641,0x202a32,0x1c242c,
                                 0x222c34,0x28343c,0x303b44,0x43515c,0x51616c,0x4d5d68};
    for (int i = 0; i < 12; ++i)
    {
        auto p = [](int k, double r) {
            const double theta = (k - 3.5) * pi / 6;
            return Point{21 + r * std::cos(theta), 21 + r * std::sin(theta)};
        };
        polygon(c, bevel[i], {p(i,20),p(i+1,20),p(i+1,16),p(i,16)});
        polygon(c, face[i], {p(i,16),p(i+1,16),{20,17}});
    }
}

template<int H, int W> bool render(uint32_t (&image)[H][W], void (*draw)(cairo_t*), const char* png = nullptr)
{
    auto* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W * scale, H * scale);
    auto* c = cairo_create(surface);
    cairo_scale(c, scale, scale);
    cairo_set_source_rgb(c, 8./255, 12./255, 16./255);
    cairo_paint(c);
    draw(c);
    cairo_surface_flush(surface);
    const bool ok = cairo_status(c) == CAIRO_STATUS_SUCCESS &&
                    (!png || cairo_surface_write_to_png(surface, png) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(c);
    if (ok)
    {
        auto* src = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(surface));
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                unsigned r = 0, g = 0, b = 0;
                for (int j = 0; j < scale; ++j)
                    for (int i = 0; i < scale; ++i)
                    {
                        const auto p = src[(y * scale + j) * W * scale + x * scale + i];
                        r += (p >> 16) & 255;
                        g += (p >> 8) & 255;
                        b += p & 255;
                    }
                constexpr int samples = scale * scale;
                image[y][x] = 0xff000000 | (r / samples << 16) | (g / samples << 8) | (b / samples);
            }
    }
    cairo_surface_destroy(surface);
    return ok;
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

    uint32_t native[height][width], knob[42][42];
    if (!render(native, [](cairo_t* c) { logo(c); ribbon(c); }, argc > 2 ? argv[2] : nullptr) ||
        !render(knob, cap))
        return 1;
    if (argc > 1)
    {
        auto* preview = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(native),
                                                          CAIRO_FORMAT_ARGB32, width, height, width * 4);
        if (cairo_surface_write_to_png(preview, argv[1]) != CAIRO_STATUS_SUCCESS)
            return 1;
        cairo_surface_destroy(preview);
    }
    std::puts("// SPDX-License-Identifier: MIT\n// Generated by tools/bake-panel-art.cpp. RGB565.\n"
              "#pragma once\n#include <cstdint>\nnamespace kerf\n{");
    emit("masthead", native);
    emit("dialCap", knob);
    std::puts("} // namespace kerf");
}
