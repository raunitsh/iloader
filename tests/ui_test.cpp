#include "test.h"
#include "ui/canvas.h"
#include "ui/font.h"
#include "ui/keymap.h"
#include "rt/file.h"

#include <stdio.h>

static void
DumpGlyph (const ui::GlyphBitmap * glyph)
{
    i32 x;
    i32 y;
    u8  value;

    fprintf (stderr, "    glyph %dx%d left %d top %d\n", glyph->width, glyph->height, glyph->left, glyph->top);
    for (y = 0; y < glyph->height; y++)
    {
        fprintf (stderr, "    ");
        for (x = 0; x < glyph->width; x++)
        {
            value = glyph->coverage[(usize) (y * glyph->width + x)];
            fputc (value == 0 ? '.' : (value < 128 ? '+' : '#'), stderr);
        }
        fputc ('\n', stderr);
    }
}

// Nothing of a capital A may appear below the baseline, and its feet must reach it.
void
TestFontGlyphBounds ()
{
    ui::Font                font;
    rt::String              path;
    const ui::GlyphBitmap * glyph;
    i32                     x;
    i32                     y;
    bool                    below;
    const char *            letters;
    usize                   i;

    path = ui::FindSystemFont ("regular");
    CHECK (!path.Empty ());
    CHECK (!font.Load (path.View ()).Failed ());
    letters = "AHTVWAHTVW";
    for (i = 0; letters[i] != '\0'; i++)
    {
        // Several sizes, including large ones where edges land exactly on the bitmap border.
        glyph = font.Glyph (font.GlyphIndex ((u32) letters[i]), i < 5 ? 14 : 84);
        below = false;
        for (y = glyph->top; y < glyph->height; y++)
        {
            for (x = 0; x < glyph->width; x++)
            {
                below = below || glyph->coverage[(usize) (y * glyph->width + x)] > 0;
            }
        }
        CHECK (!below);
        if (below)
        {
            DumpGlyph (glyph);
        }
    }
    // Between the legs of A and the stems of H the bottom rows are hollow. (A rasterizer bug
    // once filled the row just above the baseline there at large sizes.)
    letters = "AHAH";
    for (i = 0; letters[i] != '\0'; i++)
    {
        glyph = font.Glyph (font.GlyphIndex ((u32) letters[i]), i < 2 ? 40 : 84);
        for (y = glyph->top - 3; y < glyph->top; y++)
        {
            CHECK (glyph->coverage[(usize) (y * glyph->width + glyph->width / 2)] == 0);
        }
    }
    // 'g' does descend.
    glyph = font.Glyph (font.GlyphIndex ('g'), 24);
    CHECK (glyph->height > glyph->top + 2);
}

void
TestKeymapParse ()
{
    ui::Keymap keymap;
    ui::Key    key;
    u32        codepoint;
    const char text[] = "xkb_keymap {\n"
                        "xkb_keycodes \"evdev\" {\n minimum = 8; maximum = 255;\n <AE01> = 10;\n <AD01> = 24;\n <AC10> = 47;\n alias <FOO> = <AD01>;\n};\n"
                        "xkb_symbols \"pc+fr\" {\n name[Group1]=\"French\";\n"
                        " key <AE01> { type= \"FOUR_LEVEL\", symbols[Group1]= [ ampersand, 1, onesuperior, exclamdown ] };\n"
                        " key <AD01> { [ a, A ] };\n"
                        " key <AC10> { actions[Group1] = [ NoAction() ], symbols[Group1]= [ m, M ] };\n"
                        "};\n};\n";

    keymap.Load (text);
    keymap.Translate (2, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Character && codepoint == '&');
    keymap.Translate (2, true, false, &key, &codepoint);
    CHECK (key == ui::Key::Character && codepoint == '1');
    keymap.Translate (16, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Character && codepoint == 'a');
    keymap.Translate (16, false, true, &key, &codepoint);
    CHECK (codepoint == 'A');
    keymap.Translate (39, true, false, &key, &codepoint);
    CHECK (codepoint == 'M');
    // Unmapped by this keymap: the US fallback still provides Backspace.
    keymap.Translate (14, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Backspace);
}

// A keymap as KDE (xkbcommon) serializes it, with numeric keysyms.
void
TestKeymapFromCompositor ()
{
    rt::Result<rt::Bytes> file;
    ui::Keymap            keymap;
    ui::Key               key;
    u32                   codepoint;

    file = rt::ReadFile (ILOADER_TEST_DATA "/kde_us.xkb");
    CHECK (!file.Failed ());
    keymap.Load (rt::BytesView (file.value));
    keymap.Translate (2, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Character && codepoint == '1');
    keymap.Translate (2, true, false, &key, &codepoint);
    CHECK (codepoint == '!');
    keymap.Translate (3, true, false, &key, &codepoint);
    CHECK (codepoint == '@');
    keymap.Translate (16, false, false, &key, &codepoint);
    CHECK (codepoint == 'q');
    keymap.Translate (16, true, false, &key, &codepoint);
    CHECK (codepoint == 'Q');
    keymap.Translate (14, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Backspace);
    keymap.Translate (28, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Enter);
    keymap.Translate (105, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Left);
    keymap.Translate (57, false, false, &key, &codepoint);
    CHECK (key == ui::Key::Character && codepoint == ' ');
}

void
TestCanvasClip ()
{
    u32        pixels[16 * 16];
    ui::Canvas canvas;
    usize      i;
    usize      painted;

    canvas.Begin (pixels, 16, 16, 1.0f);
    canvas.Clear (0xFF000000);
    canvas.PushClip (ui::MakeRect (4, 4, 4, 4));
    canvas.FillRect (ui::MakeRect (0, 0, 16, 16), 0xFFFFFFFF);
    canvas.PopClip ();
    painted = 0;
    for (i = 0; i < 256; i++)
    {
        painted += pixels[i] == 0xFFFFFFFF ? 1 : 0;
    }
    CHECK (painted == 16);
    CHECK (pixels[4 * 16 + 4] == 0xFFFFFFFF);
    CHECK (pixels[3 * 16 + 4] == 0xFF000000);
}
