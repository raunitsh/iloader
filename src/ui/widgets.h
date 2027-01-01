#pragma once

#include "rt/str.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/window.h"

namespace ui
{

struct Theme
{
    Color background;
    Color sidebar;
    Color surface;
    Color hover;
    Color pressed;
    Color border;
    Color text;
    Color muted;
    Color accent;
    Color accent_hover;
    Color on_accent;
    Color danger;
    Color success;
    Color warning;
    Color field;
};

Theme LightTheme ();
Theme DarkTheme ();

enum class ButtonStyle
{
    Primary,
    Secondary,
    Danger,
    Ghost
};

enum class Align
{
    Left,
    Center,
    Right
};

// Immediate-mode widgets: the app describes the whole UI every frame and widgets report what
// happened to them. Widgets are identified by caller-chosen 64-bit ids.
struct Ui
{
    Canvas *            canvas;
    Window *            window;
    Font *              regular;
    Font *              medium;
    Theme               theme;
    f32                 mouse_x;
    f32                 mouse_y;
    bool                mouse_down;
    bool                mouse_pressed;         // Went down this frame.
    bool                mouse_released;        // Went up this frame.
    f32                 scroll;
    u64                 hot;
    u64                 active;
    u64                 focus;
    u64                 previous_field;        // For Shift+Tab.
    bool                focus_next;            // Tab pressed: focus the next text field drawn.
    rt::Vec<InputEvent> keys;
    rt::String          paste;
    bool                has_paste;
    rt::Vec<rt::String> dropped;
    CursorShape         cursor;
    usize               caret;
    usize               anchor;        // Selection anchor; equal to caret when nothing is selected.
    u64                 caret_owner;
    u64                 now_ms;
    bool                animating;        // Something needs another frame soon.
    bool                redraw;           // Input changed state; draw again even without new events.
    rt::Vec<u64>        revealed;         // Secret fields whose text is currently shown.
    u64                 wake_ms;          // Earliest time something changes on its own (caret blink), or 0.
    bool                had_input;        // This frame consumed input events.

    Ui ();

    void BeginFrame (Canvas * target, Window * source, u64 time_ms);
    void EndFrame ();

    bool Hovered (Rect rect) const;
    bool Button (u64 id, Rect rect, rt::StrView label, ButtonStyle style, bool enabled);
    bool Selectable (u64 id, Rect rect, bool selected);
    // Returns true when Enter is pressed in the field. Secret fields get an eye button that
    // toggles between bullets and plain text.
    bool TextField (u64 id, Rect rect, rt::String * value, rt::StrView placeholder, bool secret);
    void Label (f32 x, f32 y, rt::StrView text, f32 size, Color color, Font * font);
    void LabelIn (Rect rect, rt::StrView text, f32 size, Color color, Font * font, Align align);
    // Wraps text to width; returns the height used.
    f32  Paragraph (f32 x, f32 y, f32 width, rt::StrView text, f32 size, Color color);
    void Progress (Rect rect, f32 fraction);
    void Spinner (f32 cx, f32 cy, f32 radius);
    void Card (Rect rect);
    void Badge (f32 x, f32 y, rt::StrView text, Color color);
    void Separator (f32 x, f32 y, f32 width);

    // Scrollable region: content drawn between Begin and End is offset by -*offset and clipped.
    f32  BeginScroll (u64 id, Rect viewport, f32 content_height, f32 * offset);
    void EndScroll ();
};

u64 HashId (rt::StrView text, u64 seed);

}        // namespace ui
