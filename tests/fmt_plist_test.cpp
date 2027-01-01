#include "test.h"
#include "fmt/plist.h"
#include "rt/file.h"
#include "rt/time.h"

// Both fixtures were written by Python's plistlib from the same dictionary.
static void
CheckSample (const fmt::Plist & root)
{
    const fmt::Plist * list;
    const fmt::Plist * when;
    const rt::Bytes *  blob;
    i64                expected_date;

    CHECK (root.Is (fmt::PlistType::Dict));
    CHECK (root.GetString ("Name").Equals ("iLoader"));
    CHECK (root.GetString ("Unicode").Equals ("caf\xc3\xa9 \xe2\x98\x83 \xf0\x9f\x98\x80"));
    CHECK (root.GetInteger ("Count", 0) == 42);
    CHECK (root.GetInteger ("Negative", 0) == -7);
    CHECK (root.GetInteger ("Big", 0) == 1099511627781LL);
    CHECK (root.Get ("Ratio") != nullptr && root.Get ("Ratio")->real == 0.25);
    CHECK (root.GetBool ("Enabled", false));
    CHECK (!root.GetBool ("Disabled", true));
    blob = root.GetData ("Blob");
    CHECK (blob != nullptr && blob->Size () == 20 && (*blob)[19] == 19);
    when = root.Get ("When");
    CHECK (rt::ParseIso8601 ("2025-01-31T12:00:00Z", &expected_date));
    CHECK (when != nullptr && when->Is (fmt::PlistType::Date) && (i64) when->real == expected_date - rt::AppleEpochOffset);
    list = root.Get ("List");
    CHECK (list != nullptr && list->Count () == 3);
    if (list != nullptr && list->Count () == 3)
    {
        CHECK (list->At (0)->text.View ().Equals ("a"));
        CHECK (list->At (1)->integer == 1);
        CHECK (list->At (2)->GetString ("Inner").Equals ("x < y & z"));
    }
    CHECK (root.Get ("Empty") != nullptr && root.Get ("Empty")->Is (fmt::PlistType::Dict) && root.Get ("Empty")->Count () == 0);
    CHECK (root.Get ("Missing") == nullptr);
}

void
TestPlistParseBinaryFixture ()
{
    rt::Result<rt::Bytes>  file;
    rt::Result<fmt::Plist> parsed;

    file = rt::ReadFile (ILOADER_TEST_DATA "/sample.bplist");
    CHECK (!file.Failed ());
    parsed = fmt::ParsePlist (file.value.Data (), file.value.Size ());
    CHECK (!parsed.Failed ());
    CheckSample (parsed.value);
}

void
TestPlistParseXmlFixture ()
{
    rt::Result<rt::Bytes>  file;
    rt::Result<fmt::Plist> parsed;

    file = rt::ReadFile (ILOADER_TEST_DATA "/sample.xml.plist");
    CHECK (!file.Failed ());
    parsed = fmt::ParsePlist (file.value.Data (), file.value.Size ());
    CHECK (!parsed.Failed ());
    CheckSample (parsed.value);
}

void
TestPlistRoundTrip ()
{
    rt::Result<rt::Bytes>  file;
    rt::Result<fmt::Plist> original;
    rt::String             xml;
    rt::Bytes              binary;
    rt::Result<fmt::Plist> reparsed;

    file     = rt::ReadFile (ILOADER_TEST_DATA "/sample.bplist");
    original = fmt::ParsePlist (file.value.Data (), file.value.Size ());
    CHECK (!original.Failed ());

    xml      = fmt::WritePlistXml (original.value);
    reparsed = fmt::ParsePlist ((const u8 *) xml.CStr (), xml.Size ());
    CHECK (!reparsed.Failed ());
    CheckSample (reparsed.value);

    binary   = fmt::WritePlistBinary (original.value);
    reparsed = fmt::ParsePlist (binary.Data (), binary.Size ());
    CHECK (!reparsed.Failed ());
    CheckSample (reparsed.value);
}

void
TestPlistEditing ()
{
    fmt::Plist dict;
    fmt::Plist copy;

    dict = fmt::Plist::MakeDict ();
    dict.Set ("A", fmt::Plist::MakeInteger (1));
    dict.Set ("B", fmt::Plist::MakeString ("two"));
    dict.Set ("A", fmt::Plist::MakeInteger (3));
    CHECK (dict.Count () == 2);
    CHECK (dict.GetInteger ("A", 0) == 3);
    copy = dict.Clone ();
    dict.Remove ("A");
    CHECK (dict.Count () == 1);
    CHECK (dict.Get ("A") == nullptr);
    CHECK (copy.GetInteger ("A", 0) == 3);
    CHECK (copy.GetString ("B").Equals ("two"));
}

void
TestPlistRejectsMalformed ()
{
    const char * const     bad_xml[] = {"<plist><dict><key>a</key></dict></plist>", "<plist><dict><string>x</string></dict></plist>", "<plist><integer>12x</integer></plist>", "<plist><array><string>unterminated</array></plist>", "", "bplist00"};
    usize                  i;
    rt::Result<fmt::Plist> parsed;
    rt::Result<rt::Bytes>  file;

    for (i = 0; i < sizeof (bad_xml) / sizeof (bad_xml[0]); i++)
    {
        parsed = fmt::ParsePlist ((const u8 *) bad_xml[i], rt::StrView (bad_xml[i]).Size ());
        CHECK (parsed.Failed ());
    }
    // Every truncation of a valid binary plist must fail cleanly rather than read out of bounds.
    file = rt::ReadFile (ILOADER_TEST_DATA "/sample.bplist");
    for (i = 0; i + 1 < file.value.Size (); i++)
    {
        parsed = fmt::ParsePlist (file.value.Data (), i);
        CHECK (parsed.Failed ());
    }
}
