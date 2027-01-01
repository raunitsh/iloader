#include "ui/keymap.h"
#include "rt/log.h"

#include <stdlib.h>
#include <string.h>

namespace ui
{

struct NamedSymbol
{
    const char * name;
    u32          value;
};

static const NamedSymbol SymbolNames[] = {
    {"space", ' '},
    {"exclam", '!'},
    {"quotedbl", '"'},
    {"numbersign", '#'},
    {"dollar", '$'},
    {"percent", '%'},
    {"ampersand", '&'},
    {"apostrophe", '\''},
    {"parenleft", '('},
    {"parenright", ')'},
    {"asterisk", '*'},
    {"plus", '+'},
    {"comma", ','},
    {"minus", '-'},
    {"period", '.'},
    {"slash", '/'},
    {"colon", ':'},
    {"semicolon", ';'},
    {"less", '<'},
    {"equal", '='},
    {"greater", '>'},
    {"question", '?'},
    {"at", '@'},
    {"bracketleft", '['},
    {"backslash", '\\'},
    {"bracketright", ']'},
    {"asciicircum", '^'},
    {"underscore", '_'},
    {"grave", '`'},
    {"braceleft", '{'},
    {"bar", '|'},
    {"braceright", '}'},
    {"asciitilde", '~'},
    {"sterling", 0xA3},
    {"section", 0xA7},
    {"degree", 0xB0},
    {"EuroSign", 0x20AC},
    {"BackSpace", SpecialKeyFlag | (u32) Key::Backspace},
    {"Delete", SpecialKeyFlag | (u32) Key::Delete},
    {"KP_Delete", SpecialKeyFlag | (u32) Key::Delete},
    {"Return", SpecialKeyFlag | (u32) Key::Enter},
    {"KP_Enter", SpecialKeyFlag | (u32) Key::Enter},
    {"Tab", SpecialKeyFlag | (u32) Key::Tab},
    {"ISO_Left_Tab", SpecialKeyFlag | (u32) Key::Tab},
    {"Escape", SpecialKeyFlag | (u32) Key::Escape},
    {"Left", SpecialKeyFlag | (u32) Key::Left},
    {"Right", SpecialKeyFlag | (u32) Key::Right},
    {"Up", SpecialKeyFlag | (u32) Key::Up},
    {"Down", SpecialKeyFlag | (u32) Key::Down},
    {"Home", SpecialKeyFlag | (u32) Key::Home},
    {"End", SpecialKeyFlag | (u32) Key::End},
    {"Prior", SpecialKeyFlag | (u32) Key::PageUp},
    {"Next", SpecialKeyFlag | (u32) Key::PageDown},
};

struct NumericSymbol
{
    u32 keysym;
    u32 value;
};

static const NumericSymbol SpecialKeysyms[] = {
    {0xff08, SpecialKeyFlag | (u32) Key::Backspace},
    {0xff09, SpecialKeyFlag | (u32) Key::Tab},
    {0xfe20, SpecialKeyFlag | (u32) Key::Tab},
    {0xff0d, SpecialKeyFlag | (u32) Key::Enter},
    {0xff8d, SpecialKeyFlag | (u32) Key::Enter},
    {0xff1b, SpecialKeyFlag | (u32) Key::Escape},
    {0xffff, SpecialKeyFlag | (u32) Key::Delete},
    {0xff9f, SpecialKeyFlag | (u32) Key::Delete},
    {0xff50, SpecialKeyFlag | (u32) Key::Home},
    {0xff51, SpecialKeyFlag | (u32) Key::Left},
    {0xff52, SpecialKeyFlag | (u32) Key::Up},
    {0xff53, SpecialKeyFlag | (u32) Key::Right},
    {0xff54, SpecialKeyFlag | (u32) Key::Down},
    {0xff55, SpecialKeyFlag | (u32) Key::PageUp},
    {0xff56, SpecialKeyFlag | (u32) Key::PageDown},
    {0xff57, SpecialKeyFlag | (u32) Key::End},
    {0xff80, ' '},
    {0xffaa, '*'},
    {0xffab, '+'},
    {0xffac, ','},
    {0xffad, '-'},
    {0xffae, '.'},
    {0xffaf, '/'},
    {0xffbd, '='},
};

// Numeric keysyms, as xkbcommon writes them when serializing keymaps.
static u32
NumericKeysymValue (u32 keysym)
{
    usize i;

    if ((keysym >= 0x20 && keysym <= 0x7e) || (keysym >= 0xa0 && keysym <= 0xff))
    {
        return keysym;        // Latin-1 keysyms equal their code points.
    }
    if (keysym >= 0x01000100 && keysym <= 0x0110ffff)
    {
        return keysym - 0x01000000;
    }
    if (keysym >= 0xffb0 && keysym <= 0xffb9)
    {
        return '0' + (keysym - 0xffb0);
    }
    if (keysym == 0x20ac)
    {
        return 0x20AC;
    }
    for (i = 0; i < sizeof (SpecialKeysyms) / sizeof (SpecialKeysyms[0]); i++)
    {
        if (SpecialKeysyms[i].keysym == keysym)
        {
            return SpecialKeysyms[i].value;
        }
    }
    return 0;
}

u32
KeysymValue (rt::StrView name)
{
    usize      i;
    rt::String hex;

    if (name.size == 1 && (u8) name.data[0] < 0x80)
    {
        return (u8) name.data[0];
    }
    if (name.size > 2 && name.data[0] == '0' && (name.data[1] == 'x' || name.data[1] == 'X'))
    {
        hex = rt::String::From (name.Sub (2, name.size));
        return NumericKeysymValue ((u32) strtoul (hex.CStr (), nullptr, 16));
    }
    if (name.size >= 5 && name.data[0] == 'U')
    {
        hex = rt::String::From (name.Sub (1, name.size));
        return (u32) strtoul (hex.CStr (), nullptr, 16);
    }
    for (i = 0; i < sizeof (SymbolNames) / sizeof (SymbolNames[0]); i++)
    {
        if (name.Equals (SymbolNames[i].name))
        {
            return SymbolNames[i].value;
        }
    }
    return 0;
}

// A minimal tokenizer over the keymap text: identifiers, <names>, "strings", and punctuation.
struct Tokenizer
{
    rt::StrView text;
    usize       position;

    rt::StrView Next ();
};

rt::StrView
Tokenizer::Next ()
{
    usize start;
    char  c;

    while (position < text.size)
    {
        c = text.data[position];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        {
            position++;
            continue;
        }
        if (c == '/' && position + 1 < text.size && text.data[position + 1] == '/')
        {
            while (position < text.size && text.data[position] != '\n')
            {
                position++;
            }
            continue;
        }
        break;
    }
    if (position >= text.size)
    {
        return rt::StrView ();
    }
    start = position;
    c     = text.data[position];
    if (c == '<')
    {
        while (position < text.size && text.data[position] != '>')
        {
            position++;
        }
        position++;
        return text.Sub (start, position - start);
    }
    if (c == '"')
    {
        position++;
        while (position < text.size && text.data[position] != '"')
        {
            position++;
        }
        position++;
        return text.Sub (start, position - start);
    }
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
    {
        while (position < text.size)
        {
            c = text.data[position];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            {
                break;
            }
            position++;
        }
        return text.Sub (start, position - start);
    }
    position++;
    return text.Sub (start, 1);
}

struct NamedCode
{
    rt::String name;
    u32        code;
};

static u32
FindCode (const rt::Vec<NamedCode> & codes, rt::StrView name)
{
    usize i;

    for (i = 0; i < codes.Size (); i++)
    {
        if (codes[i].name.View ().Equals (name))
        {
            return codes[i].code;
        }
    }
    return 0;
}

void
Keymap::Load (rt::StrView text)
{
    Tokenizer          tokens;
    rt::StrView        token;
    rt::StrView        name;
    rt::Vec<NamedCode> codes;
    NamedCode          entry;
    rt::String         number;
    u32                code;
    i32                section;        // 1 = keycodes, 2 = symbols
    i32                depth;
    i32                level;
    u32                value;
    rt::StrView        alias;
    i32                mapped;

    LoadUsFallback ();
    tokens.text     = text;
    tokens.position = 0;
    section         = 0;
    depth           = 0;
    mapped          = 0;
    while (true)
    {
        token = tokens.Next ();
        if (token.Empty ())
        {
            break;
        }
        if (token.Equals ("{"))
        {
            depth++;
            continue;
        }
        if (token.Equals ("}"))
        {
            depth--;
            if (depth == 0)
            {
                section = 0;
            }
            continue;
        }
        if (depth == 1 && token.Equals ("xkb_keycodes"))
        {
            section = 1;
            continue;
        }
        if (depth == 1 && token.Equals ("xkb_symbols"))
        {
            section = 2;
            continue;
        }
        if (section == 1 && depth == 2 && token.StartsWith ("<"))
        {
            // <NAME> = 38;
            name  = token;
            token = tokens.Next ();
            if (!token.Equals ("="))
            {
                continue;
            }
            token      = tokens.Next ();
            number     = rt::String::From (token);
            entry.name = rt::String::From (name);
            entry.code = (u32) strtoul (number.CStr (), nullptr, 10);
            codes.Push (rt::Move (entry));
            continue;
        }
        if (section == 1 && depth == 2 && token.Equals ("alias"))
        {
            // alias <AC12> = <BKSL>;
            alias = tokens.Next ();
            tokens.Next ();
            name       = tokens.Next ();
            entry.name = rt::String::From (alias);
            entry.code = FindCode (codes, name);
            codes.Push (rt::Move (entry));
            continue;
        }
        if (section == 2 && depth == 2 && token.Equals ("key"))
        {
            // key <AE01> { ... [ one, exclam, ... ] ... };  The first bracket list is group 1.
            name = tokens.Next ();
            code = FindCode (codes, name);
            while (true)
            {
                token = tokens.Next ();
                if (token.Empty () || token.Equals ("[") || token.Equals ("}"))
                {
                    break;
                }
                if (token.Equals ("{"))
                {
                    depth++;
                }
                if (token.Equals ("symbols") || token.Equals ("actions"))
                {
                    // symbols[Group1]= [ ... ] names the group; actions[...] lists are skipped.
                    alias = token;
                    while (!token.Empty () && !token.Equals ("]"))
                    {
                        token = tokens.Next ();
                    }
                    tokens.Next ();        // "="
                    if (alias.Equals ("actions"))
                    {
                        while (!token.Empty () && !token.Equals ("[") && !token.Equals ("}"))
                        {
                            token = tokens.Next ();
                        }
                        while (!token.Empty () && !token.Equals ("]"))
                        {
                            token = tokens.Next ();
                        }
                    }
                }
            }
            if (!token.Equals ("["))
            {
                if (token.Equals ("}"))
                {
                    depth--;
                }
                continue;
            }
            level = 0;
            while (true)
            {
                token = tokens.Next ();
                if (token.Empty () || token.Equals ("]"))
                {
                    break;
                }
                if (token.Equals (","))
                {
                    level++;
                    continue;
                }
                value = KeysymValue (token);
                if (code > 0 && code < keys.Size () && value != 0)
                {
                    if (level == 0)
                    {
                        keys[code].level1 = value;
                        keys[code].level2 = value;
                        mapped++;
                    }
                    else if (level == 1)
                    {
                        keys[code].level2 = value;
                    }
                }
            }
        }
    }
    rt::LogDebug ("keymap: %d keys mapped from the compositor's layout", mapped);
}

void
Keymap::LoadUsFallback ()
{
    // Evdev codes for the US layout rows, with their shifted counterparts.
    static const char Row1[]      = "1234567890-=";
    static const char Row1Shift[] = "!@#$%^&*()_+";
    static const char Row2[]      = "qwertyuiop[]";
    static const char Row2Shift[] = "QWERTYUIOP{}";
    static const char Row3[]      = "asdfghjkl;'`";
    static const char Row3Shift[] = "ASDFGHJKL:\"~";
    static const char Row4[]      = "\\zxcvbnm,./";
    static const char Row4Shift[] = "|ZXCVBNM<>?";
    u32               i;

    keys.Clear ();
    keys.Resize (256);
    memset (keys.Data (), 0, keys.Size () * sizeof (KeySymbols));
    for (i = 0; i < 12; i++)
    {
        keys[2 + i + 8].level1  = (u8) Row1[i];
        keys[2 + i + 8].level2  = (u8) Row1Shift[i];
        keys[16 + i + 8].level1 = (u8) Row2[i];
        keys[16 + i + 8].level2 = (u8) Row2Shift[i];
        keys[30 + i + 8].level1 = (u8) Row3[i];
        keys[30 + i + 8].level2 = (u8) Row3Shift[i];
    }
    for (i = 0; i < 11; i++)
    {
        keys[43 + i + 8].level1 = (u8) Row4[i];
        keys[43 + i + 8].level2 = (u8) Row4Shift[i];
    }
    keys[57 + 8].level1 = keys[57 + 8].level2 = ' ';
    keys[14 + 8].level1 = keys[14 + 8].level2 = SpecialKeyFlag | (u32) Key::Backspace;
    keys[15 + 8].level1 = keys[15 + 8].level2 = SpecialKeyFlag | (u32) Key::Tab;
    keys[28 + 8].level1 = keys[28 + 8].level2 = SpecialKeyFlag | (u32) Key::Enter;
    keys[96 + 8].level1 = keys[96 + 8].level2 = SpecialKeyFlag | (u32) Key::Enter;
    keys[1 + 8].level1 = keys[1 + 8].level2 = SpecialKeyFlag | (u32) Key::Escape;
    keys[111 + 8].level1 = keys[111 + 8].level2 = SpecialKeyFlag | (u32) Key::Delete;
    keys[105 + 8].level1 = keys[105 + 8].level2 = SpecialKeyFlag | (u32) Key::Left;
    keys[106 + 8].level1 = keys[106 + 8].level2 = SpecialKeyFlag | (u32) Key::Right;
    keys[103 + 8].level1 = keys[103 + 8].level2 = SpecialKeyFlag | (u32) Key::Up;
    keys[108 + 8].level1 = keys[108 + 8].level2 = SpecialKeyFlag | (u32) Key::Down;
    keys[102 + 8].level1 = keys[102 + 8].level2 = SpecialKeyFlag | (u32) Key::Home;
    keys[107 + 8].level1 = keys[107 + 8].level2 = SpecialKeyFlag | (u32) Key::End;
    keys[104 + 8].level1 = keys[104 + 8].level2 = SpecialKeyFlag | (u32) Key::PageUp;
    keys[109 + 8].level1 = keys[109 + 8].level2 = SpecialKeyFlag | (u32) Key::PageDown;
}

void
Keymap::Translate (u32 evdev_code, bool shift, bool caps_lock, Key * key, u32 * codepoint) const
{
    u32        code;
    u32        value;
    KeySymbols symbols;

    *key       = Key::None;
    *codepoint = 0;
    code       = evdev_code + 8;
    if (code >= keys.Size ())
    {
        return;
    }
    symbols = keys[code];
    value   = shift ? symbols.level2 : symbols.level1;
    // Caps Lock only affects letters.
    if (caps_lock && symbols.level1 >= 'a' && symbols.level1 <= 'z')
    {
        value = shift ? symbols.level1 : symbols.level2;
    }
    if (value == 0)
    {
        return;
    }
    if ((value & SpecialKeyFlag) != 0)
    {
        *key = (Key) (value & ~SpecialKeyFlag);
        return;
    }
    *key       = Key::Character;
    *codepoint = value;
}

}        // namespace ui
