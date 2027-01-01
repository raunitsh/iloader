#include "sign/identity.h"
#include "net/tls.h"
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

rt::Status
SigningIdentity::Load (rt::StrView cert_pem, rt::StrView key_pem)
{
    rt::String pem;
    int        code;

    pem  = rt::String::From (cert_pem);
    code = mbedtls_x509_crt_parse (&chain, (const unsigned char *) pem.CStr (), pem.Size () + 1);
    if (code != 0)
    {
        return rt::Status::Fail (net::TlsError ("parsing signing certificate", code));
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
    int       code;
    rt::Bytes copy;

    if (size > 0 && data[0] == '-')
    {
        copy = rt::BytesFrom (data, size);
        copy.Push (0);
        code = mbedtls_x509_crt_parse (&chain, copy.Data (), copy.Size ());
    }
    else
    {
        code = mbedtls_x509_crt_parse_der (&chain, data, size);
    }
    if (code != 0)
    {
        return rt::Status::Fail (net::TlsError ("parsing chain certificate", code));
    }
    return rt::Status::Ok ();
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
