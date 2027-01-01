#include "crypto/digest.h"
#include "net/tls.h"
#include "rt/time.h"
#include "sign/codesign.h"
#include "sign/der.h"

#include <mbedtls/pk.h>
#include <time.h>

namespace sign
{

static const char * const OidSignedData     = "1.2.840.113549.1.7.2";
static const char * const OidData           = "1.2.840.113549.1.7.1";
static const char * const OidSha256         = "2.16.840.1.101.3.4.2.1";
static const char * const OidRsaEncryption  = "1.2.840.113549.1.1.1";
static const char * const OidContentType    = "1.2.840.113549.1.9.3";
static const char * const OidMessageDigest  = "1.2.840.113549.1.9.4";
static const char * const OidSigningTime    = "1.2.840.113549.1.9.5";
static const char * const OidAppleCdHashes  = "1.2.840.113635.100.9.1";        // Plist of truncated cdhashes.
static const char * const OidAppleCdHashes2 = "1.2.840.113635.100.9.2";        // (algorithm, full hash) pairs.

static void
AppendAlgorithm (rt::Bytes * out, const char * oid, bool with_null)
{
    rt::Bytes body;

    der::AppendOid (&body, oid);
    if (with_null)
    {
        body.Push (der::Null);
        body.Push (0);
    }
    der::AppendTlv (out, der::Sequence, body);
}

// Attribute ::= SEQUENCE { type OID, values SET OF ANY } with one value.
static rt::Bytes
MakeAttribute (const char * oid, const rt::Bytes & value)
{
    rt::Bytes body;
    rt::Bytes out;

    der::AppendOid (&body, oid);
    der::AppendTlv (&body, der::Set, value);
    der::AppendTlv (&out, der::Sequence, body);
    return out;
}

static rt::Bytes
SigningTimeValue ()
{
    time_t    now;
    tm        parts;
    char      text[16];
    rt::Bytes out;

    now = time (nullptr);
    gmtime_r (&now, &parts);
    strftime (text, sizeof (text), "%y%m%d%H%M%SZ", &parts);
    der::AppendTlv (&out, der::UtcTime, (const u8 *) text, 13);
    return out;
}

rt::Result<rt::Bytes>
BuildCmsSignature (const rt::Bytes & code_directory, const SigningIdentity & identity)
{
    u8                       cd_hash[crypto::Sha256Size];
    rt::Vec<rt::Bytes>       attributes;
    rt::Bytes                value;
    rt::Bytes                inner;
    fmt::Plist               hashes_plist;
    fmt::Plist               hash_list;
    rt::String               hashes_xml;
    rt::Bytes                signed_attributes;
    u8                       attributes_hash[crypto::Sha256Size];
    u8                       signature[1024];
    size_t                   signature_size;
    int                      code;
    rt::Bytes                signer_info;
    rt::Bytes                signer_body;
    rt::Bytes                certificates;
    rt::Bytes                signed_data;
    rt::Bytes                content_info;
    rt::Bytes                out;
    const mbedtls_x509_crt * cert;

    crypto::Sha256 (code_directory.Data (), code_directory.Size (), cd_hash);

    der::AppendOid (&value, OidData);
    attributes.Push (MakeAttribute (OidContentType, value));

    attributes.Push (MakeAttribute (OidSigningTime, SigningTimeValue ()));

    value.Clear ();
    der::AppendTlv (&value, der::OctetString, cd_hash, crypto::Sha256Size);
    attributes.Push (MakeAttribute (OidMessageDigest, value));

    hash_list = fmt::Plist::MakeArray ();
    hash_list.Push (fmt::Plist::MakeData (cd_hash, 20));
    hashes_plist = fmt::Plist::MakeDict ();
    hashes_plist.Set ("cdhashes", rt::Move (hash_list));
    hashes_xml = fmt::WritePlistXml (hashes_plist);
    value.Clear ();
    der::AppendTlv (&value, der::OctetString, (const u8 *) hashes_xml.CStr (), hashes_xml.Size ());
    attributes.Push (MakeAttribute (OidAppleCdHashes, value));

    inner.Clear ();
    der::AppendOid (&inner, OidSha256);
    der::AppendTlv (&inner, der::OctetString, cd_hash, crypto::Sha256Size);
    value.Clear ();
    der::AppendTlv (&value, der::Sequence, inner);
    attributes.Push (MakeAttribute (OidAppleCdHashes2, value));

    // The signature covers the attributes encoded as a SET OF; the SignerInfo carries the same
    // bytes with the [0] IMPLICIT tag instead.
    der::AppendSetOf (&signed_attributes, der::Set, &attributes);
    crypto::Sha256 (signed_attributes.Data (), signed_attributes.Size (), attributes_hash);
    code = mbedtls_pk_sign (const_cast<mbedtls_pk_context *> (&identity.key), MBEDTLS_MD_SHA256, attributes_hash, crypto::Sha256Size, signature, sizeof (signature), &signature_size, mbedtls_ctr_drbg_random, net::SharedRandom ());
    if (code != 0)
    {
        return rt::Result<rt::Bytes>::Fail (net::TlsError ("signing code directory", code));
    }

    der::AppendSmallInteger (&signer_body, 1);
    inner.Clear ();
    inner.Append (identity.chain.issuer_raw.p, identity.chain.issuer_raw.len);
    der::AppendTlv (&inner, der::Integer, identity.chain.serial.p, identity.chain.serial.len);
    der::AppendTlv (&signer_body, der::Sequence, inner);
    AppendAlgorithm (&signer_body, OidSha256, false);
    signed_attributes[0] = 0xA0;
    signer_body.Append (signed_attributes.Data (), signed_attributes.Size ());
    AppendAlgorithm (&signer_body, OidRsaEncryption, true);
    der::AppendTlv (&signer_body, der::OctetString, signature, signature_size);
    der::AppendTlv (&signer_info, der::Sequence, signer_body);

    for (cert = &identity.chain; cert != nullptr && cert->raw.len > 0; cert = cert->next)
    {
        certificates.Append (cert->raw.p, cert->raw.len);
    }

    der::AppendSmallInteger (&signed_data, 1);
    inner.Clear ();
    AppendAlgorithm (&inner, OidSha256, false);
    der::AppendTlv (&signed_data, der::Set, inner);
    inner.Clear ();
    der::AppendOid (&inner, OidData);
    der::AppendTlv (&signed_data, der::Sequence, inner);
    der::AppendTlv (&signed_data, 0xA0, certificates);
    der::AppendTlv (&signed_data, der::Set, signer_info);

    der::AppendOid (&content_info, OidSignedData);
    inner.Clear ();
    der::AppendTlv (&inner, der::Sequence, signed_data);
    der::AppendTlv (&content_info, 0xA0, inner);
    der::AppendTlv (&out, der::Sequence, content_info);
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

}        // namespace sign
