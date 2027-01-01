#include "crypto/digest.h"

#include <mbedtls/aes.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>

namespace crypto
{

static const usize GcmTagSize = 16;

void
Sha1 (const void * data, usize size, u8 out[Sha1Size])
{
    mbedtls_sha1 ((const unsigned char *) data, size, out);
}

void
Sha256 (const void * data, usize size, u8 out[Sha256Size])
{
    mbedtls_sha256 ((const unsigned char *) data, size, out, 0);
}

void
Sha512 (const void * data, usize size, u8 out[Sha512Size])
{
    mbedtls_sha512 ((const unsigned char *) data, size, out, 0);
}

void
HmacSha256 (const void * key, usize key_size, const void * data, usize size, u8 out[Sha256Size])
{
    mbedtls_md_hmac (mbedtls_md_info_from_type (MBEDTLS_MD_SHA256), (const unsigned char *) key, key_size, (const unsigned char *) data, size, out);
}

rt::Status
Pbkdf2Sha256 (const void * password, usize password_size, const void * salt, usize salt_size, u32 iterations, u8 * out, usize out_size)
{
    int code;

    code = mbedtls_pkcs5_pbkdf2_hmac_ext (MBEDTLS_MD_SHA256, (const unsigned char *) password, password_size, (const unsigned char *) salt, salt_size, iterations, (u32) out_size, out);
    if (code != 0)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Other, "PBKDF2 failed"));
    }
    return rt::Status::Ok ();
}

rt::Result<rt::Bytes>
AesCbcDecrypt (const u8 key[32], const u8 iv[16], const u8 * data, usize size)
{
    mbedtls_aes_context aes;
    rt::Bytes           out;
    u8                  chain[16];
    int                 code;
    u8                  padding;
    usize               i;

    if (size == 0 || size % 16 != 0)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Parse, "AES-CBC: ciphertext is not whole blocks"));
    }
    for (i = 0; i < 16; i++)
    {
        chain[i] = iv[i];
    }
    out.Resize (size);
    mbedtls_aes_init (&aes);
    code = mbedtls_aes_setkey_dec (&aes, key, 256);
    if (code == 0)
    {
        code = mbedtls_aes_crypt_cbc (&aes, MBEDTLS_AES_DECRYPT, size, chain, data, out.Data ());
    }
    mbedtls_aes_free (&aes);
    if (code != 0)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Other, "AES-CBC decrypt failed"));
    }
    padding = out.Last ();
    if (padding == 0 || padding > 16)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Parse, "AES-CBC: bad padding"));
    }
    for (i = 0; i < padding; i++)
    {
        if (out[size - 1 - i] != padding)
        {
            return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Parse, "AES-CBC: bad padding"));
        }
    }
    out.Resize (size - padding);
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

rt::Result<rt::Bytes>
AesGcmEncrypt (const u8 * key, usize key_size, const u8 * iv, usize iv_size, const u8 * aad, usize aad_size, const u8 * plain, usize plain_size)
{
    mbedtls_gcm_context gcm;
    rt::Bytes           out;
    int                 code;

    out.Resize (plain_size + GcmTagSize);
    mbedtls_gcm_init (&gcm);
    code = mbedtls_gcm_setkey (&gcm, MBEDTLS_CIPHER_ID_AES, key, (unsigned) (key_size * 8));
    if (code == 0)
    {
        code = mbedtls_gcm_crypt_and_tag (&gcm, MBEDTLS_GCM_ENCRYPT, plain_size, iv, iv_size, aad, aad_size, plain, out.Data (), GcmTagSize, out.Data () + plain_size);
    }
    mbedtls_gcm_free (&gcm);
    if (code != 0)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Other, "AES-GCM encrypt failed"));
    }
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

rt::Result<rt::Bytes>
AesGcmDecrypt (const u8 * key, usize key_size, const u8 * iv, usize iv_size, const u8 * aad, usize aad_size, const u8 * sealed, usize sealed_size)
{
    mbedtls_gcm_context gcm;
    rt::Bytes           out;
    int                 code;
    usize               plain_size;

    if (sealed_size < GcmTagSize)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Parse, "AES-GCM: input shorter than the tag"));
    }
    plain_size = sealed_size - GcmTagSize;
    out.Resize (plain_size);
    mbedtls_gcm_init (&gcm);
    code = mbedtls_gcm_setkey (&gcm, MBEDTLS_CIPHER_ID_AES, key, (unsigned) (key_size * 8));
    if (code == 0)
    {
        code = mbedtls_gcm_auth_decrypt (&gcm, plain_size, iv, iv_size, aad, aad_size, sealed + plain_size, GcmTagSize, sealed, out.Data ());
    }
    mbedtls_gcm_free (&gcm);
    if (code != 0)
    {
        return rt::Result<rt::Bytes>::Fail (rt::MakeError (rt::ErrorKind::Auth, "AES-GCM: authentication failed"));
    }
    return rt::Result<rt::Bytes>::Ok (rt::Move (out));
}

}        // namespace crypto
