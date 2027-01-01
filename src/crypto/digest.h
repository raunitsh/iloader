#pragma once

#include "rt/bytes.h"
#include "rt/result.h"

namespace crypto
{

static const usize Sha1Size   = 20;
static const usize Sha256Size = 32;
static const usize Sha512Size = 64;

void Sha1 (const void * data, usize size, u8 out[Sha1Size]);
void Sha256 (const void * data, usize size, u8 out[Sha256Size]);
void Sha512 (const void * data, usize size, u8 out[Sha512Size]);

void       HmacSha256 (const void * key, usize key_size, const void * data, usize size, u8 out[Sha256Size]);
rt::Status Pbkdf2Sha256 (const void * password, usize password_size, const void * salt, usize salt_size, u32 iterations, u8 * out, usize out_size);

// AES-256-CBC with PKCS#7 padding removed on decrypt.
rt::Result<rt::Bytes> AesCbcDecrypt (const u8 key[32], const u8 iv[16], const u8 * data, usize size);
// AES-GCM; ciphertext and tag are returned/consumed as ciphertext||tag.
rt::Result<rt::Bytes> AesGcmEncrypt (const u8 * key, usize key_size, const u8 * iv, usize iv_size, const u8 * aad, usize aad_size, const u8 * plain, usize plain_size);
rt::Result<rt::Bytes> AesGcmDecrypt (const u8 * key, usize key_size, const u8 * iv, usize iv_size, const u8 * aad, usize aad_size, const u8 * sealed, usize sealed_size);

}        // namespace crypto
