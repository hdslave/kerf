// SPDX-License-Identifier: MIT
//
// Drawing into the host's canvas: 32-bit 0xAARRGGBB pixels, rows `stride` pixels apart (SPEC 9, The plug-in's
// screen). Every call is clipped, first to the canvas and then to the clip rectangle, so a panel drawn with its own
// rectangle as the clip never touches a pixel outside it. That is what makes the dirty rectangles of version 2 honest.
//
// Edges are antialiased. Gradients are dithered for the unit's 5:6:5 panel, by position, so that painting a part again
// gives the pixels of a whole repaint.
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
    Rect inset(int n) const { return {x + n, y + n, w - 2 * n, h - 2 * n}; }
};

// The most columns a curve may have.
constexpr int kMaxTrace = 800;

class Canvas
{
  public:
    Canvas(uint32_t* pixels, int width, int height, int stride);
    int width() const { return w_; }
    int height() const { return h_; }
    const Rect& clip() const { return clip_; }
    void setClip(const Rect& r) { clip_ = r.intersect({0, 0, w_, h_}); }

    void fill(const Rect& r, uint32_t argb, unsigned alpha = 256);
    // Nothing: the host's own page shows here.
    void clear(const Rect& r) { fill(r, 0); }
    // The ground of a cell, from its top edge to the bottom, with faint contour lines. The page shows around its corners,
    // and whatever is drawn later keeps to the part that the cell covers.
    void cell(const Rect& r, int radius, uint32_t top, uint32_t bottom, int contours = 0);
    // Opaque or translucent, with a vertical gradient.
    void round(const Rect& r, int radius, uint32_t top, uint32_t bottom, unsigned alpha = 256);
    // A one-pixel border.
    void rim(const Rect& r, int radius, uint32_t argb);
    // A dot, or a line with round ends: every point within `radius` of the segment.
    void stroke(float x0, float y0, float x1, float y1, float radius, uint32_t argb, unsigned alpha = 256);
    void dot(float x, float y, float radius, uint32_t argb, unsigned alpha = 256)
    {
        stroke(x, y, x, y, radius, argb, alpha);
    }
    // A line through one height per column. With a horizon, one per column too, it is hidden wherever something nearer
    // is already higher.
    void curve(int x, const float* y, int n, float half, uint32_t argb, unsigned alpha = 256, int16_t* horizon = nullptr);
    // Light from that line down to `bottom`, from one colour to another across the columns.
    void under(int x, const float* y, int n, int top, int bottom, uint32_t left, uint32_t right, unsigned alpha);
    // `coverage` holds two 4-bit values a byte.
    void image(int x, int y, const uint16_t* rgb565, const uint8_t* coverage, int width, int height);

    enum Face { Small, Label };
    // Coordinates start at the cap line.
    int text(int x, int y, const char* s, Face face, uint32_t argb);
    // Where the first letter begins and the last one ends, from the `x` of the text.
    struct Ink { int from, to; };
    static Ink ink(const char* s, Face face);

  private:
    void contour(const Rect& a, int ink); // adds the lines to a ground
    uint32_t* at(int x, int y) { return px_ + y * stride_ + x; }
    uint32_t* px_;
    int w_, h_, stride_;
    Rect clip_;
};

} // namespace kerf
