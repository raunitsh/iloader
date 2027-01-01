#pragma once

#include "rt/types.h"
#include "rt/vec.h"

namespace ui
{

struct Rect
{
    f32 x;
    f32 y;
    f32 w;
    f32 h;

    bool Contains (f32 px, f32 py) const;
    Rect Inset (f32 amount) const;
    Rect Inset (f32 dx, f32 dy) const;
};

Rect MakeRect (f32 x, f32 y, f32 w, f32 h);

// 0xAARRGGBB, not premultiplied.
typedef u32 Color;

Color WithAlpha (Color color, f32 alpha);
Color Mix (Color a, Color b, f32 t);

// Draws into a premultiplied ARGB8888 buffer. Coordinates are logical; scale maps them to
// pixels. Everything is clipped to the current clip rectangle.
struct Canvas
{
    u32 *         pixels;
    i32           width;        // In pixels.
    i32           height;
    i32           stride;        // In pixels.
    f32           scale;
    rt::Vec<Rect> clips;        // In pixels.

    Canvas ();

    void Begin (u32 * buffer, i32 buffer_width, i32 buffer_height, f32 pixel_scale);
    void PushClip (Rect logical);
    void PopClip ();

    void Clear (Color color);
    void FillRect (Rect logical, Color color);
    void FillRoundedRect (Rect logical, f32 radius, Color color);
    void StrokeRoundedRect (Rect logical, f32 radius, f32 thickness, Color color);
    void FillCircle (f32 cx, f32 cy, f32 radius, Color color);
    void Line (f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, Color color);
    // Blends an 8-bit coverage mask at pixel position (px, py).
    void BlendMask (i32 px, i32 py, const u8 * mask, i32 mask_width, i32 mask_height, Color color);

    Rect CurrentClip () const;
    void BlendPixel (i32 x, i32 y, Color color, f32 coverage);
};

}        // namespace ui
