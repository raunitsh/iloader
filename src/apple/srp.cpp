#include "apple/srp.h"
#include "crypto/digest.h"
#include "net/tls.h"

#include <mbedtls/bignum.h>
#include <mbedtls/sha256.h>
#include <string.h>

namespace apple
{

static const char  SrpPrimeHex[]   = "AC6BDB41324A9A9BF166DE5E1389582FAF72B6651987EE07FC3192943DB56050A37329CBB4A099ED8193E0757767A13DD52312AB4B03310DCD7F48A9DA04FD50"
                                     "E8083969EDB767B0CF6095179A163AB3661A05FBD5FAAAE82918A9962F0B93B855F97993EC975EEAA80D740ADBF4FF747359D041D5C33EA71D281E446B14773B"
                                     "CA97B43A23FB801676BD207A436C6481F1D2B9078717461A5B9D32E688F87748544523B524B0D57D5EA77A2775D2ECFA032CFBDBF52FB3786160279004E57AE6"
                                     "AF874E7303CE53299CCC041C7BC308D82A5698F3A8D0C38271AE35F8E9DBFBB694B5C803D89F7AE435DE236D525F54759B65E372FCD68EF20FA7111F9E4AFF73";
static const usize SrpPrimeBytes   = 256;
static const usize SrpPrivateBytes = 32;

static rt::Error
SrpError (const char * what)
{
    return rt::MakeError (rt::ErrorKind::Auth, what);
}

// RAII-free helpers: callers init/free the mpis they own.
static rt::Bytes
Minimal (const mbedtls_mpi * value)
{
    rt::Bytes out;

    out.Resize (mbedtls_mpi_size (value));
    mbedtls_mpi_write_binary (value, out.Data (), out.Size ());
    return out;
}

static rt::Bytes
Padded (const mbedtls_mpi * value)
{
    rt::Bytes out;

    out.Resize (SrpPrimeBytes);
    mbedtls_mpi_write_binary (value, out.Data (), out.Size ());
    return out;
}

static rt::Bytes
StripLeadingZeros (const rt::Bytes & bytes)
{
    usize start;

    start = 0;
    while (start < bytes.Size () && bytes[start] == 0)
    {
        start++;
    }
    return rt::BytesFrom (bytes.Data () + start, bytes.Size () - start);
}

struct HashBuilder
{
    mbedtls_sha256_context context;

    HashBuilder ();
    ~HashBuilder ();

    void      Add (const void * data, usize size);
    void      Add (const rt::Bytes & bytes);
    rt::Bytes Finish ();
};

HashBuilder::HashBuilder ()
{
    mbedtls_sha256_init (&context);
    mbedtls_sha256_starts (&context, 0);
}

HashBuilder::~HashBuilder ()
{
    mbedtls_sha256_free (&context);
}

void
HashBuilder::Add (const void * data, usize size)
{
    mbedtls_sha256_update (&context, (const unsigned char *) data, size);
}

void
HashBuilder::Add (const rt::Bytes & bytes)
{
    Add (bytes.Data (), bytes.Size ());
}

rt::Bytes
HashBuilder::Finish ()
{
    rt::Bytes out;

    out.Resize (crypto::Sha256Size);
    mbedtls_sha256_finish (&context, out.Data ());
    return out;
}

rt::Status
SrpClient::Start (const u8 * fixed_a, usize fixed_a_size)
{
    mbedtls_mpi n;
    mbedtls_mpi g;
    mbedtls_mpi a;
    mbedtls_mpi big_a;
    rt::Status  status;
    int         code;

    private_a.Resize (SrpPrivateBytes);
    if (fixed_a != nullptr)
    {
        private_a = rt::BytesFrom (fixed_a, fixed_a_size);
    }
    else
    {
        status = net::RandomBytes (private_a.Data (), private_a.Size ());
        if (status.Failed ())
        {
            return status;
        }
    }
    mbedtls_mpi_init (&n);
    mbedtls_mpi_init (&g);
    mbedtls_mpi_init (&a);
    mbedtls_mpi_init (&big_a);
    code = mbedtls_mpi_read_string (&n, 16, SrpPrimeHex);
    code = code != 0 ? code : mbedtls_mpi_lset (&g, 2);
    code = code != 0 ? code : mbedtls_mpi_read_binary (&a, private_a.Data (), private_a.Size ());
    code = code != 0 ? code : mbedtls_mpi_exp_mod (&big_a, &g, &a, &n, nullptr);
    if (code == 0)
    {
        public_a = Minimal (&big_a);
    }
    mbedtls_mpi_free (&n);
    mbedtls_mpi_free (&g);
    mbedtls_mpi_free (&a);
    mbedtls_mpi_free (&big_a);
    if (code != 0)
    {
        return rt::Status::Fail (SrpError ("SRP: bignum failure computing A"));
    }
    return rt::Status::Ok ();
}

rt::Status
SrpClient::ProcessChallenge (rt::StrView username, const rt::Bytes & password_key, const rt::Bytes & salt, const rt::Bytes & server_b)
{
    mbedtls_mpi n;
    mbedtls_mpi g;
    mbedtls_mpi a;
    mbedtls_mpi big_a;
    mbedtls_mpi b;
    mbedtls_mpi k;
    mbedtls_mpi u;
    mbedtls_mpi x;
    mbedtls_mpi v;
    mbedtls_mpi base;
    mbedtls_mpi exponent;
    mbedtls_mpi s;
    mbedtls_mpi temp;
    int         code;
    rt::Bytes   salt_min;
    rt::Bytes   inner;
    rt::Bytes   x_bytes;
    rt::Bytes   k_bytes;
    rt::Bytes   u_bytes;
    rt::Bytes   n_hash;
    rt::Bytes   g_hash;
    rt::Bytes   user_hash;
    rt::Bytes   g_padded;
    usize       i;
    HashBuilder hash_inner;
    HashBuilder hash_x;
    HashBuilder hash_k;
    HashBuilder hash_u;
    HashBuilder hash_key;
    HashBuilder hash_n;
    HashBuilder hash_g;
    HashBuilder hash_user;
    HashBuilder hash_m1;
    HashBuilder hash_m2;

    mbedtls_mpi_init (&n);
    mbedtls_mpi_init (&g);
    mbedtls_mpi_init (&a);
    mbedtls_mpi_init (&big_a);
    mbedtls_mpi_init (&b);
    mbedtls_mpi_init (&k);
    mbedtls_mpi_init (&u);
    mbedtls_mpi_init (&x);
    mbedtls_mpi_init (&v);
    mbedtls_mpi_init (&base);
    mbedtls_mpi_init (&exponent);
    mbedtls_mpi_init (&s);
    mbedtls_mpi_init (&temp);
    code = mbedtls_mpi_read_string (&n, 16, SrpPrimeHex);
    code = code != 0 ? code : mbedtls_mpi_lset (&g, 2);
    code = code != 0 ? code : mbedtls_mpi_read_binary (&a, private_a.Data (), private_a.Size ());
    code = code != 0 ? code : mbedtls_mpi_read_binary (&big_a, public_a.Data (), public_a.Size ());
    code = code != 0 ? code : mbedtls_mpi_read_binary (&b, server_b.Data (), server_b.Size ());
    // B must not be 0 mod N.
    code = code != 0 ? code : mbedtls_mpi_mod_mpi (&temp, &b, &n);
    if (code == 0 && mbedtls_mpi_cmp_int (&temp, 0) == 0)
    {
        code = -1;
    }

    // x = H(s | H(":" | P)), the salt as an integer (leading zeros dropped).
    salt_min = StripLeadingZeros (salt);
    hash_inner.Add (":", 1);
    hash_inner.Add (password_key);
    inner = hash_inner.Finish ();
    hash_x.Add (salt_min);
    hash_x.Add (inner);
    x_bytes = hash_x.Finish ();
    code    = code != 0 ? code : mbedtls_mpi_read_binary (&x, x_bytes.Data (), x_bytes.Size ());

    // k = H(N | PAD(g)), u = H(PAD(A) | PAD(B)).
    g_padded = Padded (&g);
    hash_k.Add (Padded (&n));
    hash_k.Add (g_padded);
    k_bytes = hash_k.Finish ();
    code    = code != 0 ? code : mbedtls_mpi_read_binary (&k, k_bytes.Data (), k_bytes.Size ());
    hash_u.Add (Padded (&big_a));
    hash_u.Add (Padded (&b));
    u_bytes = hash_u.Finish ();
    code    = code != 0 ? code : mbedtls_mpi_read_binary (&u, u_bytes.Data (), u_bytes.Size ());
    if (code == 0 && mbedtls_mpi_cmp_int (&u, 0) == 0)
    {
        code = -1;
    }

    // S = (B - k * g^x) ^ (a + u * x) mod N
    code = code != 0 ? code : mbedtls_mpi_exp_mod (&v, &g, &x, &n, nullptr);
    code = code != 0 ? code : mbedtls_mpi_mul_mpi (&temp, &k, &v);
    code = code != 0 ? code : mbedtls_mpi_mod_mpi (&temp, &temp, &n);
    code = code != 0 ? code : mbedtls_mpi_sub_mpi (&base, &b, &temp);
    code = code != 0 ? code : mbedtls_mpi_mod_mpi (&base, &base, &n);
    code = code != 0 ? code : mbedtls_mpi_mul_mpi (&temp, &u, &x);
    code = code != 0 ? code : mbedtls_mpi_add_mpi (&exponent, &a, &temp);
    code = code != 0 ? code : mbedtls_mpi_exp_mod (&s, &base, &exponent, &n, nullptr);
    if (code == 0)
    {
        hash_key.Add (Minimal (&s));
        session_key = hash_key.Finish ();

        // M1 = H(H(N) xor H(PAD(g)) | H(I) | s | A | B | K)
        hash_n.Add (Minimal (&n));
        n_hash = hash_n.Finish ();
        hash_g.Add (g_padded);
        g_hash = hash_g.Finish ();
        for (i = 0; i < n_hash.Size (); i++)
        {
            n_hash[i] = (u8) (n_hash[i] ^ g_hash[i]);
        }
        hash_user.Add (username.data, username.size);
        user_hash = hash_user.Finish ();
        hash_m1.Add (n_hash);
        hash_m1.Add (user_hash);
        hash_m1.Add (salt_min);
        hash_m1.Add (public_a);
        hash_m1.Add (StripLeadingZeros (server_b));
        hash_m1.Add (session_key);
        m1 = hash_m1.Finish ();

        // M2 = H(A | M1 | K)
        hash_m2.Add (public_a);
        hash_m2.Add (m1);
        hash_m2.Add (session_key);
        expected_m2 = hash_m2.Finish ();
    }
    mbedtls_mpi_free (&n);
    mbedtls_mpi_free (&g);
    mbedtls_mpi_free (&a);
    mbedtls_mpi_free (&big_a);
    mbedtls_mpi_free (&b);
    mbedtls_mpi_free (&k);
    mbedtls_mpi_free (&u);
    mbedtls_mpi_free (&x);
    mbedtls_mpi_free (&v);
    mbedtls_mpi_free (&base);
    mbedtls_mpi_free (&exponent);
    mbedtls_mpi_free (&s);
    mbedtls_mpi_free (&temp);
    if (code != 0)
    {
        return rt::Status::Fail (SrpError ("SRP: invalid server challenge"));
    }
    return rt::Status::Ok ();
}

bool
SrpClient::VerifyServer (const rt::Bytes & m2) const
{
    return m2.Size () == expected_m2.Size () && memcmp (m2.Data (), expected_m2.Data (), m2.Size ()) == 0;
}

}        // namespace apple
