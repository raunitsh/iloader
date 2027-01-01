#pragma once

#include "rt/bytes.h"
#include "rt/result.h"

namespace apple
{

// SRP-6a client as GrandSlam uses it: the RFC 5054 2048-bit group, SHA-256, RFC 5054 padding
// for k and u, and no username in x (x = H(s | H(":" | P))). Integers are hashed in their
// minimal big-endian form except where RFC 5054 pads them.
struct SrpClient
{
    rt::Bytes private_a;          // 32 random bytes.
    rt::Bytes public_a;           // A = g^a mod N, minimal big-endian.
    rt::Bytes session_key;        // K = H(S), after ProcessChallenge.
    rt::Bytes m1;
    rt::Bytes expected_m2;

    // Picks a fresh a (or uses fixed_a for tests) and computes A.
    rt::Status Start (const u8 * fixed_a, usize fixed_a_size);
    // Computes K, M1 and the expected M2 from the server's salt and B. password_key is the
    // already-derived P (PBKDF2 output).
    rt::Status ProcessChallenge (rt::StrView username, const rt::Bytes & password_key, const rt::Bytes & salt, const rt::Bytes & server_b);
    bool       VerifyServer (const rt::Bytes & m2) const;
};

}        // namespace apple
