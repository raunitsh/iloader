#include "net/tls.h"
#include "rt/log.h"

#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <psa/crypto.h>

namespace net
{

static const char * const SystemCaBundle = "/etc/ssl/certs/ca-certificates.crt";

static mbedtls_entropy_context  shared_entropy;
static mbedtls_ctr_drbg_context shared_drbg;
static bool                     crypto_ready;

rt::Status
CryptoInit ()
{
    int code;

    if (crypto_ready)
    {
        return rt::Status::Ok ();
    }
    if (psa_crypto_init () != PSA_SUCCESS)
    {
        return rt::Status::Fail (rt::MakeError (rt::ErrorKind::Tls, "psa_crypto_init failed"));
    }
    mbedtls_entropy_init (&shared_entropy);
    mbedtls_ctr_drbg_init (&shared_drbg);
    code = mbedtls_ctr_drbg_seed (&shared_drbg, mbedtls_entropy_func, &shared_entropy, (const unsigned char *) "iloader", 7);
    if (code != 0)
    {
        return rt::Status::Fail (TlsError ("ctr_drbg_seed", code));
    }
    crypto_ready = true;
    return rt::Status::Ok ();
}

mbedtls_ctr_drbg_context *
SharedRandom ()
{
    RT_ASSERT (crypto_ready);
    return &shared_drbg;
}

rt::Status
RandomBytes (void * out, usize size)
{
    int code;

    code = mbedtls_ctr_drbg_random (SharedRandom (), (unsigned char *) out, size);
    if (code != 0)
    {
        return rt::Status::Fail (TlsError ("ctr_drbg_random", code));
    }
    return rt::Status::Ok ();
}

rt::Error
TlsError (const char * what, int code)
{
    char description[160];

    mbedtls_strerror (code, description, sizeof (description));
    rt::LogDebug ("%s: mbedTLS -0x%04x %s", what, (unsigned) -code, description);
    return rt::MakeError (rt::ErrorKind::Tls, what);
}

TlsOptions::TlsOptions () :
    hostname (), verify_peer (true), client_cert_pem (), client_key_pem (), tls12_only (false), extra_ca_der (nullptr), extra_ca_size (0)
{
}

static int
BioSend (void * ctx, const unsigned char * data, size_t size)
{
    Stream *   stream;
    rt::Status status;

    stream = (Stream *) ctx;
    status = stream->SendAll (data, size);
    if (status.Failed ())
    {
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int) size;
}

static int
BioRecv (void * ctx, unsigned char * data, size_t size)
{
    Stream *          stream;
    rt::Result<usize> got;

    stream = (Stream *) ctx;
    got    = stream->RecvSome (data, size);
    if (got.Failed ())
    {
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int) got.value;
}

TlsStream::TlsStream () :
    inner (nullptr), open (false)
{
    mbedtls_ssl_init (&ssl);
    mbedtls_ssl_config_init (&config);
    mbedtls_x509_crt_init (&ca_chain);
    mbedtls_x509_crt_init (&client_cert);
    mbedtls_pk_init (&client_key);
    mbedtls_entropy_init (&entropy);
    mbedtls_ctr_drbg_init (&drbg);
}

TlsStream::~TlsStream ()
{
    mbedtls_ssl_free (&ssl);
    mbedtls_ssl_config_free (&config);
    mbedtls_x509_crt_free (&ca_chain);
    mbedtls_x509_crt_free (&client_cert);
    mbedtls_pk_free (&client_key);
    mbedtls_ctr_drbg_free (&drbg);
    mbedtls_entropy_free (&entropy);
}

// mbedTLS wants PEM input NUL-terminated and the length to include the NUL.
static rt::String
PemCopy (rt::StrView pem)
{
    return rt::String::From (pem);
}

rt::Status
TlsStream::Start (Stream * over, const TlsOptions & options)
{
    int        code;
    rt::String pem;
    rt::String host;

    inner = over;
    code  = mbedtls_ctr_drbg_seed (&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *) "iloader-tls", 11);
    if (code != 0)
    {
        return rt::Status::Fail (TlsError ("ctr_drbg_seed", code));
    }
    code = mbedtls_ssl_config_defaults (&config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (code != 0)
    {
        return rt::Status::Fail (TlsError ("ssl_config_defaults", code));
    }
    mbedtls_ssl_conf_rng (&config, mbedtls_ctr_drbg_random, &drbg);
    if (options.tls12_only)
    {
        mbedtls_ssl_conf_max_tls_version (&config, MBEDTLS_SSL_VERSION_TLS1_2);
    }
    if (options.verify_peer)
    {
        code = mbedtls_x509_crt_parse_file (&ca_chain, SystemCaBundle);
        if (code < 0)
        {
            return rt::Status::Fail (TlsError ("loading system CA bundle", code));
        }
        if (options.extra_ca_der != nullptr)
        {
            code = mbedtls_x509_crt_parse_der (&ca_chain, options.extra_ca_der, options.extra_ca_size);
            if (code != 0)
            {
                return rt::Status::Fail (TlsError ("loading extra CA certificate", code));
            }
        }
        mbedtls_ssl_conf_ca_chain (&config, &ca_chain, nullptr);
        mbedtls_ssl_conf_authmode (&config, MBEDTLS_SSL_VERIFY_REQUIRED);
    }
    else
    {
        mbedtls_ssl_conf_authmode (&config, MBEDTLS_SSL_VERIFY_NONE);
    }
    if (!options.client_cert_pem.Empty ())
    {
        pem  = PemCopy (options.client_cert_pem);
        code = mbedtls_x509_crt_parse (&client_cert, (const unsigned char *) pem.CStr (), pem.Size () + 1);
        if (code != 0)
        {
            return rt::Status::Fail (TlsError ("parsing client certificate", code));
        }
        pem  = PemCopy (options.client_key_pem);
        code = mbedtls_pk_parse_key (&client_key, (const unsigned char *) pem.CStr (), pem.Size () + 1, nullptr, 0, mbedtls_ctr_drbg_random, &drbg);
        if (code != 0)
        {
            return rt::Status::Fail (TlsError ("parsing client key", code));
        }
        code = mbedtls_ssl_conf_own_cert (&config, &client_cert, &client_key);
        if (code != 0)
        {
            return rt::Status::Fail (TlsError ("ssl_conf_own_cert", code));
        }
    }
    code = mbedtls_ssl_setup (&ssl, &config);
    if (code != 0)
    {
        return rt::Status::Fail (TlsError ("ssl_setup", code));
    }
    if (!options.hostname.Empty ())
    {
        host = rt::String::From (options.hostname);
        code = mbedtls_ssl_set_hostname (&ssl, host.CStr ());
        if (code != 0)
        {
            return rt::Status::Fail (TlsError ("ssl_set_hostname", code));
        }
    }
    mbedtls_ssl_set_bio (&ssl, inner, BioSend, BioRecv, nullptr);
    while (true)
    {
        code = mbedtls_ssl_handshake (&ssl);
        if (code == 0)
        {
            break;
        }
        if (code != MBEDTLS_ERR_SSL_WANT_READ && code != MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            return rt::Status::Fail (TlsError ("TLS handshake", code));
        }
    }
    open = true;
    return rt::Status::Ok ();
}

void
TlsStream::Shutdown ()
{
    if (open)
    {
        mbedtls_ssl_close_notify (&ssl);
        open = false;
    }
}

rt::Status
TlsStream::SendAll (const void * data, usize size)
{
    const u8 * p;
    int        code;

    p = (const u8 *) data;
    while (size > 0)
    {
        code = mbedtls_ssl_write (&ssl, p, size);
        if (code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            continue;
        }
        if (code < 0)
        {
            return rt::Status::Fail (TlsError ("TLS write", code));
        }
        p += code;
        size -= (usize) code;
    }
    return rt::Status::Ok ();
}

rt::Result<usize>
TlsStream::RecvSome (void * data, usize size)
{
    int code;

    while (true)
    {
        code = mbedtls_ssl_read (&ssl, (unsigned char *) data, size);
        if (code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE)
        {
            continue;
        }
        // TLS 1.3 servers send session tickets after the handshake; they are not application data.
        if (code == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
        {
            continue;
        }
        if (code == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || code == 0)
        {
            return rt::Result<usize>::Ok (0);
        }
        if (code < 0)
        {
            return rt::Result<usize>::Fail (TlsError ("TLS read", code));
        }
        return rt::Result<usize>::Ok ((usize) code);
    }
}

}        // namespace net
