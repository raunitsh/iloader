#include "ui/font.h"
#include "rt/bytes.h"
#include "rt/file.h"

#include <math.h>
#include <string.h>

namespace ui
{

static const i32   MaxCompositeDepth = 8;
static const usize CacheSlots        = 4096;

struct Point
{
    f32 x;
    f32 y;
};

static u16
U16 (const rt::Bytes & data, u32 offset)
{
    return offset + 2 <= data.Size () ? rt::ReadU16Be (data.Data () + offset) : 0;
}

static i16
I16 (const rt::Bytes & data, u32 offset)
{
    return (i16) U16 (data, offset);
}

static u32
U32 (const rt::Bytes & data, u32 offset)
{
    return offset + 4 <= data.Size () ? rt::ReadU32Be (data.Data () + offset) : 0;
}

Font::Font () :
    data (), glyf (0), loca (0), hmtx (0), cmap_subtable (0), cmap_format (0), units_per_em (1000), ascender (0), descender (0), line_gap (0), long_metrics (0), glyph_count (0), long_loca (false), cache (), cache_index (), ascii_glyphs ()
{
}

rt::Status
Font::Load (rt::StrView path)
{
    rt::Result<rt::Bytes> file;
    u16                   tables;
    u16                   i;
    u32                   record;
    u32                   tag;
    u32                   offset;
    u32                   head;
    u32                   hhea;
    u32                   maxp;
    u32                   cmap;
    u16                   subtables;
    u16                   platform;
    u16                   encoding;
    u32                   subtable;
    u16                   format;
    i32                   best;
    i32                   rank;

    file = rt::ReadFile (path);
    if (file.Failed ())
    {
        return rt::Status::Fail (file.error);
    }
    data   = rt::Move (file.value);
    tables = U16 (data, 4);
    head   = 0;
    hhea   = 0;
    maxp   = 0;
    cmap   = 0;
    for (i = 0; i < tables; i++)
    {
        record = 12 + (u32) i * 16;
        tag    = U32 (data, record);
        offset = U32 (data, record + 8);
        if (offset >= data.Size ())
        {
            continue;
        }
        if (tag == 0x68656164)        // head
        {
            head = offset;
        }
        else if (tag == 0x68686561)        // hhea
        {
            hhea = offset;
        }
        else if (tag == 0x6D617870)        // maxp
        {
            maxp = offset;
        }
        else if (tag == 0x636D6170)        // cmap
        {
            cmap = offset;
        }
        else if (tag == 0x676C7966)        // glyf
        {
            glyf = offset;
        }
        else if (tag == 0x6C6F6361)        // loca
        {
            loca = offset;
        }
        else if (tag == 0x686D7478)        // hmtx
        {
            hmtx = offset;
        }
    }
    if (head == 0 || hhea == 0 || maxp == 0 || cmap == 0 || glyf == 0 || loca == 0 || hmtx == 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Parse, "not a TrueType (glyf) font"));
    }
    units_per_em = U16 (data, head + 18);
    long_loca    = I16 (data, head + 50) != 0;
    ascender     = I16 (data, hhea + 4);
    descender    = I16 (data, hhea + 6);
    line_gap     = I16 (data, hhea + 8);
    long_metrics = U16 (data, hhea + 34);
    glyph_count  = U16 (data, maxp + 4);
    if (units_per_em == 0)
    {
        units_per_em = 1000;
    }

    // Prefer a full-Unicode table (format 12), then the BMP table (format 4).
    subtables = U16 (data, cmap + 2);
    best      = -1;
    for (i = 0; i < subtables; i++)
    {
        platform = U16 (data, cmap + 4 + (u32) i * 8);
        encoding = U16 (data, cmap + 6 + (u32) i * 8);
        subtable = cmap + U32 (data, cmap + 8 + (u32) i * 8);
        format   = U16 (data, subtable);
        rank     = -1;
        if (format == 12 && ((platform == 3 && encoding == 10) || platform == 0))
        {
            rank = 2;
        }
        else if (format == 4 && ((platform == 3 && encoding == 1) || platform == 0))
        {
            rank = 1;
        }
        if (rank > best)
        {
            best          = rank;
            cmap_subtable = subtable;
            cmap_format   = format;
        }
    }
    if (best < 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Parse, "font has no Unicode cmap"));
    }
    cache_index.Resize (CacheSlots);
    for (i = 0; i < CacheSlots; i++)
    {
        cache_index[i] = -1;
    }
    for (i = 0; i < 128; i++)
    {
        ascii_glyphs[i] = LookupGlyph (i);
    }
    return rt::Status::Ok ();
}

u32
Font::GlyphIndex (u32 codepoint) const
{
    return codepoint < 128 ? ascii_glyphs[codepoint] : LookupGlyph (codepoint);
}

u32
Font::LookupGlyph (u32 codepoint) const
{
    u32 groups;
    u32 low;
    u32 high;
    u32 middle;
    u32 start;
    u32 end;
    u16 segments;
    u32 ends;
    u32 starts;
    u32 deltas;
    u32 offsets;
    u16 segment;
    u16 range_offset;
    u32 glyph_address;
    u16 glyph;

    if (cmap_format == 12)
    {
        groups = U32 (data, cmap_subtable + 12);
        low    = 0;
        high   = groups;
        while (low < high)
        {
            middle = (low + high) / 2;
            start  = U32 (data, cmap_subtable + 16 + middle * 12);
            end    = U32 (data, cmap_subtable + 20 + middle * 12);
            if (codepoint < start)
            {
                high = middle;
            }
            else if (codepoint > end)
            {
                low = middle + 1;
            }
            else
            {
                return U32 (data, cmap_subtable + 24 + middle * 12) + (codepoint - start);
            }
        }
        return 0;
    }
    if (codepoint > 0xFFFF)
    {
        return 0;
    }
    segments = (u16) (U16 (data, cmap_subtable + 6) / 2);
    ends     = cmap_subtable + 14;
    starts   = ends + (u32) segments * 2 + 2;
    deltas   = starts + (u32) segments * 2;
    offsets  = deltas + (u32) segments * 2;
    for (segment = 0; segment < segments; segment++)
    {
        if (codepoint > U16 (data, ends + (u32) segment * 2))
        {
            continue;
        }
        if (codepoint < U16 (data, starts + (u32) segment * 2))
        {
            return 0;
        }
        range_offset = U16 (data, offsets + (u32) segment * 2);
        if (range_offset == 0)
        {
            return (u16) (codepoint + (u32) U16 (data, deltas + (u32) segment * 2));
        }
        glyph_address = offsets + (u32) segment * 2 + range_offset + (codepoint - U16 (data, starts + (u32) segment * 2)) * 2;
        glyph         = U16 (data, glyph_address);
        return glyph == 0 ? 0 : (u16) (glyph + U16 (data, deltas + (u32) segment * 2));
    }
    return 0;
}

f32
Font::Advance (u32 glyph, f32 pixel_size) const
{
    u16 advance;

    if (long_metrics == 0)
    {
        return 0;
    }
    advance = glyph < long_metrics ? U16 (data, hmtx + glyph * 4) : U16 (data, hmtx + (u32) (long_metrics - 1) * 4);
    return (f32) advance * pixel_size / (f32) units_per_em;
}

f32
Font::Ascent (f32 pixel_size) const
{
    return (f32) ascender * pixel_size / (f32) units_per_em;
}

f32
Font::Descent (f32 pixel_size) const
{
    return (f32) -descender * pixel_size / (f32) units_per_em;
}

f32
Font::LineHeight (f32 pixel_size) const
{
    return (f32) (ascender - descender + line_gap) * pixel_size / (f32) units_per_em;
}

bool
Font::GlyphRange (u32 glyph, u32 * offset, u32 * length) const
{
    u32 start;
    u32 end;

    if (glyph >= glyph_count)
    {
        return false;
    }
    if (long_loca)
    {
        start = U32 (data, loca + glyph * 4);
        end   = U32 (data, loca + glyph * 4 + 4);
    }
    else
    {
        start = (u32) U16 (data, loca + glyph * 2) * 2;
        end   = (u32) U16 (data, loca + glyph * 2 + 2) * 2;
    }
    if (end < start || glyf + end > data.Size ())
    {
        return false;
    }
    *offset = glyf + start;
    *length = end - start;
    return true;
}

// --- Outlines

struct Affine
{
    f32 a;
    f32 b;
    f32 c;
    f32 d;
    f32 e;
    f32 f;
};

struct Outline
{
    rt::Vec<Point> lines;        // Pairs of points: segment start, segment end.
};

static Point
Apply (const Affine & m, f32 x, f32 y)
{
    Point p;

    p.x = m.a * x + m.c * y + m.e;
    p.y = m.b * x + m.d * y + m.f;
    return p;
}

static void
AddLine (Outline * outline, Point a, Point b)
{
    outline->lines.Push (a);
    outline->lines.Push (b);
}

static void
AddQuadratic (Outline * outline, Point a, Point control, Point b, f32 tolerance)
{
    f32   dx;
    f32   dy;
    f32   error;
    i32   steps;
    i32   i;
    f32   t;
    Point previous;
    Point next;

    // Enough segments that the flattened curve stays within about a tenth of a pixel.
    dx       = a.x - 2 * control.x + b.x;
    dy       = a.y - 2 * control.y + b.y;
    error    = sqrtf (dx * dx + dy * dy);
    steps    = (i32) ceilf (sqrtf (error / tolerance));
    steps    = steps < 1 ? 1 : (steps > 32 ? 32 : steps);
    previous = a;
    for (i = 1; i <= steps; i++)
    {
        t      = (f32) i / (f32) steps;
        next.x = (1 - t) * (1 - t) * a.x + 2 * (1 - t) * t * control.x + t * t * b.x;
        next.y = (1 - t) * (1 - t) * a.y + 2 * (1 - t) * t * control.y + t * t * b.y;
        AddLine (outline, previous, next);
        previous = next;
    }
}

static bool BuildOutline (const Font & font, u32 glyph, const Affine & transform, Outline * outline, i32 depth);

static bool
BuildSimple (const Font & font, u32 offset, u32 length, i16 contours, const Affine & transform, Outline * outline)
{
    const rt::Bytes & data = font.data;
    rt::Vec<u16>      ends;
    rt::Vec<u8>       flags;
    rt::Vec<Point>    points;
    u32               cursor;
    u32               limit;
    u16               count;
    u16               instructions;
    i32               i;
    u8                flag;
    u8                repeat;
    i32               value;
    u16               start;
    u16               end;
    u16               k;
    Point             first;
    Point             previous;
    Point             current;
    Point             control;
    bool              have_control;
    bool              first_on;
    Point             start_point;

    limit  = offset + length;
    cursor = offset + 10;
    for (i = 0; i < contours; i++)
    {
        ends.Push (U16 (data, cursor));
        cursor += 2;
    }
    count        = contours > 0 ? (u16) (ends.Last () + 1) : 0;
    instructions = U16 (data, cursor);
    cursor += 2 + instructions;
    while ((i32) flags.Size () < count && cursor < limit)
    {
        flag = data[cursor];
        cursor++;
        flags.Push (flag);
        if ((flag & 8) != 0 && cursor < limit)
        {
            repeat = data[cursor];
            cursor++;
            while (repeat > 0 && (i32) flags.Size () < count)
            {
                flags.Push (flag);
                repeat--;
            }
        }
    }
    if ((i32) flags.Size () < count)
    {
        return false;
    }
    points.Resize (count);
    value = 0;
    for (i = 0; i < count; i++)
    {
        flag = flags[(usize) i];
        if ((flag & 2) != 0)
        {
            value += (flag & 16) != 0 ? data[cursor] : -(i32) data[cursor];
            cursor += 1;
        }
        else if ((flag & 16) == 0)
        {
            value += I16 (data, cursor);
            cursor += 2;
        }
        points[(usize) i].x = (f32) value;
    }
    value = 0;
    for (i = 0; i < count; i++)
    {
        flag = flags[(usize) i];
        if ((flag & 4) != 0)
        {
            value += (flag & 32) != 0 ? data[cursor] : -(i32) data[cursor];
            cursor += 1;
        }
        else if ((flag & 32) == 0)
        {
            value += I16 (data, cursor);
            cursor += 2;
        }
        points[(usize) i].y = (f32) value;
    }
    if (cursor > limit)
    {
        return false;
    }

    start = 0;
    for (i = 0; i < contours; i++)
    {
        end = ends[(usize) i];
        if (end < start || end >= count)
        {
            return false;
        }
        // Start from an on-curve point; if there is none, start midway between two controls.
        first_on = (flags[start] & 1) != 0;
        if (first_on)
        {
            start_point = Apply (transform, points[start].x, points[start].y);
        }
        else if ((flags[end] & 1) != 0)
        {
            start_point = Apply (transform, points[end].x, points[end].y);
        }
        else
        {
            start_point = Apply (transform, (points[start].x + points[end].x) * 0.5f, (points[start].y + points[end].y) * 0.5f);
        }
        first        = start_point;
        previous     = start_point;
        have_control = false;
        for (k = first_on ? (u16) (start + 1) : start; k <= end; k++)
        {
            current = Apply (transform, points[k].x, points[k].y);
            if ((flags[k] & 1) != 0)
            {
                if (have_control)
                {
                    AddQuadratic (outline, previous, control, current, 0.3f);
                }
                else
                {
                    AddLine (outline, previous, current);
                }
                previous     = current;
                have_control = false;
            }
            else
            {
                if (have_control)
                {
                    start_point.x = (control.x + current.x) * 0.5f;
                    start_point.y = (control.y + current.y) * 0.5f;
                    AddQuadratic (outline, previous, control, start_point, 0.3f);
                    previous = start_point;
                }
                control      = current;
                have_control = true;
            }
        }
        if (have_control)
        {
            AddQuadratic (outline, previous, control, first, 0.3f);
        }
        else
        {
            AddLine (outline, previous, first);
        }
        start = (u16) (end + 1);
    }
    return true;
}

static bool
BuildComposite (const Font & font, u32 offset, u32 length, const Affine & transform, Outline * outline, i32 depth)
{
    const rt::Bytes & data = font.data;
    u32               cursor;
    u16               flags;
    u16               component;
    f32               dx;
    f32               dy;
    Affine            local;
    Affine            combined;

    cursor = offset + 10;
    do
    {
        if (cursor + 4 > offset + length)
        {
            return false;
        }
        flags     = U16 (data, cursor);
        component = U16 (data, cursor + 2);
        cursor += 4;
        if ((flags & 1) != 0)
        {
            dx = (f32) I16 (data, cursor);
            dy = (f32) I16 (data, cursor + 2);
            cursor += 4;
        }
        else
        {
            dx = (f32) (i8) data[cursor];
            dy = (f32) (i8) data[cursor + 1];
            cursor += 2;
        }
        local.a = 1;
        local.b = 0;
        local.c = 0;
        local.d = 1;
        if ((flags & 8) != 0)
        {
            local.a = local.d = (f32) I16 (data, cursor) / 16384.0f;
            cursor += 2;
        }
        else if ((flags & 0x40) != 0)
        {
            local.a = (f32) I16 (data, cursor) / 16384.0f;
            local.d = (f32) I16 (data, cursor + 2) / 16384.0f;
            cursor += 4;
        }
        else if ((flags & 0x80) != 0)
        {
            local.a = (f32) I16 (data, cursor) / 16384.0f;
            local.b = (f32) I16 (data, cursor + 2) / 16384.0f;
            local.c = (f32) I16 (data, cursor + 4) / 16384.0f;
            local.d = (f32) I16 (data, cursor + 6) / 16384.0f;
            cursor += 8;
        }
        // Point-matching placement (args not XY values) is rare; treat the offsets as zero.
        local.e    = (flags & 2) != 0 ? dx : 0;
        local.f    = (flags & 2) != 0 ? dy : 0;
        combined.a = transform.a * local.a + transform.c * local.b;
        combined.b = transform.b * local.a + transform.d * local.b;
        combined.c = transform.a * local.c + transform.c * local.d;
        combined.d = transform.b * local.c + transform.d * local.d;
        combined.e = transform.a * local.e + transform.c * local.f + transform.e;
        combined.f = transform.b * local.e + transform.d * local.f + transform.f;
        if (!BuildOutline (font, component, combined, outline, depth + 1))
        {
            return false;
        }
    } while ((flags & 0x20) != 0);
    return true;
}

static bool
BuildOutline (const Font & font, u32 glyph, const Affine & transform, Outline * outline, i32 depth)
{
    u32 offset;
    u32 length;
    i16 contours;

    if (depth > MaxCompositeDepth || !font.GlyphRange (glyph, &offset, &length))
    {
        return false;
    }
    if (length == 0)
    {
        return true;        // Empty glyph, e.g. space.
    }
    contours = I16 (font.data, offset);
    if (contours >= 0)
    {
        return BuildSimple (font, offset, length, contours, transform, outline);
    }
    return BuildComposite (font, offset, length, transform, outline, depth);
}

// Signed-area coverage accumulation (as in font-rs): each edge deposits its coverage
// contribution, and a running sum along each row yields the fill.
static void
RasterizeLine (f32 * accumulator, i32 width, i32 height, Point p0, Point p1)
{
    f32   direction;
    Point top;
    Point bottom;
    f32   dxdy;
    f32   x;
    i32   y;
    i32   y_end;
    f32   dy;
    f32   x_next;
    f32   d;
    f32   x0;
    f32   x1;
    f32   x0_floor;
    i32   x0i;
    f32   x1_ceil;
    i32   x1i;
    f32   xmf;
    f32   s;
    f32   x0f;
    f32   a0;
    f32   x1f;
    f32   am;
    f32   a1;
    f32   a2;
    i32   xi;
    i32   row;

    if (fabsf (p0.y - p1.y) <= 1e-6f)
    {
        return;
    }
    if (p0.y < p1.y)
    {
        direction = 1.0f;
        top       = p0;
        bottom    = p1;
    }
    else
    {
        direction = -1.0f;
        top       = p1;
        bottom    = p0;
    }
    dxdy = (bottom.x - top.x) / (bottom.y - top.y);
    x    = top.x;
    if (top.y < 0)
    {
        x -= top.y * dxdy;
    }
    y     = top.y < 0 ? 0 : (i32) top.y;
    y_end = (i32) ceilf (bottom.y) < height ? (i32) ceilf (bottom.y) : height;
    for (; y < y_end; y++)
    {
        row    = y * (width + 2);
        dy     = fminf ((f32) (y + 1), bottom.y) - fmaxf ((f32) y, top.y);
        x_next = x + dxdy * dy;
        d      = dy * direction;
        // Clamp rather than drop: a dropped contribution leaves the row's coverage unbalanced.
        x0       = fminf (fmaxf (fminf (x, x_next), 0.0f), (f32) width);
        x1       = fminf (fmaxf (fmaxf (x, x_next), 0.0f), (f32) width);
        x0_floor = floorf (x0);
        x0i      = (i32) x0_floor;
        x1_ceil  = ceilf (x1);
        x1i      = (i32) x1_ceil;
        if (x1i <= x0i + 1)
        {
            xmf = 0.5f * (x + x_next) - x0_floor;
            accumulator[row + x0i] += d - d * xmf;
            accumulator[row + x0i + 1] += d * xmf;
        }
        else
        {
            s   = 1.0f / (x1 - x0);
            x0f = x0 - x0_floor;
            a0  = 0.5f * s * (1.0f - x0f) * (1.0f - x0f);
            x1f = x1 - x1_ceil + 1.0f;
            am  = 0.5f * s * x1f * x1f;
            accumulator[row + x0i] += d * a0;
            if (x1i == x0i + 2)
            {
                accumulator[row + x0i + 1] += d * (1.0f - a0 - am);
            }
            else
            {
                a1 = s * (1.5f - x0f);
                accumulator[row + x0i + 1] += d * (a1 - a0);
                for (xi = x0i + 2; xi < x1i - 1; xi++)
                {
                    accumulator[row + xi] += d * s;
                }
                a2 = a1 + (f32) (x1i - x0i - 3) * s;
                accumulator[row + x1i - 1] += d * (1.0f - a2 - am);
            }
            accumulator[row + x1i] += d * am;
        }
        x = x_next;
    }
}

static u64
CacheKey (u32 glyph, u32 pixel_size)
{
    return (u64) glyph | ((u64) pixel_size << 32);
}

static usize
CacheHash (u64 key)
{
    return (usize) ((key * 0x9E3779B97F4A7C15ull) >> 52) & (CacheSlots - 1);
}

const GlyphBitmap *
Font::Glyph (u32 glyph, u32 pixel_size)
{
    u64          key;
    usize        slot;
    Outline      outline;
    Affine       transform;
    f32          scale_factor;
    f32          min_x;
    f32          min_y;
    f32          max_x;
    f32          max_y;
    usize        i;
    GlyphBitmap  bitmap;
    rt::Vec<f32> accumulator;
    i32          x;
    i32          y;
    f32          sum;
    Point        a;
    Point        b;

    key  = CacheKey (glyph, pixel_size);
    slot = CacheHash (key);
    while (cache_index[slot] >= 0)
    {
        if (cache[(usize) cache_index[slot]].key == key)
        {
            return &cache[(usize) cache_index[slot]];
        }
        slot = (slot + 1) & (CacheSlots - 1);
    }
    // A full cache starts over; text reuses few glyphs, so this is rare.
    if (cache.Size () > CacheSlots / 2)
    {
        cache.Clear ();
        for (i = 0; i < CacheSlots; i++)
        {
            cache_index[i] = -1;
        }
        slot = CacheHash (key);
    }

    scale_factor  = (f32) pixel_size / (f32) units_per_em;
    transform.a   = scale_factor;
    transform.b   = 0;
    transform.c   = 0;
    transform.d   = -scale_factor;        // Font y grows upward; bitmaps grow downward.
    transform.e   = 0;
    transform.f   = 0;
    bitmap.key    = key;
    bitmap.left   = 0;
    bitmap.top    = 0;
    bitmap.width  = 0;
    bitmap.height = 0;
    if (BuildOutline (*this, glyph, transform, &outline, 0) && !outline.lines.Empty ())
    {
        min_x = max_x = outline.lines[0].x;
        min_y = max_y = outline.lines[0].y;
        for (i = 1; i < outline.lines.Size (); i++)
        {
            min_x = fminf (min_x, outline.lines[i].x);
            max_x = fmaxf (max_x, outline.lines[i].x);
            min_y = fminf (min_y, outline.lines[i].y);
            max_y = fmaxf (max_y, outline.lines[i].y);
        }
        // One pixel of margin on every side keeps edges off the bitmap border.
        bitmap.left   = (i32) floorf (min_x) - 1;
        bitmap.top    = (i32) -floorf (min_y) + 1;
        bitmap.width  = (i32) ceilf (max_x) - bitmap.left + 2;
        bitmap.height = (i32) ceilf (max_y) - (i32) floorf (min_y) + 3;
        accumulator.Resize ((usize) ((bitmap.width + 2) * bitmap.height + 2));
        memset (accumulator.Data (), 0, accumulator.Size () * sizeof (f32));
        for (i = 0; i + 1 < outline.lines.Size (); i += 2)
        {
            a.x = outline.lines[i].x - (f32) bitmap.left;
            a.y = outline.lines[i].y - floorf (min_y) + 1;
            b.x = outline.lines[i + 1].x - (f32) bitmap.left;
            b.y = outline.lines[i + 1].y - floorf (min_y) + 1;
            RasterizeLine (accumulator.Data (), bitmap.width, bitmap.height, a, b);
        }
        bitmap.coverage.Resize ((usize) (bitmap.width * bitmap.height));
        for (y = 0; y < bitmap.height; y++)
        {
            sum = 0;
            for (x = 0; x < bitmap.width; x++)
            {
                sum += accumulator[(usize) (y * (bitmap.width + 2) + x)];
                bitmap.coverage[(usize) (y * bitmap.width + x)] = (u8) (fminf (fabsf (sum), 1.0f) * 255.0f + 0.5f);
            }
        }
    }
    cache.Push (rt::Move (bitmap));
    cache_index[slot] = (i32) cache.Size () - 1;
    return &cache.Last ();
}

u32
NextCodepoint (rt::StrView text, usize * i)
{
    u8    c;
    u32   cp;
    usize extra;
    usize k;

    c = (u8) text.data[*i];
    if (c < 0x80)
    {
        (*i)++;
        return c;
    }
    if ((c & 0xE0) == 0xC0)
    {
        cp    = c & 0x1F;
        extra = 1;
    }
    else if ((c & 0xF0) == 0xE0)
    {
        cp    = c & 0x0F;
        extra = 2;
    }
    else if ((c & 0xF8) == 0xF0)
    {
        cp    = c & 0x07;
        extra = 3;
    }
    else
    {
        (*i)++;
        return 0xFFFD;
    }
    if (*i + extra >= text.size)
    {
        *i = text.size;
        return 0xFFFD;
    }
    for (k = 1; k <= extra; k++)
    {
        cp = (cp << 6) | ((u8) text.data[*i + k] & 0x3F);
    }
    *i += 1 + extra;
    return cp;
}

f32
MeasureText (Font * font, rt::StrView text, f32 size, f32 scale)
{
    usize i;
    f32   width;
    u32   pixel_size;

    pixel_size = (u32) (size * scale + 0.5f);
    width      = 0;
    i          = 0;
    while (i < text.size)
    {
        width += roundf (font->Advance (font->GlyphIndex (NextCodepoint (text, &i)), (f32) pixel_size));
    }
    return width / scale;
}

void
DrawText (Canvas * canvas, Font * font, rt::StrView text, f32 x, f32 baseline, f32 size, Color color)
{
    usize               i;
    u32                 glyph;
    u32                 pixel_size;
    f32                 pen;
    i32                 pen_y;
    const GlyphBitmap * bitmap;

    pixel_size = (u32) (size * canvas->scale + 0.5f);
    pen        = roundf (x * canvas->scale);
    pen_y      = (i32) roundf (baseline * canvas->scale);
    i          = 0;
    while (i < text.size)
    {
        glyph  = font->GlyphIndex (NextCodepoint (text, &i));
        bitmap = font->Glyph (glyph, pixel_size);
        if (bitmap->width > 0)
        {
            canvas->BlendMask ((i32) pen + bitmap->left, pen_y - bitmap->top, bitmap->coverage.Data (), bitmap->width, bitmap->height, color);
        }
        pen += roundf (font->Advance (glyph, (f32) pixel_size));
    }
}

usize
HitTestText (Font * font, rt::StrView text, f32 size, f32 scale, f32 x)
{
    usize i;
    usize before;
    f32   pen;
    f32   advance;
    u32   pixel_size;

    pixel_size = (u32) (size * scale + 0.5f);
    pen        = 0;
    i          = 0;
    while (i < text.size)
    {
        before  = i;
        advance = roundf (font->Advance (font->GlyphIndex (NextCodepoint (text, &i)), (f32) pixel_size)) / scale;
        if (x < pen + advance * 0.5f)
        {
            return before;
        }
        pen += advance;
    }
    return text.size;
}

rt::String
FindSystemFont (rt::StrView weight)
{
    const char * const regular[] = {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf"};
    const char * const medium[]  = {"/usr/share/fonts/noto/NotoSans-Medium.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf", "/usr/share/fonts/noto/NotoSans-SemiBold.ttf"};
    const char * const bold[]    = {"/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"};
    usize              i;

    if (weight.Equals ("medium"))
    {
        for (i = 0; i < sizeof (medium) / sizeof (medium[0]); i++)
        {
            if (rt::PathExists (medium[i]))
            {
                return rt::String::From (medium[i]);
            }
        }
    }
    if (weight.Equals ("bold") || weight.Equals ("medium"))
    {
        for (i = 0; i < sizeof (bold) / sizeof (bold[0]); i++)
        {
            if (rt::PathExists (bold[i]))
            {
                return rt::String::From (bold[i]);
            }
        }
    }
    for (i = 0; i < sizeof (regular) / sizeof (regular[0]); i++)
    {
        if (rt::PathExists (regular[i]))
        {
            return rt::String::From (regular[i]);
        }
    }
    return rt::String ();
}

}        // namespace ui
