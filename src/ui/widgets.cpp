#include "ui/widgets.h"
#include "rt/encoding.h"

#include <math.h>

namespace ui
{

static const f32 FieldTextSize = 14.0f;

Theme
LightTheme ()
{
    Theme theme;

    theme.background   = 0xFFF5F6F8;
    theme.sidebar      = 0xFFEBEDF1;
    theme.surface      = 0xFFFFFFFF;
    theme.hover        = 0xFFE2E5EB;
    theme.pressed      = 0xFFD5D9E1;
    theme.border       = 0xFFD9DDE4;
    theme.text         = 0xFF1C1F24;
    theme.muted        = 0xFF6B7280;
    theme.accent       = 0xFF2563EB;
    theme.accent_hover = 0xFF1D4ED8;
    theme.on_accent    = 0xFFFFFFFF;
    theme.danger       = 0xFFDC2626;
    theme.success      = 0xFF16A34A;
    theme.warning      = 0xFFD97706;
    theme.field        = 0xFFFFFFFF;
    return theme;
}

Theme
DarkTheme ()
{
    Theme theme;

    theme.background   = 0xFF17191D;
    theme.sidebar      = 0xFF1F2227;
    theme.surface      = 0xFF24282E;
    theme.hover        = 0xFF2E333A;
    theme.pressed      = 0xFF383E46;
    theme.border       = 0xFF353A42;
    theme.text         = 0xFFE8EAED;
    theme.muted        = 0xFF9AA1AC;
    theme.accent       = 0xFF3B82F6;
    theme.accent_hover = 0xFF60A5FA;
    theme.on_accent    = 0xFFFFFFFF;
    theme.danger       = 0xFFF87171;
    theme.success      = 0xFF4ADE80;
    theme.warning      = 0xFFFBBF24;
    theme.field        = 0xFF1B1E23;
    return theme;
}

u64
HashId (rt::StrView text, u64 seed)
{
    u64   hash;
    usize i;

    hash = 1469598103934665603ull ^ seed;
    for (i = 0; i < text.size; i++)
    {
        hash ^= (u8) text.data[i];
        hash *= 1099511628211ull;
    }
    return hash == 0 ? 1 : hash;
}

Ui::Ui () :
    canvas (nullptr), window (nullptr), regular (nullptr), medium (nullptr), theme (LightTheme ()), mouse_x (-1), mouse_y (-1), mouse_down (false), mouse_pressed (false), mouse_released (false), scroll (0), hot (0), active (0), focus (0), previous_field (0), focus_next (false), keys (), paste (), has_paste (false), dropped (), cursor (CursorShape::Default), caret (0), anchor (0), caret_owner (0), now_ms (0), animating (false), redraw (false), revealed (), wake_ms (0), had_input (false)
{
}

void
Ui::BeginFrame (Canvas * target, Window * source, u64 time_ms)
{
    usize        i;
    InputEvent * event;
    rt::StrView  rest;
    isize        newline;

    canvas         = target;
    window         = source;
    now_ms         = time_ms;
    mouse_pressed  = false;
    mouse_released = false;
    scroll         = 0;
    hot            = 0;
    cursor         = CursorShape::Default;
    animating      = false;
    redraw         = false;
    wake_ms        = 0;
    keys.Clear ();
    dropped.Clear ();
    has_paste = false;
    for (i = 0; i < window->events.Size (); i++)
    {
        event = &window->events[i];
        switch (event->type)
        {
            case EventType::PointerMove:
                mouse_x = event->x;
                mouse_y = event->y;
                break;
            case EventType::PointerLeave:
                mouse_x = -1;
                mouse_y = -1;
                break;
            case EventType::PointerDown:
                mouse_down    = true;
                mouse_pressed = true;
                break;
            case EventType::PointerUp:
                mouse_down     = false;
                mouse_released = true;
                break;
            case EventType::Scroll:
                // Wayland reports about 10 units per wheel notch; a notch should move ~3 rows.
                scroll += event->scroll * 3.0f;
                break;
            case EventType::KeyDown:
                keys.Push (rt::Move (*event));
                break;
            case EventType::Paste:
                paste     = rt::Move (event->text);
                has_paste = true;
                break;
            case EventType::DropFiles:
                rest = event->text.View ();
                while (!rest.Empty ())
                {
                    newline = rest.FindChar ('\n');
                    if (newline < 0)
                    {
                        dropped.Push (rt::String::From (rest));
                        break;
                    }
                    if (newline > 0)
                    {
                        dropped.Push (rt::String::From (rest.Sub (0, (usize) newline)));
                    }
                    rest = rest.Sub ((usize) newline + 1, rest.size);
                }
                break;
            case EventType::FocusLost:
                mouse_down = false;
                break;
        }
    }
    // Input handled during this frame may change what was already drawn earlier in it (a theme
    // switch, a page change), so any input gets one follow-up frame.
    had_input = !window->events.Empty ();
    window->events.Clear ();
    canvas->Clear (theme.background);
}

void
Ui::EndFrame ()
{
    if (had_input)
    {
        redraw = true;
    }
    if (mouse_released)
    {
        active = 0;
    }
    if (mouse_pressed && hot == 0)
    {
        // Clicking empty space drops text focus.
        focus = 0;
    }
    window->SetCursor (cursor);
}

bool
Ui::Hovered (Rect rect) const
{
    Rect clip;
    f32  px;
    f32  py;

    clip = canvas->CurrentClip ();
    px   = mouse_x * canvas->scale;
    py   = mouse_y * canvas->scale;
    return rect.Contains (mouse_x, mouse_y) && px >= clip.x && py >= clip.y && px < clip.x + clip.w && py < clip.y + clip.h;
}

bool
Ui::Button (u64 id, Rect rect, rt::StrView label, ButtonStyle style, bool enabled)
{
    bool  clicked;
    Color fill;
    Color text_color;
    bool  over;

    clicked = false;
    over    = enabled && Hovered (rect);
    if (over)
    {
        hot    = id;
        cursor = CursorShape::Pointer;
        if (mouse_pressed)
        {
            active = id;
        }
        if (mouse_released && active == id)
        {
            clicked = true;
        }
    }
    switch (style)
    {
        case ButtonStyle::Primary:
            fill       = over ? theme.accent_hover : theme.accent;
            text_color = theme.on_accent;
            break;
        case ButtonStyle::Danger:
            fill       = over ? Mix (theme.danger, 0xFF000000, 0.12f) : theme.danger;
            text_color = 0xFFFFFFFF;
            break;
        case ButtonStyle::Ghost:
            fill       = over ? theme.hover : 0x00000000;
            text_color = theme.accent;
            break;
        case ButtonStyle::Secondary:
        default:
            fill       = over ? theme.hover : theme.surface;
            text_color = theme.text;
            break;
    }
    if (!enabled)
    {
        fill       = WithAlpha (fill, 0.45f);
        text_color = WithAlpha (text_color, 0.6f);
    }
    if (active == id && over && mouse_down)
    {
        fill = Mix (fill, 0xFF000000, 0.08f);
    }
    canvas->FillRoundedRect (rect, 7, fill);
    if (style == ButtonStyle::Secondary)
    {
        canvas->StrokeRoundedRect (rect, 7, 1, theme.border);
    }
    LabelIn (rect, label, 14, text_color, medium, Align::Center);
    return clicked;
}

bool
Ui::Selectable (u64 id, Rect rect, bool selected)
{
    bool over;
    bool clicked;

    over    = Hovered (rect);
    clicked = false;
    if (over)
    {
        hot    = id;
        cursor = CursorShape::Pointer;
        if (mouse_pressed)
        {
            active = id;
        }
        if (mouse_released && active == id)
        {
            clicked = true;
        }
    }
    if (selected)
    {
        canvas->FillRoundedRect (rect, 7, WithAlpha (theme.accent, 0.14f));
    }
    else if (over)
    {
        canvas->FillRoundedRect (rect, 7, theme.hover);
    }
    return clicked;
}

static usize
PreviousBoundary (rt::StrView text, usize at)
{
    if (at == 0)
    {
        return 0;
    }
    at--;
    while (at > 0 && ((u8) text.data[at] & 0xC0) == 0x80)
    {
        at--;
    }
    return at;
}

static usize
NextBoundary (rt::StrView text, usize at)
{
    if (at >= text.size)
    {
        return text.size;
    }
    at++;
    while (at < text.size && ((u8) text.data[at] & 0xC0) == 0x80)
    {
        at++;
    }
    return at;
}

static rt::String
Masked (rt::StrView text)
{
    rt::String out;
    usize      i;

    i = 0;
    while (i < text.size)
    {
        i = NextBoundary (text, i);
        out.Append ("\xE2\x80\xA2");
    }
    return out;
}

// Replaces the selected range (if any) with insert.
static void
ReplaceSelection (rt::String * value, usize * caret, usize * anchor, rt::StrView insert)
{
    usize      from;
    usize      to;
    rt::String next;

    from = *caret < *anchor ? *caret : *anchor;
    to   = *caret < *anchor ? *anchor : *caret;
    next = rt::String::From (value->View ().Sub (0, from));
    next.Append (insert);
    next.Append (value->View ().Sub (to, value->Size ()));
    *value  = rt::Move (next);
    *caret  = from + insert.size;
    *anchor = *caret;
}

static bool
IsRevealed (const rt::Vec<u64> & revealed, u64 id)
{
    usize i;

    for (i = 0; i < revealed.Size (); i++)
    {
        if (revealed[i] == id)
        {
            return true;
        }
    }
    return false;
}

static void
ToggleRevealed (rt::Vec<u64> * revealed, u64 id)
{
    usize i;

    for (i = 0; i < revealed->Size (); i++)
    {
        if ((*revealed)[i] == id)
        {
            revealed->RemoveAt (i);
            return;
        }
    }
    revealed->Push (id);
}

// An eye outline with a pupil; crossed out while the text is hidden.
static void
DrawEye (Canvas * canvas, f32 cx, f32 cy, bool open, Color color)
{
    canvas->StrokeRoundedRect (MakeRect (cx - 8, cy - 5, 16, 10), 5, 1.5f, color);
    canvas->FillCircle (cx, cy, 2.3f, color);
    if (!open)
    {
        canvas->Line (cx - 7, cy + 6, cx + 7, cy - 6, 1.6f, color);
    }
}

bool
Ui::TextField (u64 id, Rect rect, rt::String * value, rt::StrView placeholder, bool secret)
{
    bool         submitted;
    bool         over;
    usize        i;
    InputEvent * key;
    rt::String   shown;
    rt::String   character;
    f32          text_x;
    f32          baseline;
    f32          caret_x;
    usize        from;
    usize        to;
    f32          from_x;
    f32          to_x;
    rt::String   prefix;
    rt::StrView  paste_view;
    rt::String   clean;
    bool         has_eye;
    Rect         eye;
    Rect         text_area;
    bool         over_eye;
    u64          eye_id;

    submitted = false;
    has_eye   = secret;
    eye       = MakeRect (rect.x + rect.w - 36, rect.y, 36, rect.h);
    eye_id    = id ^ 0x5EE5EE5EE5EE5EEull;
    text_area = has_eye ? MakeRect (rect.x, rect.y, rect.w - 36, rect.h) : rect;
    over_eye  = has_eye && Hovered (eye);
    if (over_eye)
    {
        hot    = eye_id;
        cursor = CursorShape::Pointer;
        if (mouse_pressed)
        {
            active = eye_id;
        }
        if (mouse_released && active == eye_id)
        {
            ToggleRevealed (&revealed, id);
            focus = id;
        }
    }
    secret = secret && !IsRevealed (revealed, id);
    over   = Hovered (text_area);
    if (focus_next)
    {
        focus       = id;
        focus_next  = false;
        caret_owner = 0;
    }
    if (over)
    {
        hot    = id;
        cursor = CursorShape::Text;
        if (mouse_pressed)
        {
            focus  = id;
            active = id;
        }
    }
    if (focus == id && caret_owner != id)
    {
        caret_owner = id;
        caret       = value->Size ();
        anchor      = 0;
    }
    if (focus == id)
    {
        shown = secret ? Masked (value->View ()) : value->Clone ();
        if (mouse_pressed && over)
        {
            // Map the click to a byte offset in the (possibly masked) text.
            i     = HitTestText (regular, shown.View (), FieldTextSize, canvas->scale, mouse_x - rect.x - 10);
            caret = 0;
            from  = 0;
            while (from < i && caret < value->Size ())
            {
                from  = NextBoundary (shown.View (), from);
                caret = NextBoundary (value->View (), caret);
            }
            anchor = caret;
        }
        for (i = 0; i < keys.Size (); i++)
        {
            key = &keys[i];
            if (key->ctrl && key->key == Key::Character && (key->codepoint == 'a' || key->codepoint == 'A'))
            {
                anchor = 0;
                caret  = value->Size ();
                continue;
            }
            if (key->ctrl && key->key == Key::Character && (key->codepoint == 'v' || key->codepoint == 'V'))
            {
                window->RequestPaste ();
                continue;
            }
            if (key->ctrl)
            {
                continue;
            }
            switch (key->key)
            {
                case Key::Character:
                    character.Clear ();
                    rt::AppendUtf8 (&character, key->codepoint);
                    ReplaceSelection (value, &caret, &anchor, character.View ());
                    break;
                case Key::Backspace:
                    if (caret == anchor)
                    {
                        anchor = PreviousBoundary (value->View (), caret);
                    }
                    ReplaceSelection (value, &caret, &anchor, "");
                    break;
                case Key::Delete:
                    if (caret == anchor)
                    {
                        anchor = NextBoundary (value->View (), caret);
                    }
                    ReplaceSelection (value, &caret, &anchor, "");
                    break;
                case Key::Left:
                    caret = PreviousBoundary (value->View (), caret);
                    if (!key->shift)
                    {
                        anchor = caret;
                    }
                    break;
                case Key::Right:
                    caret = NextBoundary (value->View (), caret);
                    if (!key->shift)
                    {
                        anchor = caret;
                    }
                    break;
                case Key::Home:
                    caret = 0;
                    if (!key->shift)
                    {
                        anchor = caret;
                    }
                    break;
                case Key::End:
                    caret = value->Size ();
                    if (!key->shift)
                    {
                        anchor = caret;
                    }
                    break;
                case Key::Enter:
                    submitted = true;
                    break;
                case Key::Tab:
                    focus_next = true;
                    focus      = 0;
                    break;
                default:
                    break;
            }
        }
        keys.Clear ();
        if (has_paste)
        {
            // Single-line fields drop line breaks from pasted text.
            paste_view = paste.View ();
            for (i = 0; i < paste_view.size; i++)
            {
                if (paste_view.data[i] != '\n' && paste_view.data[i] != '\r')
                {
                    clean.AppendChar (paste_view.data[i]);
                }
            }
            ReplaceSelection (value, &caret, &anchor, clean.View ());
            has_paste = false;
        }
        if (caret > value->Size ())
        {
            caret = value->Size ();
        }
        if (anchor > value->Size ())
        {
            anchor = value->Size ();
        }
    }

    canvas->FillRoundedRect (rect, 7, theme.field);
    canvas->StrokeRoundedRect (rect, 7, focus == id ? 2.0f : 1.0f, focus == id ? theme.accent : (over ? Mix (theme.border, theme.muted, 0.4f) : theme.border));
    text_x   = rect.x + 10;
    baseline = rect.y + rect.h * 0.5f + regular->Ascent (FieldTextSize) * 0.36f;
    if (has_eye)
    {
        DrawEye (canvas, eye.x + eye.w * 0.5f - 2, eye.y + eye.h * 0.5f, !secret, over_eye ? theme.text : theme.muted);
    }
    canvas->PushClip (text_area.Inset (6, 2));
    shown = secret ? Masked (value->View ()) : value->Clone ();
    if (value->Empty () && focus != id)
    {
        DrawText (canvas, regular, placeholder, text_x, baseline, FieldTextSize, theme.muted);
    }
    if (focus == id)
    {
        from = caret < anchor ? caret : anchor;
        to   = caret < anchor ? anchor : caret;
        if (secret)
        {
            // Masked text: every character is one bullet (3 bytes).
            from = Masked (value->View ().Sub (0, from)).Size ();
            to   = Masked (value->View ().Sub (0, to)).Size ();
        }
        if (to > from)
        {
            prefix = rt::String::From (shown.View ().Sub (0, from));
            from_x = MeasureText (regular, prefix.View (), FieldTextSize, canvas->scale);
            prefix = rt::String::From (shown.View ().Sub (0, to));
            to_x   = MeasureText (regular, prefix.View (), FieldTextSize, canvas->scale);
            canvas->FillRect (MakeRect (text_x + from_x, rect.y + 6, to_x - from_x, rect.h - 12), WithAlpha (theme.accent, 0.25f));
        }
    }
    DrawText (canvas, regular, shown.View (), text_x, baseline, FieldTextSize, theme.text);
    if (focus == id)
    {
        prefix  = secret ? Masked (value->View ().Sub (0, caret)) : rt::String::From (value->View ().Sub (0, caret));
        caret_x = text_x + MeasureText (regular, prefix.View (), FieldTextSize, canvas->scale);
        if ((now_ms / 530) % 2 == 0)
        {
            canvas->FillRect (MakeRect (caret_x, rect.y + 8, 1.5f, rect.h - 16), theme.text);
        }
        // The caret only needs a new frame when it toggles, not every frame.
        wake_ms = (now_ms / 530 + 1) * 530;
    }
    canvas->PopClip ();
    if (focus == id)
    {
        previous_field = id;
    }
    return submitted;
}

void
Ui::Label (f32 x, f32 y, rt::StrView text, f32 size, Color color, Font * font)
{
    Font * face;

    face = font != nullptr ? font : regular;
    DrawText (canvas, face, text, x, y + face->Ascent (size), size, color);
}

void
Ui::LabelIn (Rect rect, rt::StrView text, f32 size, Color color, Font * font, Align align)
{
    f32 width;
    f32 x;
    f32 baseline;

    width    = MeasureText (font, text, size, canvas->scale);
    baseline = rect.y + rect.h * 0.5f + (font->Ascent (size) - font->Descent (size)) * 0.5f;
    x        = rect.x;
    if (align == Align::Center)
    {
        x = rect.x + (rect.w - width) * 0.5f;
    }
    else if (align == Align::Right)
    {
        x = rect.x + rect.w - width;
    }
    DrawText (canvas, font, text, x, baseline, size, color);
}

f32
Ui::Paragraph (f32 x, f32 y, f32 width, rt::StrView text, f32 size, Color color)
{
    usize       start;
    usize       end;
    usize       last_space;
    usize       i;
    f32         line_height;
    f32         cursor_y;
    rt::StrView line;
    f32         line_width;
    usize       next;
    f32         pixel_size;

    pixel_size  = (f32) (u32) (size * canvas->scale + 0.5f);
    line_height = regular->LineHeight (size) * 1.15f;
    cursor_y    = y;
    start       = 0;
    while (start < text.size)
    {
        end        = start;
        last_space = 0;
        i          = start;
        line_width = 0;
        while (i < text.size && text.data[i] != '\n')
        {
            next = i;
            line_width += roundf (regular->Advance (regular->GlyphIndex (NextCodepoint (text, &next)), pixel_size)) / canvas->scale;
            i = next;
            if (line_width > width && end > start)
            {
                break;
            }
            end = i;
            if (i < text.size && text.data[i] == ' ')
            {
                last_space = i;
            }
        }
        if (end < text.size && text.data[end] != '\n' && last_space > start)
        {
            end = last_space;
        }
        line = text.Sub (start, end - start);
        DrawText (canvas, regular, line, x, cursor_y + regular->Ascent (size), size, color);
        cursor_y += line_height;
        start = end;
        if (start < text.size && text.data[start] == '\n')
        {
            start++;
            // Each further newline is an empty line.
            while (start < text.size && text.data[start] == '\n')
            {
                cursor_y += line_height;
                start++;
            }
        }
        while (start < text.size && text.data[start] == ' ')
        {
            start++;
        }
        if (end == start && end < text.size)
        {
            start = NextBoundary (text, start);
        }
    }
    return cursor_y - y;
}

void
Ui::Progress (Rect rect, f32 fraction)
{
    f32 position;

    canvas->FillRoundedRect (rect, rect.h * 0.5f, theme.hover);
    if (fraction < 0)
    {
        // Indeterminate: a sliding segment.
        position = (f32) (now_ms % 1400) / 1400.0f;
        canvas->PushClip (rect);
        canvas->FillRoundedRect (MakeRect (rect.x - rect.w * 0.3f + rect.w * 1.3f * position, rect.y, rect.w * 0.3f, rect.h), rect.h * 0.5f, theme.accent);
        canvas->PopClip ();
        animating = true;
        return;
    }
    if (fraction > 1)
    {
        fraction = 1;
    }
    if (fraction > 0)
    {
        canvas->FillRoundedRect (MakeRect (rect.x, rect.y, fmaxf (rect.w * fraction, rect.h), rect.h), rect.h * 0.5f, theme.accent);
    }
}

void
Ui::Spinner (f32 cx, f32 cy, f32 radius)
{
    i32 i;
    f32 angle;
    f32 phase;
    f32 alpha;

    phase = (f32) (now_ms % 1000) / 1000.0f;
    for (i = 0; i < 8; i++)
    {
        angle = (f32) i / 8.0f * 6.2831853f;
        alpha = fmodf ((f32) i / 8.0f - phase + 1.0f, 1.0f);
        canvas->FillCircle (cx + cosf (angle) * radius, cy + sinf (angle) * radius, radius * 0.22f, WithAlpha (theme.accent, 0.2f + 0.8f * alpha));
    }
    animating = true;
}

void
Ui::Card (Rect rect)
{
    // The shadow only shows below the card, so only that strip is drawn.
    canvas->PushClip (MakeRect (rect.x, rect.y + rect.h - 12, rect.w, 14));
    canvas->FillRoundedRect (MakeRect (rect.x, rect.y + 1, rect.w, rect.h), 10, WithAlpha (0xFF000000, 0.05f));
    canvas->PopClip ();
    canvas->FillRoundedRect (rect, 10, theme.surface);
    canvas->StrokeRoundedRect (rect, 10, 1, theme.border);
}

void
Ui::Badge (f32 x, f32 y, rt::StrView text, Color color)
{
    f32 width;

    width = MeasureText (medium, text, 12, canvas->scale) + 16;
    canvas->FillRoundedRect (MakeRect (x, y, width, 22), 11, WithAlpha (color, 0.15f));
    LabelIn (MakeRect (x, y, width, 22), text, 12, color, medium, Align::Center);
}

void
Ui::Separator (f32 x, f32 y, f32 width)
{
    canvas->FillRect (MakeRect (x, y, width, 1), theme.border);
}

f32
Ui::BeginScroll (u64 id, Rect viewport, f32 content_height, f32 * offset)
{
    f32 limit;

    if (Hovered (viewport) && scroll != 0)
    {
        *offset += scroll;
        scroll = 0;
        redraw = true;
    }
    limit = content_height - viewport.h;
    if (*offset > limit)
    {
        *offset = limit;
    }
    if (*offset < 0)
    {
        *offset = 0;
    }
    canvas->PushClip (viewport);
    (void) id;
    if (limit > 0)
    {
        // Scroll indicator.
        canvas->FillRoundedRect (MakeRect (viewport.x + viewport.w - 5, viewport.y + viewport.h * (*offset / content_height), 3, viewport.h * (viewport.h / content_height)), 1.5f, WithAlpha (theme.muted, 0.5f));
    }
    return viewport.y - *offset;
}

void
Ui::EndScroll ()
{
    canvas->PopClip ();
}

}        // namespace ui
