#pragma once

#include "rt/str.h"
#include "rt/vec.h"

namespace ui
{

enum class Key
{
    None,
    Character,        // Printable; see KeyEvent::codepoint.
    Backspace,
    Delete,
    Enter,
    Tab,
    Escape,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown
};

struct KeySymbols
{
    u32 level1;        // Codepoint, or 0x80000000 | Key for special keys, or 0.
    u32 level2;
};

// The symbols the compositor's keymap assigns to each key, for the first two shift levels.
// Parsed from the text (XKB v1) keymap; falls back to US QWERTY.
struct Keymap
{
    rt::Vec<KeySymbols> keys;        // Indexed by XKB keycode (evdev code + 8).

    void Load (rt::StrView text);
    void LoadUsFallback ();
    // Translates an evdev key code. shift and caps_lock select the level.
    void Translate (u32 evdev_code, bool shift, bool caps_lock, Key * key, u32 * codepoint) const;
};

// Codepoint for an XKB keysym name ("a", "exclam", "U20AC", ...), or an encoded special key.
u32 KeysymValue (rt::StrView name);

static const u32 SpecialKeyFlag = 0x80000000u;

}        // namespace ui
