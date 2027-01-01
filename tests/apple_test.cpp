#include "test.h"
#include "apple/gsa.h"
#include "apple/srp.h"
#include "fmt/json.h"
#include "net/http.h"
#include "net/tls.h"
#include "rt/file.h"

#include <string.h>

static bool
BytesEqual (const rt::Bytes & a, const rt::Bytes * b)
{
    return b != nullptr && a.Size () == b->Size () && memcmp (a.Data (), b->Data (), a.Size ()) == 0;
}

// Vectors come from tests/data/make_srp_vectors.py, an independent Python implementation.
void
TestSrpVectors ()
{
    rt::Result<rt::Bytes>  file;
    rt::Result<fmt::Plist> vectors;
    const fmt::Plist *     list;
    const fmt::Plist *     vector;
    usize                  i;
    apple::SrpClient       client;
    rt::Status             status;
    rt::Result<rt::Bytes>  password_key;
    const rt::Bytes *      a;

    CHECK (!net::CryptoInit ().Failed ());
    file    = rt::ReadFile (ILOADER_TEST_DATA "/srp_vectors.plist");
    vectors = fmt::ParsePlist (file.value.Data (), file.value.Size ());
    CHECK (!vectors.Failed ());
    list = vectors.value.Get ("vectors");
    CHECK (list != nullptr && list->Count () == 4);
    for (i = 0; list != nullptr && i < list->Count (); i++)
    {
        vector       = list->At (i);
        password_key = apple::GsaPasswordKey (vector->GetString ("password"), *vector->GetData ("salt"), (u32) vector->GetInteger ("iterations", 0), false);
        CHECK (!password_key.Failed () && BytesEqual (password_key.value, vector->GetData ("password_key")));
        a      = vector->GetData ("a");
        status = client.Start (a->Data (), a->Size ());
        CHECK (!status.Failed ());
        CHECK (BytesEqual (client.public_a, vector->GetData ("A")));
        status = client.ProcessChallenge (vector->GetString ("username"), password_key.value, *vector->GetData ("salt"), *vector->GetData ("B"));
        CHECK (!status.Failed ());
        CHECK (BytesEqual (client.session_key, vector->GetData ("K")));
        CHECK (BytesEqual (client.m1, vector->GetData ("M1")));
        CHECK (client.VerifyServer (*vector->GetData ("M2")));
    }
}

void
TestSrpRejectsBadServer ()
{
    apple::SrpClient client;
    rt::Bytes        zero;
    rt::Bytes        salt;
    rt::Bytes        key;

    CHECK (!net::CryptoInit ().Failed ());
    CHECK (!client.Start (nullptr, 0).Failed ());
    CHECK (client.public_a.Size () > 200);
    zero.Resize (256);
    salt.Resize (16);
    key.Resize (32);
    CHECK (client.ProcessChallenge ("a@b.c", key, salt, zero).Failed ());
}

void
TestJson ()
{
    rt::Result<fmt::Plist> parsed;
    rt::String             written;
    rt::Result<fmt::Plist> reparsed;

    parsed = fmt::ParseJson (" {\"result\": \"Headers\", \"n\": -12, \"r\": 1.5, \"ok\": true, \"none\": null, \"list\": [1, \"two\", {\"k\": \"v\"}], \"esc\": \"a\\\"b\\\\c\\u00e9\\ud83d\\ude00\\n\"} ");
    CHECK (!parsed.Failed ());
    CHECK (parsed.value.GetString ("result").Equals ("Headers"));
    CHECK (parsed.value.GetInteger ("n", 0) == -12);
    CHECK (parsed.value.Get ("r") != nullptr && parsed.value.Get ("r")->real == 1.5);
    CHECK (parsed.value.GetBool ("ok", false));
    CHECK (parsed.value.Get ("none") != nullptr && parsed.value.Get ("none")->Is (fmt::PlistType::None));
    CHECK (parsed.value.Get ("list") != nullptr && parsed.value.Get ("list")->Count () == 3);
    CHECK (parsed.value.GetString ("esc").Equals ("a\"b\\c\xc3\xa9\xf0\x9f\x98\x80\n"));
    written  = fmt::WriteJson (parsed.value);
    reparsed = fmt::ParseJson (written.View ());
    CHECK (!reparsed.Failed () && reparsed.value.GetString ("esc").Equals (parsed.value.GetString ("esc")));
    CHECK (fmt::ParseJson ("{\"a\": }").Failed ());
    CHECK (fmt::ParseJson ("[1, 2").Failed ());
    CHECK (fmt::ParseJson ("{} x").Failed ());
}

// Apple's developer services send gzip bodies; the fixture comes from Python's gzip module.
void
TestGunzip ()
{
    rt::Result<rt::Bytes> file;
    rt::Result<rt::Bytes> plain;
    rt::Bytes             corrupt;

    file = rt::ReadFile (ILOADER_TEST_DATA "/hello.gz");
    CHECK (!file.Failed ());
    plain = net::Gunzip (file.value);
    CHECK (!plain.Failed () && plain.value.Size () == 25 * 20 && rt::BytesView (plain.value).StartsWith ("<plist>hello gzip</plist>"));
    corrupt = rt::BytesClone (file.value);
    corrupt[corrupt.Size () - 6] ^= 0xFF;
    CHECK (net::Gunzip (corrupt).Failed ());
}
