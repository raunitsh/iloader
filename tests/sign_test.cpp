#include "test.h"
#include "fmt/inflate.h"
#include "fmt/zip.h"
#include "net/tls.h"
#include "rt/file.h"
#include "sign/bundle.h"
#include "sign/codesign.h"

#include <string.h>

void
TestCrc32 ()
{
    CHECK (fmt::Crc32 ((const u8 *) "123456789", 9) == 0xCBF43926u);
    CHECK (fmt::Crc32 (nullptr, 0) == 0);
}

static void
CheckDeflateRoundTrip (const u8 * data, usize size)
{
    rt::Bytes             packed;
    rt::Result<rt::Bytes> unpacked;

    packed   = fmt::Deflate (data, size);
    unpacked = fmt::Inflate (packed.Data (), packed.Size (), size);
    CHECK (!unpacked.Failed ());
    CHECK (unpacked.value.Size () == size);
    CHECK (size == 0 || memcmp (unpacked.value.Data (), data, size) == 0);
}

void
TestDeflateRoundTrip ()
{
    rt::Bytes data;
    u32       state;
    usize     i;

    CheckDeflateRoundTrip ((const u8 *) "", 0);
    CheckDeflateRoundTrip ((const u8 *) "a", 1);
    CheckDeflateRoundTrip ((const u8 *) "abcabcabcabcabcabcabcabcabc", 27);
    state = 1;
    for (i = 0; i < 200000; i++)
    {
        state = state * 1664525u + 1013904223u;
        // Mostly repetitive with noise, so both literals and long matches occur.
        data.Push (i % 1000 < 700 ? (u8) (i % 61) : (u8) (state >> 24));
    }
    CheckDeflateRoundTrip (data.Data (), data.Size ());
    CHECK (fmt::Deflate (data.Data (), data.Size ()).Size () < data.Size ());
}

void
TestInflateRejectsGarbage ()
{
    const u8 garbage[] = {0xFF, 0xFF, 0xFF, 0x00, 0x12};

    CHECK (fmt::Inflate (garbage, sizeof (garbage), 0).Failed ());
    CHECK (fmt::Inflate (garbage, 0, 0).Failed ());
}

void
TestZipRoundTrip ()
{
    fmt::ZipWriter        writer;
    rt::Bytes             archive;
    fmt::ZipReader        reader;
    rt::Status            status;
    rt::Result<rt::Bytes> contents;
    rt::Bytes             big;
    usize                 i;

    for (i = 0; i < 10000; i++)
    {
        big.Push ((u8) (i % 7));
    }
    writer.AddFile ("a.txt", (const u8 *) "hello", 5, 0644, false);
    writer.AddFile ("dir/b.bin", big.Data (), big.Size (), 0755, true);
    writer.AddSymlink ("dir/link", "b.bin");
    writer.AddDirectory ("empty");
    archive = writer.Finish ();
    status  = reader.Open (archive.Data (), archive.Size ());
    CHECK (!status.Failed ());
    CHECK (reader.entries.Size () == 4);
    if (reader.entries.Size () != 4)
    {
        return;
    }
    CHECK (reader.entries[0].path.View ().Equals ("a.txt"));
    contents = reader.Extract (reader.entries[0]);
    CHECK (!contents.Failed () && rt::BytesView (contents.value).Equals ("hello"));
    CHECK (reader.entries[1].method == 8);
    CHECK ((reader.entries[1].mode & 0777) == 0755);
    contents = reader.Extract (reader.entries[1]);
    CHECK (!contents.Failed () && contents.value.Size () == big.Size () && memcmp (contents.value.Data (), big.Data (), big.Size ()) == 0);
    CHECK (reader.entries[2].is_symlink);
    CHECK (reader.entries[3].is_directory && reader.entries[3].path.View ().Equals ("empty"));
}

void
TestZipReadsPythonArchive ()
{
    rt::Result<rt::Bytes> file;
    fmt::ZipReader        reader;
    rt::Status            status;
    usize                 i;
    rt::Result<rt::Bytes> contents;

    file   = rt::ReadFile (ILOADER_TEST_DATA "/demo.ipa");
    status = reader.Open (file.value.Data (), file.value.Size ());
    CHECK (!status.Failed ());
    CHECK (reader.entries.Size () == 15);
    for (i = 0; i < reader.entries.Size (); i++)
    {
        contents = reader.Extract (reader.entries[i]);
        CHECK (!contents.Failed ());
    }
}

void
TestDerEntitlements ()
{
    fmt::Plist entitlements;
    fmt::Plist groups;
    rt::Bytes  encoded;
    const u8   expected_simple[] = {0x70, 0x0D, 0x02, 0x01, 0x01, 0xB0, 0x08, 0x30, 0x06, 0x0C, 0x01, 'a', 0x01, 0x01, 0xFF};

    entitlements = fmt::Plist::MakeDict ();
    entitlements.Set ("a", fmt::Plist::MakeBool (true));
    encoded = sign::EncodeDerEntitlements (entitlements);
    CHECK (encoded.Size () == sizeof (expected_simple) && memcmp (encoded.Data (), expected_simple, sizeof (expected_simple)) == 0);

    // Keys come out sorted no matter the insertion order.
    entitlements = fmt::Plist::MakeDict ();
    entitlements.Set ("zeta", fmt::Plist::MakeString ("z"));
    groups = fmt::Plist::MakeArray ();
    groups.Push (fmt::Plist::MakeString ("group.one"));
    entitlements.Set ("alpha", rt::Move (groups));
    encoded = sign::EncodeDerEntitlements (entitlements);
    CHECK (rt::BytesView (encoded).Find ("alpha") < rt::BytesView (encoded).Find ("zeta"));
}

void
TestSignPackage ()
{
    rt::Result<rt::Bytes>                 ipa;
    rt::Result<rt::Bytes>                 cert;
    rt::Result<rt::Bytes>                 key;
    rt::Result<rt::Bytes>                 profile_bytes;
    sign::SigningIdentity                 identity;
    sign::ProvisioningProfile             profile;
    sign::AppPackage                      package;
    rt::Status                            status;
    rt::Vec<sign::BundlePlan>             plans;
    sign::BundlePlan                      plan;
    rt::Result<rt::Vec<sign::BundleInfo>> bundles;
    rt::Bytes                             saved;
    sign::AppPackage                      reloaded;
    const sign::PackageFile *             executable;

    CHECK (!net::CryptoInit ().Failed ());
    ipa           = rt::ReadFile (ILOADER_TEST_DATA "/demo.ipa");
    cert          = rt::ReadFile (ILOADER_TEST_DATA "/test_identity_cert.pem");
    key           = rt::ReadFile (ILOADER_TEST_DATA "/test_identity_key.pem");
    profile_bytes = rt::ReadFile (ILOADER_TEST_DATA "/test.mobileprovision");
    CHECK (!ipa.Failed () && !cert.Failed () && !key.Failed () && !profile_bytes.Failed ());
    status = identity.Load (rt::BytesView (cert.value), rt::BytesView (key.value));
    CHECK (!status.Failed ());
    CHECK (identity.team_id.View ().Equals ("TESTTEAM01"));
    status = profile.Parse (profile_bytes.value.Data (), profile_bytes.value.Size ());
    CHECK (!status.Failed ());
    CHECK (profile.team_id.View ().Equals ("TESTTEAM01"));
    CHECK (profile.BundleIdPattern ().Equals ("com.example.demo"));
    CHECK (profile.expiration > 4000000000LL);

    status = package.Load (ipa.value.Data (), ipa.value.Size ());
    CHECK (!status.Failed ());
    CHECK (package.app_path.View ().Equals ("Payload/Demo.app"));
    plan.path          = rt::String::From ("Payload/Demo.app");
    plan.new_bundle_id = rt::String::From ("dev.test.demo");
    plan.profile       = &profile;
    plan.entitlements  = profile.Entitlements ()->Clone ();
    plans.Push (rt::Move (plan));
    status = sign::SignPackage (&package, identity, plans, nullptr, nullptr);
    CHECK (!status.Failed ());
    CHECK (package.Find ("Payload/Demo.app/Watch/Old.app/Info.plist") == nullptr);
    CHECK (package.Find ("Payload/Demo.app/_CodeSignature/CodeResources") != nullptr);

    saved  = package.Save (true);
    status = reloaded.Load (saved.Data (), saved.Size ());
    CHECK (!status.Failed ());
    bundles = sign::ListBundles (reloaded);
    CHECK (!bundles.Failed () && bundles.value.Size () == 3);
    CHECK (!bundles.Failed () && bundles.value.Last ().bundle_id.View ().Equals ("dev.test.demo"));
    executable = reloaded.Find ("Payload/Demo.app/Demo");
    CHECK (executable != nullptr && sign::IsMachO (executable->data.Data (), executable->data.Size ()));
    CHECK (executable != nullptr && (executable->mode & 0111) != 0);
}

// Apple development certificates carry a critical Apple-specific extension
// (1.2.840.113635.100.6.1.2) that stock mbedTLS refuses; the fixture has the same one.
void
TestIdentityWithAppleExtension ()
{
    rt::Result<rt::Bytes> cert;
    rt::Result<rt::Bytes> key;
    sign::SigningIdentity identity;
    rt::Status            status;

    CHECK (!net::CryptoInit ().Failed ());
    cert = rt::ReadFile (ILOADER_TEST_DATA "/apple_ext_cert.pem");
    key  = rt::ReadFile (ILOADER_TEST_DATA "/apple_ext_key.pem");
    CHECK (!cert.Failed () && !key.Failed ());
    status = identity.Load (rt::BytesView (cert.value), rt::BytesView (key.value));
    CHECK (!status.Failed ());
    CHECK (identity.team_id.View ().Equals ("APPLEEXT01"));
}
