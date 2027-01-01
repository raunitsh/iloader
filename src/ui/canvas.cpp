#include "ui/canvas.h"

#include <math.h>

namespace ui
{

Rect
MakeRect (f32 x, f32 y, f32 w, f32 h)
{
    Rect rect;

    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;
    return rect;
}

bool
Rect::Contains (f32 px, f32 py) const
{
    return px >= x && py >= y && px < x + w && py < y + h;
}

Rect
Rect::Inset (f32 amount) const
{
    return MakeRect (x + amount, y + amount, w - 2 * amount, h - 2 * amount);
}

Rect
Rect::Inset (f32 dx, f32 dy) const
{
    return MakeRect (x + dx, y + dy, w - 2 * dx, h - 2 * dy);
}

Color
WithAlpha (Color color, f32 alpha)
{
    u32 a;

    a = (u32) ((f32) (color >> 24) * alpha + 0.5f);
    return (a << 24) | (color & 0x00FFFFFF);
}

Color
Mix (Color a, Color b, f32 t)
{
    u32 result;
    i32 shift;
    f32 x;
    f32 y;

    result = 0;
    for (shift = 0; shift < 32; shift += 8)
    {
        x = (f32) ((a >> shift) & 0xFF);
        y = (f32) ((b >> shift) & 0xFF);
        result |= ((u32) (x + (y - x) * t + 0.5f) & 0xFF) << shift;
    }
    return result;
}

Canvas::Canvas () :
    pixels (nullptr), width (0), height (0), stride (0), scale (1.0f), clips ()
{
}

void
Canvas::Begin (u32 * buffer, i32 buffer_width, i32 buffer_height, f32 pixel_scale)
{
    pixels = buffer;
    width  = buffer_width;
    height = buffer_height;
    stride = buffer_width;
    scale  = pixel_scale;
    clips.Clear ();
    clips.Push (MakeRect (0, 0, (f32) width, (f32) height));
}

Rect
Canvas::CurrentClip () const
{
    return clips.Last ();
}

void
Canvas::PushClip (Rect logical)
{
    Rect current;
    Rect next;
    f32  right;
    f32  bottom;

    current = clips.Last ();
    next    = MakeRect (floorf (logical.x * scale), floorf (logical.y * scale), 0, 0);
    right   = ceilf ((logical.x + logical.w) * scale);
    bottom  = ceilf ((logical.y + logical.h) * scale);
    if (next.x < current.x)
    {
        next.x = current.x;
    }
    if (next.y < current.y)
    {
        next.y = current.y;
    }
    if (right > current.x + current.w)
    {
        right = current.x + current.w;
    }
    if (bottom > current.y + current.h)
    {
        bottom = current.y + current.h;
    }
    next.w = right > next.x ? right - next.x : 0;
    next.h = bottom > next.y ? bottom - next.y : 0;
    clips.Push (next);
}

void
Canvas::PopClip ()
{
    if (clips.Size () > 1)
    {
        clips.Pop ();
    }
}

static u32
Premultiply (Color color, f32 coverage)
{
    f32 alpha;
    u32 a;
    u32 r;
    u32 g;
    u32 b;

    alpha = (f32) (color >> 24) / 255.0f * coverage;
    a     = (u32) (alpha * 255.0f + 0.5f);
    r     = (u32) ((f32) ((color >> 16) & 0xFF) * alpha + 0.5f);
    g     = (u32) ((f32) ((color >> 8) & 0xFF) * alpha + 0.5f);
    b     = (u32) ((f32) (color & 0xFF) * alpha + 0.5f);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static inline u32
Over (u32 destination, u32 source)
{
    u32 inverse;
    u32 rb;
    u32 ag;

    inverse = 255 - (source >> 24);
    if (inverse == 0)
    {
        return source;
    }
    // Two channels at a time; (x * a + 128) * 257 >> 16 is x * a / 255 rounded.
    rb = (destination & 0x00FF00FFu) * inverse + 0x00800080u;
    rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    ag = ((destination >> 8) & 0x00FF00FFu) * inverse + 0x00800080u;
    ag = (ag + ((ag >> 8) & 0x00FF00FFu)) & 0xFF00FF00u;
    return source + rb + ag;
}

// Scales a premultiplied colour by a8 / 256 (a8 in 0..256), two channels at a time.
static inline u32
ScalePremultiplied (u32 premultiplied, u32 a8)
{
    u32 rb;
    u32 ag;

    rb = (((premultiplied & 0x00FF00FFu) * a8) >> 8) & 0x00FF00FFu;
    ag = (((premultiplied >> 8) & 0x00FF00FFu) * a8) & 0xFF00FF00u;
    return rb | ag;
}

// Blends premultiplied source into *pixel with fractional coverage (clamped to 0..1).
static inline void
Plot (u32 * pixel, u32 premultiplied, f32 coverage)
{
    u32 a8;

    if (coverage <= 0.0f)
    {
        return;
    }
    a8     = coverage >= 1.0f ? 256u : (u32) (coverage * 256.0f + 0.5f);
    *pixel = Over (*pixel, a8 == 256u ? premultiplied : ScalePremultiplied (premultiplied, a8));
}

void
Canvas::BlendPixel (i32 x, i32 y, Color color, f32 coverage)
{
    Rect clip;

    clip = clips.Last ();
    if ((f32) x < clip.x || (f32) y < clip.y || (f32) x >= clip.x + clip.w || (f32) y >= clip.y + clip.h || coverage <= 0.0f)
    {
        return;
    }
    if (coverage > 1.0f)
    {
        coverage = 1.0f;
    }
    pixels[y * stride + x] = Over (pixels[y * stride + x], Premultiply (color, coverage));
}

void
Canvas::Clear (Color color)
{
    i32 i;
    u32 value;

    value = Premultiply (color, 1.0f);
    for (i = 0; i < width * height; i++)
    {
        pixels[i] = value;
    }
}

// Fills with fractional edge coverage so rectangles at non-integer scales stay crisp.
void
Canvas::FillRect (Rect logical, Color color)
{
    f32  x0;
    f32  y0;
    f32  x1;
    f32  y1;
    i32  px;
    i32  py;
    f32  cover_x;
    f32  cover_y;
    Rect clip;
    u32  solid;
    i32  left;
    i32  right;
    i32  top;
    i32  bottom;

    clip = clips.Last ();
    x0   = fmaxf (logical.x * scale, clip.x);
    y0   = fmaxf (logical.y * scale, clip.y);
    x1   = fminf ((logical.x + logical.w) * scale, clip.x + clip.w);
    y1   = fminf ((logical.y + logical.h) * scale, clip.y + clip.h);
    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }
    solid  = Premultiply (color, 1.0f);
    left   = (i32) floorf (x0);
    right  = (i32) ceilf (x1);
    top    = (i32) floorf (y0);
    bottom = (i32) ceilf (y1);
    for (py = top; py < bottom; py++)
    {
        cover_y = fminf ((f32) (py + 1), y1) - fmaxf ((f32) py, y0);
        for (px = left; px < right; px++)
        {
            cover_x = fminf ((f32) (px + 1), x1) - fmaxf ((f32) px, x0);
            if (cover_x >= 1.0f && cover_y >= 1.0f && (solid >> 24) == 255)
            {
                pixels[py * stride + px] = solid;
            }
            else
            {
                Plot (&pixels[py * stride + px], solid, cover_x * cover_y);
            }
        }
    }
}

// Signed distance to a rounded rectangle centred at the origin with half extents (hx, hy).
static f32
RoundedRectDistance (f32 px, f32 py, f32 hx, f32 hy, f32 radius)
{
    f32 qx;
    f32 qy;
    f32 outside;
    f32 inside;

    qx      = fabsf (px) - hx + radius;
    qy      = fabsf (py) - hy + radius;
    outside = sqrtf (fmaxf (qx, 0.0f) * fmaxf (qx, 0.0f) + fmaxf (qy, 0.0f) * fmaxf (qy, 0.0f));
    inside  = fminf (fmaxf (qx, qy), 0.0f);
    return outside + inside - radius;
}

void
Canvas::FillRoundedRect (Rect logical, f32 radius, Color color)
{
    f32  cx;
    f32  cy;
    f32  hx;
    f32  hy;
    f32  r;
    i32  px;
    i32  py;
    i32  left;
    i32  right;
    i32  top;
    i32  bottom;
    f32  distance;
    Rect clip;
    f32  x0;
    f32  x1;
    i32  span_left;
    i32  span_right;
    u32  solid;
    bool opaque;
    f32  cover_y;

    if (radius <= 0.5f)
    {
        FillRect (logical, color);
        return;
    }
    clip   = clips.Last ();
    cx     = (logical.x + logical.w * 0.5f) * scale;
    cy     = (logical.y + logical.h * 0.5f) * scale;
    hx     = logical.w * 0.5f * scale;
    hy     = logical.h * 0.5f * scale;
    r      = fminf (radius * scale, fminf (hx, hy));
    left   = (i32) fmaxf (floorf (cx - hx), clip.x);
    right  = (i32) fminf (ceilf (cx + hx), clip.x + clip.w);
    top    = (i32) fmaxf (floorf (cy - hy), clip.y);
    bottom = (i32) fminf (ceilf (cy + hy), clip.y + clip.h);
    x0     = cx - hx;
    x1     = cx + hx;
    solid  = Premultiply (color, 1.0f);
    opaque = (solid >> 24) == 255;
    for (py = top; py < bottom; py++)
    {
        if (fabsf ((f32) py + 0.5f - cy) < hy - r - 1.0f)
        {
            // Straight section: like FillRect, with fractional coverage only at the two edges.
            cover_y    = fminf ((f32) (py + 1), cy + hy) - fmaxf ((f32) py, cy - hy);
            span_left  = (i32) ceilf (x0);
            span_right = (i32) floorf (x1);
            for (px = left; px < right; px++)
            {
                if (px >= span_left && px < span_right)
                {
                    if (opaque && cover_y >= 1.0f)
                    {
                        pixels[py * stride + px] = solid;
                    }
                    else
                    {
                        Plot (&pixels[py * stride + px], solid, cover_y);
                    }
                    continue;
                }
                Plot (&pixels[py * stride + px], solid, (fminf ((f32) (px + 1), x1) - fmaxf ((f32) px, x0)) * cover_y);
            }
            continue;
        }
        for (px = left; px < right; px++)
        {
            // Between the corners the edge is straight: distance is just the vertical one.
            if (fabsf ((f32) px + 0.5f - cx) < hx - r)
            {
                distance = fabsf ((f32) py + 0.5f - cy) - hy;
            }
            else
            {
                distance = RoundedRectDistance ((f32) px + 0.5f - cx, (f32) py + 0.5f - cy, hx, hy, r);
            }
            Plot (&pixels[py * stride + px], solid, 0.5f - distance);
        }
    }
}

void
Canvas::StrokeRoundedRect (Rect logical, f32 radius, f32 thickness, Color color)
{
    f32  cx;
    f32  cy;
    f32  hx;
    f32  hy;
    f32  r;
    f32  t;
    i32  px;
    i32  py;
    i32  left;
    i32  right;
    i32  top;
    i32  bottom;
    f32  distance;
    f32  coverage;
    Rect clip;
    u32  solid;
    i32  inner_left;
    i32  inner_right;
    bool straight;

    clip        = clips.Last ();
    solid       = Premultiply (color, 1.0f);
    cx          = (logical.x + logical.w * 0.5f) * scale;
    cy          = (logical.y + logical.h * 0.5f) * scale;
    hx          = logical.w * 0.5f * scale;
    hy          = logical.h * 0.5f * scale;
    r           = fminf (fmaxf (radius * scale, 0.0f), fminf (hx, hy));
    t           = fmaxf (thickness * scale, 1.0f);
    left        = (i32) fmaxf (floorf (cx - hx - 1), clip.x);
    right       = (i32) fminf (ceilf (cx + hx + 1), clip.x + clip.w);
    top         = (i32) fmaxf (floorf (cy - hy - 1), clip.y);
    bottom      = (i32) fminf (ceilf (cy + hy + 1), clip.y + clip.h);
    inner_left  = (i32) floorf (cx - hx + t + 1);
    inner_right = (i32) ceilf (cx + hx - t - 1);
    for (py = top; py < bottom; py++)
    {
        // Away from the corners and the top/bottom edges, only the left and right bands matter.
        straight = fabsf ((f32) py + 0.5f - cy) < hy - fmaxf (r, t) - 1.5f;
        for (px = left; px < right; px++)
        {
            if (straight && px > inner_left && px < inner_right)
            {
                px = inner_right;
            }
            if (fabsf ((f32) px + 0.5f - cx) < hx - r)
            {
                distance = fabsf ((f32) py + 0.5f - cy) - hy;
            }
            else if (fabsf ((f32) py + 0.5f - cy) < hy - r)
            {
                distance = fabsf ((f32) px + 0.5f - cx) - hx;
            }
            else
            {
                distance = RoundedRectDistance ((f32) px + 0.5f - cx, (f32) py + 0.5f - cy, hx, hy, r);
            }
            // Inside band [-t, 0] of the shape boundary.
            coverage = fminf (0.5f - distance, distance + t + 0.5f);
            Plot (&pixels[py * stride + px], solid, coverage);
        }
    }
}

void
Canvas::FillCircle (f32 cx, f32 cy, f32 radius, Color color)
{
    FillRoundedRect (MakeRect (cx - radius, cy - radius, radius * 2, radius * 2), radius, color);
}

void
Canvas::Line (f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness, Color color)
{
    f32  ax;
    f32  ay;
    f32  bx;
    f32  by;
    f32  dx;
    f32  dy;
    f32  length_squared;
    f32  half;
    i32  px;
    i32  py;
    i32  left;
    i32  right;
    i32  top;
    i32  bottom;
    f32  t;
    f32  qx;
    f32  qy;
    f32  distance;
    Rect clip;
    u32  solid;

    clip           = clips.Last ();
    solid          = Premultiply (color, 1.0f);
    ax             = x0 * scale;
    ay             = y0 * scale;
    bx             = x1 * scale;
    by             = y1 * scale;
    dx             = bx - ax;
    dy             = by - ay;
    length_squared = dx * dx + dy * dy;
    half           = fmaxf (thickness * scale, 1.0f) * 0.5f;
    left           = (i32) fmaxf (floorf (fminf (ax, bx) - half - 1), clip.x);
    right          = (i32) fminf (ceilf (fmaxf (ax, bx) + half + 1), clip.x + clip.w);
    top            = (i32) fmaxf (floorf (fminf (ay, by) - half - 1), clip.y);
    bottom         = (i32) fminf (ceilf (fmaxf (ay, by) + half + 1), clip.y + clip.h);
    for (py = top; py < bottom; py++)
    {
        for (px = left; px < right; px++)
        {
            qx       = (f32) px + 0.5f - ax;
            qy       = (f32) py + 0.5f - ay;
            t        = length_squared > 0 ? fminf (fmaxf ((qx * dx + qy * dy) / length_squared, 0.0f), 1.0f) : 0.0f;
            qx       = qx - dx * t;
            qy       = qy - dy * t;
            distance = sqrtf (qx * qx + qy * qy) - half;
            Plot (&pixels[py * stride + px], solid, 0.5f - distance);
        }
    }
}

void
Canvas::BlendMask (i32 px, i32 py, const u8 * mask, i32 mask_width, i32 mask_height, Color color)
{
    i32  x;
    i32  y;
    Rect clip;
    u32  solid;
    i32  left;
    i32  right;
    i32  top;
    i32  bottom;
    u8   value;

    clip   = clips.Last ();
    solid  = Premultiply (color, 1.0f);
    left   = px > (i32) clip.x ? px : (i32) clip.x;
    top    = py > (i32) clip.y ? py : (i32) clip.y;
    right  = px + mask_width < (i32) (clip.x + clip.w) ? px + mask_width : (i32) (clip.x + clip.w);
    bottom = py + mask_height < (i32) (clip.y + clip.h) ? py + mask_height : (i32) (clip.y + clip.h);
    for (y = top; y < bottom; y++)
    {
        for (x = left; x < right; x++)
        {
            value = mask[(y - py) * mask_width + (x - px)];
            if (value != 0)
            {
                pixels[y * stride + x] = Over (pixels[y * stride + x], ScalePremultiplied (solid, (u32) value + ((u32) value >> 7)));
            }
        }
    }
}

}        // namespace ui
