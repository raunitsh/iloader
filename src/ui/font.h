#pragma once

#include "rt/bytes.h"
#include "rt/result.h"
#include "rt/str.h"
#include "ui/canvas.h"

namespace ui
{

struct GlyphBitmap
{
    u64       key;         // glyph id | pixel size << 32
    i32       left;        // Offset from the pen position to the bitmap's left edge, in pixels.
    i32       top;         // Offset from the baseline up to the bitmap's top edge.
    i32       width;
    i32       height;
    rt::Bytes coverage;
};

// A TrueType (glyf-outline) font: cmap lookup, horizontal metrics and an anti-aliased
// rasterizer with a glyph cache.
struct Font
{
    rt::Bytes            data;
    u32                  glyf;
    u32                  loca;
    u32                  hmtx;
    u32                  cmap_subtable;
    u16                  cmap_format;
    u16                  units_per_em;
    i16                  ascender;
    i16                  descender;
    i16                  line_gap;
    u16                  long_metrics;
    u16                  glyph_count;
    bool                 long_loca;
    rt::Vec<GlyphBitmap> cache;
    rt::Vec<i32>         cache_index;
    u32                  ascii_glyphs[128];        // Codepoint -> glyph for ASCII, filled at load.        // Open-addressed hash of cache positions (-1 = empty).

    Font ();

    rt::Status Load (rt::StrView path);

    u32 GlyphIndex (u32 codepoint) const;
    u32 LookupGlyph (u32 codepoint) const;        // cmap search, uncached.
    f32 Advance (u32 glyph, f32 pixel_size) const;
    f32 Ascent (f32 pixel_size) const;
    f32 Descent (f32 pixel_size) const;        // Positive, below the baseline.
    f32 LineHeight (f32 pixel_size) const;

    const GlyphBitmap * Glyph (u32 glyph, u32 pixel_size);
    bool                GlyphRange (u32 glyph, u32 * offset, u32 * length) const;
};

// Decodes one UTF-8 sequence at text[*i], advancing i. Invalid bytes decode as U+FFFD.
u32 NextCodepoint (rt::StrView text, usize * i);

// Text drawing and measuring in logical units (sizes are logical pixels).
f32  MeasureText (Font * font, rt::StrView text, f32 size, f32 scale);
void DrawText (Canvas * canvas, Font * font, rt::StrView text, f32 x, f32 baseline, f32 size, Color color);
// Byte offset of the character boundary closest to x (logical units from the text start).
usize HitTestText (Font * font, rt::StrView text, f32 size, f32 scale, f32 x);

// Finds a usable system font: regular, medium or bold.
rt::String FindSystemFont (rt::StrView weight);

}        // namespace ui
