#include "test.h"
#include "rt/encoding.h"
#include "rt/time.h"

void
TestBase64 ()
{
    rt::String            encoded;
    rt::Result<rt::Bytes> decoded;
    const char            text[] = "any carnal pleas";
    usize                 length;

    // RFC 4648 test vectors, each prefix length covers one padding case.
    encoded = rt::Base64Encode ((const u8 *) "foobar", 6);
    CHECK (encoded.View ().Equals ("Zm9vYmFy"));
    encoded = rt::Base64Encode ((const u8 *) "fooba", 5);
    CHECK (encoded.View ().Equals ("Zm9vYmE="));
    encoded = rt::Base64Encode ((const u8 *) "foob", 4);
    CHECK (encoded.View ().Equals ("Zm9vYg=="));
    encoded = rt::Base64UrlEncode ((const u8 *) "\xfb\xff", 2);
    CHECK (encoded.View ().Equals ("-_8"));

    for (length = 0; length < sizeof (text); length++)
    {
        encoded = rt::Base64Encode ((const u8 *) text, length);
        decoded = rt::Base64Decode (encoded.View ());
        CHECK (!decoded.Failed ());
        CHECK (rt::BytesView (decoded.value).Equals (rt::StrView (text, length)));
    }
    decoded = rt::Base64Decode ("Zm9v\n YmFy");
    CHECK (!decoded.Failed () && rt::BytesView (decoded.value).Equals ("foobar"));
    decoded = rt::Base64Decode ("Zm9v*");
    CHECK (decoded.Failed ());
}

void
TestHex ()
{
    rt::String            encoded;
    rt::Result<rt::Bytes> decoded;

    encoded = rt::HexEncode ((const u8 *) "\x00\xab\xff", 3);
    CHECK (encoded.View ().Equals ("00abff"));
    decoded = rt::HexDecode ("00ABff");
    CHECK (!decoded.Failed () && decoded.value.Size () == 3 && decoded.value[1] == 0xab);
    CHECK (rt::HexDecode ("abc").Failed ());
    CHECK (rt::HexDecode ("zz").Failed ());
}

void
TestIso8601 ()
{
    i64        seconds;
    rt::String formatted;

    CHECK (rt::ParseIso8601 ("2001-01-01T00:00:00Z", &seconds));
    CHECK (seconds == rt::AppleEpochOffset);
    CHECK (rt::ParseIso8601 ("2025-06-15T08:30:45.123Z", &seconds));
    formatted = rt::FormatIso8601 (seconds);
    CHECK (formatted.View ().Equals ("2025-06-15T08:30:45Z"));
    CHECK (!rt::ParseIso8601 ("2025-06-15", &seconds));
    CHECK (!rt::ParseIso8601 ("2025-06-15Tab:30:45Z", &seconds));
}
