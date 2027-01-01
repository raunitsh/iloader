#pragma once

#include "net/stream.h"
#include "rt/str.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

namespace net
{

// Must be called once at startup, before any TLS or PSA crypto use.
rt::Status CryptoInit ();

struct TlsOptions
{
    rt::StrView hostname;               // SNI and certificate name check. Empty for device connections.
    bool        verify_peer;            // Verify against the system CA bundle.
    rt::StrView client_cert_pem;        // Optional client certificate (lockdown pairing certificates).
    rt::StrView client_key_pem;
    bool        tls12_only;
    const u8 *  extra_ca_der;        // An additional trust anchor (e.g. Apple Root CA), or null.
    usize       extra_ca_size;

    TlsOptions ();
};

// A TLS client session layered over another stream. Neither copyable nor movable: mbedTLS
// contexts point at each other.
struct TlsStream : Stream
{
    Stream *                 inner;
    mbedtls_ssl_context      ssl;
    mbedtls_ssl_config       config;
    mbedtls_x509_crt         ca_chain;
    mbedtls_x509_crt         client_cert;
    mbedtls_pk_context       client_key;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context drbg;
    bool                     open;

    TlsStream ();
    TlsStream (const TlsStream &) = delete;
    ~TlsStream () override;

    TlsStream & operator= (const TlsStream &) = delete;

    // Performs the handshake. inner must outlive this stream.
    rt::Status Start (Stream * over, const TlsOptions & options);
    void       Shutdown ();

    rt::Status        SendAll (const void * data, usize size) override;
    rt::Result<usize> RecvSome (void * data, usize size) override;
};

// mbedTLS error code to a short static description (logged with the numeric code).
rt::Error TlsError (const char * what, int code);

// Shared CTR-DRBG seeded from the OS, for key generation and nonces outside TLS.
mbedtls_ctr_drbg_context * SharedRandom ();
rt::Status                 RandomBytes (void * out, usize size);

}        // namespace net
