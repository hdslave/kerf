// SPDX-License-Identifier: MIT
//
// Drawing into the host's canvas: 32-bit 0xAARRGGBB pixels, rows `stride` pixels apart (SPEC 9, The plug-in's
// screen). Every call is clipped, first to the canvas and then to the clip rectangle, so a panel drawn with its own
// rectangle as the clip never touches a pixel outside it. That is what makes the dirty rectangles of version 2 honest.
#pragma once

#include <cstdint>

namespace kerf
{

struct Rect
{
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    Rect intersect(const Rect& o) const;
    Rect unite(const Rect& o) const;
};

class Canvas
{
  public:
    Canvas(uint32_t* pixels, int width, int height, int stride);
    int width() const { return w_; }
    int height() const { return h_; }
    void setClip(const Rect& r) { clip_ = r.intersect({0, 0, w_, h_}); }

    void fill(const Rect& r, uint32_t argb);
    void blit565(int x, int y, const uint16_t* row, int width);
    void outline(const Rect& r, uint32_t argb, int thickness = 2);
    void line(int x0, int y0, int x1, int y1, uint32_t argb);
    void disc(int cx, int cy, int radius, uint32_t argb);
    enum Face { Label, Value, Display };
    // Coordinates start at the cap line. Display is a digits-only face.
    int text(int x, int y, const char* s, Face face, uint32_t argb, int tracking = 0);
    static int textWidth(const char* s, Face face, int tracking = 0);

  private:
    void pixel(int x, int y, uint32_t rgb, unsigned alpha);
    uint32_t* px_;
    int w_, h_, stride_;
    Rect clip_;
};

} // namespace kerf
