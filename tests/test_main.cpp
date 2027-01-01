#include "test.h"
#include "rt/str.h"

#include <stdio.h>

typedef void (*TestFunction) ();

struct TestCase
{
    const char * name;
    TestFunction run;
};

static const TestCase AllTests[] = {
    {"vec.push_and_index", TestVecPushAndIndex},
    {"vec.move_only_elements", TestVecMoveOnlyElements},
    {"vec.resize_pop_remove", TestVecResizePopRemove},
    {"vec.push_alias_during_grow", TestVecPushAliasDuringGrow},
    {"str.view_basics", TestStrViewBasics},
    {"str.view_sub", TestStrViewSub},
    {"str.append_and_format", TestStringAppendAndFormat},
    {"str.move_and_clone", TestStringMoveAndClone},
    {"sort.small", TestSortSmall},
    {"sort.large", TestSortLarge},
    {"sort.by_key", TestSortByKey},
    {"result.ok_and_fail", TestResultOkAndFail},
    {"loop.pipe_readable", TestLoopPipeReadable},
    {"loop.one_shot_timer", TestLoopOneShotTimer},
    {"loop.repeating_timer_cancel", TestLoopRepeatingTimerCancel},
    {"fmt.plist_binary_fixture", TestPlistParseBinaryFixture},
    {"fmt.plist_xml_fixture", TestPlistParseXmlFixture},
    {"fmt.plist_round_trip", TestPlistRoundTrip},
    {"fmt.plist_editing", TestPlistEditing},
    {"fmt.plist_rejects_malformed", TestPlistRejectsMalformed},
    {"rt.base64", TestBase64},
    {"rt.hex", TestHex},
    {"rt.iso8601", TestIso8601},
    {"rt.file_round_trip", TestFileRoundTrip},
    {"rt.path_helpers", TestPathHelpers},
    {"fmt.crc32", TestCrc32},
    {"fmt.deflate_round_trip", TestDeflateRoundTrip},
    {"fmt.inflate_rejects_garbage", TestInflateRejectsGarbage},
    {"fmt.zip_round_trip", TestZipRoundTrip},
    {"fmt.zip_reads_python_archive", TestZipReadsPythonArchive},
    {"sign.der_entitlements", TestDerEntitlements},
    {"sign.package", TestSignPackage},
    {"sign.identity_apple_extension", TestIdentityWithAppleExtension},
    {"apple.srp_vectors", TestSrpVectors},
    {"apple.srp_rejects_bad_server", TestSrpRejectsBadServer},
    {"fmt.json", TestJson},
    {"net.gunzip", TestGunzip},
    {"ui.font_glyph_bounds", TestFontGlyphBounds},
    {"ui.keymap_parse", TestKeymapParse},
    {"ui.keymap_from_compositor", TestKeymapFromCompositor},
    {"ui.canvas_clip", TestCanvasClip},
};

static i32 failed_checks;

void
TestCheck (bool passed, const char * expression, const char * file, i32 line)
{
    if (passed)
    {
        return;
    }
    failed_checks++;
    fprintf (stderr, "    %s:%d: CHECK failed: %s\n", file, line, expression);
}

// Usage: iloader-tests [substring]  runs the tests whose name contains substring.
int
main (int argc, char ** argv)
{
    rt::StrView filter;
    usize       i;
    usize       ran;
    i32         failed_tests;
    i32         before;

    ran          = 0;
    failed_tests = 0;
    if (argc > 1)
    {
        filter = rt::StrView (argv[1]);
    }
    for (i = 0; i < sizeof (AllTests) / sizeof (AllTests[0]); i++)
    {
        if (!filter.Empty () && rt::StrView (AllTests[i].name).Find (filter) < 0)
        {
            continue;
        }
        before = failed_checks;
        AllTests[i].run ();
        ran++;
        if (failed_checks != before)
        {
            failed_tests++;
            fprintf (stderr, "FAIL %s\n", AllTests[i].name);
        }
        else
        {
            fprintf (stderr, "ok   %s\n", AllTests[i].name);
        }
    }
    fprintf (stderr, "%zu tests, %d failed\n", ran, failed_tests);
    return failed_tests == 0 ? 0 : 1;
}
