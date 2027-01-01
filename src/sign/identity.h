#pragma once

#include "fmt/plist.h"
#include "rt/bytes.h"
#include "rt/result.h"

#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

namespace sign
{

// A certificate chain (leaf first) and the leaf's private key.
struct SigningIdentity
{
    mbedtls_x509_crt   chain;
    mbedtls_pk_context key;
    rt::String         team_id;            // Leaf subject OU.
    rt::String         common_name;        // Leaf subject CN, e.g. "Apple Development: name (ID)".

    SigningIdentity ();
    SigningIdentity (const SigningIdentity &) = delete;
    ~SigningIdentity ();

    SigningIdentity & operator= (const SigningIdentity &) = delete;

    // cert_pem may hold several certificates: the leaf first, then intermediates.
    rt::Status Load (rt::StrView cert_pem, rt::StrView key_pem);
    // Appends DER or PEM certificates (intermediates/roots) to the chain.
    rt::Status AddChainCertificate (const u8 * data, usize size);
};

// Attribute value for oid (e.g. 2.5.4.11 OU) in an X.509 name, or empty.
rt::String NameAttribute (const mbedtls_x509_name * name, const char * oid_der, usize oid_size);

// A .mobileprovision: a CMS-signed plist.
struct ProvisioningProfile
{
    rt::Bytes  raw;
    fmt::Plist plist;
    rt::String name;
    rt::String uuid;
    rt::String team_id;
    rt::String application_identifier;        // "TEAMID.bundle.id" (may end in "*").
    i64        expiration;                    // Unix seconds.

    rt::Status         Parse (const u8 * data, usize size);
    const fmt::Plist * Entitlements () const;
    // application_identifier without the team prefix.
    rt::StrView BundleIdPattern () const;
    bool        HasDevice (rt::StrView udid) const;
};

}        // namespace sign
