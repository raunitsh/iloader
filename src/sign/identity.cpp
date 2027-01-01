#include "sign/identity.h"
#include "net/tls.h"
#include "rt/encoding.h"
#include "rt/time.h"

#include <mbedtls/oid.h>
#include <string.h>

namespace sign
{

static const char OidOrgUnit[]    = "\x55\x04\x0B";
static const char OidCommonName[] = "\x55\x04\x03";

SigningIdentity::SigningIdentity ()
{
    mbedtls_x509_crt_init (&chain);
    mbedtls_pk_init (&key);
}

SigningIdentity::~SigningIdentity ()
{
    mbedtls_x509_crt_free (&chain);
    mbedtls_pk_free (&key);
}

rt::String
NameAttribute (const mbedtls_x509_name * name, const char * oid_der, usize oid_size)
{
    while (name != nullptr)
    {
        if (name->oid.len == oid_size && memcmp (name->oid.p, oid_der, oid_size) == 0)
        {
            return rt::String::From (rt::StrView ((const char *) name->val.p, name->val.len));
        }
        name = name->next;
    }
    return rt::String ();
}

// Apple's certificates mark their own extensions (OID arc 1.2.840.113635.100, e.g. "Apple
// development certificate") critical. mbedTLS rejects unknown critical extensions, so those
// are accepted here; anything else unknown is still refused.
static int
AcceptAppleExtensions (void * ctx, mbedtls_x509_crt const * crt, mbedtls_x509_buf const * oid, int critical, const unsigned char * p, const unsigned char * end)
{
    static const u8 AppleArc[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x63, 0x64};

    (void) ctx;
    (void) crt;
    (void) p;
    (void) end;
    if (oid->len >= sizeof (AppleArc) && memcmp (oid->p, AppleArc, sizeof (AppleArc)) == 0)
    {
        return 0;
    }
    return critical ? MBEDTLS_ERR_X509_INVALID_EXTENSIONS : 0;
}

static rt::Status
ParseCertificateDer (mbedtls_x509_crt * chain, const u8 * der, usize size)
{
    int code;

    code = mbedtls_x509_crt_parse_der_with_ext_cb (chain, der, size, 1, AcceptAppleExtensions, nullptr);
    if (code != 0)
    {
        return rt::Status::Fail (net::TlsError ("parsing certificate", code));
    }
    return rt::Status::Ok ();
}

// Every "-----BEGIN CERTIFICATE-----" block in pem, in order.
static rt::Status
ParseCertificatesPem (mbedtls_x509_crt * chain, rt::StrView pem)
{
    static const char     Begin[] = "-----BEGIN CERTIFICATE-----";
    static const char     End[]   = "-----END CERTIFICATE-----";
    isize                 start;
    isize                 finish;
    rt::Result<rt::Bytes> der;
    rt::Status            status;
    usize                 count;

    count = 0;
    while (true)
    {
        start = pem.Find (Begin);
        if (start < 0)
        {
            break;
        }
        pem    = pem.Sub ((usize) start + sizeof (Begin) - 1, pem.size);
        finish = pem.Find (End);
        if (finish < 0)
        {
            return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Parse, "unterminated PEM certificate"));
        }
        der = rt::Base64Decode (pem.Sub (0, (usize) finish));
        if (der.Failed ())
        {
            return rt::Status::Fail (der.error);
        }
        status = ParseCertificateDer (chain, der.value.Data (), der.value.Size ());
        if (status.Failed ())
        {
            return status;
        }
        pem = pem.Sub ((usize) finish + sizeof (End) - 1, pem.size);
        count++;
    }
    if (count == 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Parse, "no certificate found"));
    }
    return rt::Status::Ok ();
}

rt::Status
SigningIdentity::Load (rt::StrView cert_pem, rt::StrView key_pem)
{
    rt::String pem;
    int        code;
    rt::Status status;

    status = ParseCertificatesPem (&chain, cert_pem);
    if (status.Failed ())
    {
        return status;
    }
    pem  = rt::String::From (key_pem);
    code = mbedtls_pk_parse_key (&key, (const unsigned char *) pem.CStr (), pem.Size () + 1, nullptr, 0, mbedtls_ctr_drbg_random, net::SharedRandom ());
    if (code != 0)
    {
        return rt::Status::Fail (net::TlsError ("parsing signing key", code));
    }
    code = mbedtls_pk_check_pair (&chain.pk, &key, mbedtls_ctr_drbg_random, net::SharedRandom ());
    if (code != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "the private key does not match the certificate"));
    }
    team_id     = NameAttribute (&chain.subject, OidOrgUnit, 3);
    common_name = NameAttribute (&chain.subject, OidCommonName, 3);
    return rt::Status::Ok ();
}

rt::Status
SigningIdentity::AddChainCertificate (const u8 * data, usize size)
{
    if (size > 0 && data[0] == '-')
    {
        return ParseCertificatesPem (&chain, rt::StrView ((const char *) data, size));
    }
    return ParseCertificateDer (&chain, data, size);
}

rt::Status
ProvisioningProfile::Parse (const u8 * data, usize size)
{
    rt::StrView            whole;
    isize                  start;
    isize                  end;
    rt::Result<fmt::Plist> parsed;
    const fmt::Plist *     value;
    const fmt::Plist *     entitlements;
    const fmt::Plist *     teams;

    raw   = rt::BytesFrom (data, size);
    whole = rt::StrView ((const char *) data, size);
    // The plist is the CMS content, stored uncompressed between these markers.
    start = whole.Find ("<?xml");
    end   = whole.Find ("</plist>");
    if (start < 0 || end < start)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Parse, "not a provisioning profile"));
    }
    parsed = fmt::ParsePlist (data + start, (usize) (end - start) + 8);
    if (parsed.Failed ())
    {
        return rt::Status::Fail (parsed.error);
    }
    plist = rt::Move (parsed.value);
    name  = rt::String::From (plist.GetString ("Name"));
    uuid  = rt::String::From (plist.GetString ("UUID"));
    teams = plist.Get ("TeamIdentifier");
    if (teams != nullptr && teams->Count () > 0)
    {
        team_id = teams->At (0)->text.Clone ();
    }
    entitlements = plist.Get ("Entitlements");
    if (entitlements != nullptr)
    {
        application_identifier = rt::String::From (entitlements->GetString ("application-identifier"));
    }
    value      = plist.Get ("ExpirationDate");
    expiration = value != nullptr && value->Is (fmt::PlistType::Date) ? (i64) value->real + rt::AppleEpochOffset : 0;
    return rt::Status::Ok ();
}

const fmt::Plist *
ProvisioningProfile::Entitlements () const
{
    return plist.Get ("Entitlements");
}

rt::StrView
ProvisioningProfile::BundleIdPattern () const
{
    rt::StrView id;

    id = application_identifier.View ();
    if (id.StartsWith (team_id.View ()) && id.size > team_id.Size () + 1)
    {
        return id.Sub (team_id.Size () + 1, id.size);
    }
    return id;
}

bool
ProvisioningProfile::HasDevice (rt::StrView udid) const
{
    const fmt::Plist * devices;
    usize              i;

    devices = plist.Get ("ProvisionedDevices");
    if (devices == nullptr)
    {
        return false;
    }
    for (i = 0; i < devices->Count (); i++)
    {
        if (devices->At (i)->text.View ().Equals (udid))
        {
            return true;
        }
    }
    return false;
}

}        // namespace sign
